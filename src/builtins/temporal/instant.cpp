/*
 * QuickJS Temporal.Instant implementation
 */

#include <string.h>
#include <math.h>

#include "internal.h"
#include "util/cutils.h"
#include "temporal_private.h"
#include "timezone.h"

JSClassID jsInstantClassId;

static void jsInstantFinalizer(JSRuntime *runtime, JSValue value)
{
    JSInstantData *s = (JSInstantData*)JS_GetOpaque(value, jsInstantClassId);
    if (s) {
        runtime->Free(s);
    }
}

static const JSClassDef jsInstantClass = {
    "Temporal.Instant",
    .finalizer = jsInstantFinalizer,
};

static JSValue jsCreateInstant2(JSContext *context, JSValueConst new_target, const JSTimeSpec *ts)
{
    JSInstantData *s;
    JSValue object;
    if (!isValidEpochTimespec(ts))
        return context->ThrowRangeError("epochNanoseconds out of range");
    s = (JSInstantData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;
    s->ts = *ts;
    object = context->CreateFromConstructor(new_target, jsInstantClassId);
    if (JS_IsException(object)) {
        jsFree(context, s);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(object, s);
    return object;
}

JSValue jsCreateInstant(JSContext *context, const JSTimeSpec *ts)
{
    return jsCreateInstant2(context, JS_UNDEFINED, ts);
}

/* --- Date math helpers --- */

static int tiIsLeapYear(int64_t y)
{
    return !(y % 4) - !(y % 100) + !(y % 400);
}

static int tiDaysInMonth(int m, int is_leap)
{
    if (m == 2 && is_leap)
        return 29;
    return tiIsoMonthDays[m];
}

static int64_t tiDaysFromYear(int64_t y)
{
    return 365 * (y - 1970) + floorDiv64(y - 1969, 4) -
        floorDiv64(y - 1901, 100) + floorDiv64(y - 1601, 400);
}

static int tiIsValidDate(int64_t y, int m, int d)
{
    if (m < 1 || m > 12 || d < 1)
        return 0;
    return d <= tiDaysInMonth(m, tiIsLeapYear(y));
}

/* Convert parsed ISO date/time to epoch nanoseconds.
   tz_offset_ns is the offset from the string (positive = east of UTC).
   UTC = local - offset, so we subtract the offset. */
static int tiIsoToEpochNanoseconds(JSContext *context, int64_t year, int month, int day,
                               int hour, int minute, int second,
                               int ms, int us, int ns,
                               int64_t timeZoneOffsetNanoseconds, JSTimeSpec *ts)
{
    int64_t doy = day - 1;
    int i, is_leap = tiIsLeapYear(year);
    int64_t epochSecond, fracNanoseconds;
    
    for (i = 1; i < month; i++)
        doy += tiDaysInMonth(i, is_leap);
    
    epochSecond = (tiDaysFromYear(year) + doy) * 86400LL;
    epochSecond += hour * 3600LL + minute * 60LL + second;
    
    /* Apply timezone offset: UTC = local - offset */
    epochSecond -= timeZoneOffsetNanoseconds / 1000000000LL;
    fracNanoseconds = (int64_t)ms * 1000000 + (int64_t)us * 1000 + ns
              - (timeZoneOffsetNanoseconds % 1000000000LL);
    
    /* Normalize */
    ts->secs = epochSecond + fracNanoseconds / 1000000000LL;
    ts->nsecs = (uint32_t)(fracNanoseconds % 1000000000LL);
    if (fracNanoseconds < 0 && ts->nsecs != 0) {
        ts->nsecs = (uint32_t)(ts->nsecs + 1000000000LL);
        ts->secs -= 1;
    }
    
    if (!isValidEpochTimespec(ts)) {
        context->ThrowRangeError("epochNanoseconds out of range");
        return -1;
    }
    return 0;
}

/* --- Main ISO instant string parser --- */

static int tiParseInstantString(JSContext *context, const char *str, JSTimeSpec *ts)
{
    TISODateTimeParseResult r;
    int64_t timeZoneOffsetNanoseconds = 0;

    if (tiParseIsoDatetimeString(context, str, &r, TI_PARSE_DEFAULT) < 0)
        goto fail;

    /* Instant strings must have a timezone indicator (Z or offset) */
    if (!r.hasUtc && !r.hasTimeZoneOffset)
        goto fail;

    /* Instant strings must have a date and time */
    if (!r.hasDate || !r.hasTime)
        goto fail;

    /* Reject year-month only or month-day only strings */
    if (r.hasYearmonth || r.hasMonthday)
        goto fail;

    if (r.hasUtc) {
        timeZoneOffsetNanoseconds = 0;
    } else if (r.hasTimeZoneOffset) {
        timeZoneOffsetNanoseconds = (int64_t)r.timeZoneOffsetSeconds * 1000000000LL + r.timeZoneOffsetNanoseconds;
    }

    if (!tiIsValidDate(r.year, r.month, r.day))
        goto fail;

    return tiIsoToEpochNanoseconds(context, r.year, r.month, r.day,
                               r.hour, r.minute, r.second,
                               r.millisecond, r.microsecond, r.nanosecond,
                               timeZoneOffsetNanoseconds, ts);

fail:
    context->ThrowRangeError("invalid ISO string for Temporal.Instant");
    return -1;
}

/* JSValue wrapper for ti_parse_temporal_timezone_string.
   Returns JS_UNDEFINED on success, or throws JS_EXCEPTION on error. */
static JSValue tiParseTemporalTimezoneStringValue(JSContext *context, JSValue value, int64_t *offsetNanoseconds)
{
    const char *str;
    int returnValue;

    if (!JS_IsString(value))
        return context->ThrowTypeError("timeZone is not a valid string");
    str = context->ToCString(value);
    if (!str)
        return JS_EXCEPTION;
    returnValue = tiParseTemporalTimezoneString(str, offsetNanoseconds);
    context->FreeCString(str);
    if (returnValue == -1)
        return context->ThrowRangeError("invalid time zone");
    return JS_UNDEFINED;
}

/* Return a canonical time zone identifier string for a time zone value.
   Returns a JSValue string on success, JS_EXCEPTION on error.
   This handles strings like "UTC", "utc", "+01:00", "2021-08-19T17:30-07:00",
   "2021-08-19T17:30Z", "2021-08-19T17:30[UTC]", etc.
   Bracket annotation takes precedence over prefix offset. */
static JSValue tiCanonicalizeTimezoneString(JSContext *context, JSValue value)
{
    const char *str;
    size_t length;
    JSValue result = JS_UNDEFINED;

    if (!JS_IsString(value))
        return JS_UNDEFINED;

    str = context->ToCStringLen(&length, value);
    if (!str)
        return JS_EXCEPTION;

    /* Bracket annotation takes precedence */
    const char *bracket = strchr(str, '[');
    if (bracket) {
        const char *close = strchr(bracket, ']');
        if (close) {
            int innerLength = (int)(close - bracket - 1);
            if (innerLength == 3 && (bracket[1] == 'U' || bracket[1] == 'u') &&
                (bracket[2] == 'T' || bracket[2] == 't') &&
                (bracket[3] == 'C' || bracket[3] == 'c')) {
                result = context->NewString(CSTR("UTC"));
            } else if (innerLength == 6 && (bracket[1] == '+' || bracket[1] == '-')) {
                char buffer[8];
                memcpy(buffer, bracket + 1, 6);
                buffer[6] = '\0';
                result = context->NewString(CString::FromArray(buffer));
            } else if (innerLength > 0) {
                /* IANA name */
                result = context->NewStringLen(bracket + 1, (size_t)innerLength);
            }
        }
    } else if (length == 3 && (str[0] == 'U' || str[0] == 'u') &&
               (str[1] == 'T' || str[1] == 't') &&
               (str[2] == 'C' || str[2] == 'c')) {
        result = context->NewString(CSTR("UTC"));
    } else if (length == 6 && (str[0] == '+' || str[0] == '-')) {
        result = context->NewString(CString::FromNul(str, CSTRING_MAX_LEN));
    } else if (length == 5 && (str[0] == '+' || str[0] == '-')) {
        /* ±HHMM format - convert to ±HH:MM */
        char buffer[7];
        buffer[0] = str[0];
        buffer[1] = str[1];
        buffer[2] = str[2];
        buffer[3] = ':';
        buffer[4] = str[3];
        buffer[5] = str[4];
        buffer[6] = '\0';
        result = context->NewString(CString::FromArray(buffer));
    } else if (length > 1 && str[length - 1] == 'Z') {
        result = context->NewString(CSTR("UTC"));
    } else {
        /* Plain IANA name */
        int validIana = 1;
        size_t i;
        for (i = 0; i < length; i++) {
            char c = str[i];
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '/' || c == '_' || c == '-')) {
                validIana = 0;
                break;
            }
        }
        if (validIana && length > 0) {
            result = context->NewString(CString::FromNul(str, CSTRING_MAX_LEN));
        } else {
            /* Find offset at end: ±HH:MM */
            int j;
            for (j = (int)length - 6; j >= 0; j--) {
                if ((str[j] == '+' || str[j] == '-') && str[j + 3] == ':') {
                    int h1 = str[j + 1] - '0';
                    int h2 = str[j + 2] - '0';
                    int m1 = str[j + 4] - '0';
                    int m2 = str[j + 5] - '0';
                    if (h1 >= 0 && h1 <= 9 && h2 >= 0 && h2 <= 9 &&
                        m1 >= 0 && m1 <= 5 && m2 >= 0 && m2 <= 9) {
                        char buffer[7];
                        memcpy(buffer, str + j, 6);
                        buffer[6] = '\0';
                        result = context->NewString(CString::FromArray(buffer));
                        break;
                    }
                }
            }
            if (JS_IsUndefined(result)) {
                /* Find offset at end: ±HHMM */
                int k;
                for (k = (int)length - 5; k >= 0; k--) {
                    if (str[k] == '+' || str[k] == '-') {
                        int h1 = str[k + 1] - '0';
                        int h2 = str[k + 2] - '0';
                        int m1 = str[k + 3] - '0';
                        int m2 = str[k + 4] - '0';
                        if (h1 >= 0 && h1 <= 9 && h2 >= 0 && h2 <= 9 &&
                            m1 >= 0 && m1 <= 5 && m2 >= 0 && m2 <= 9) {
                            char buffer[7];
                            buffer[0] = str[k];
                            buffer[1] = str[k + 1];
                            buffer[2] = str[k + 2];
                            buffer[3] = ':';
                            buffer[4] = str[k + 3];
                            buffer[5] = str[k + 4];
                            buffer[6] = '\0';
                            result = context->NewString(CString::FromArray(buffer));
                            break;
                        }
                    }
                }
            }
        }
    }

    context->FreeCString(str);
    return result;
}

/* ToTemporalInstant(item): converts item to Temporal.Instant */
static JSValue tiToTemporalInstant(JSContext *context, JSValueConst item)
{
    JSInstantData *s;
    const char *str;
    JSTimeSpec ts;
    JSValue prim, r;
    
    if (JS_IsObject(item)) {
        s = (JSInstantData*)JS_GetOpaque(item, jsInstantClassId);
        if (s)
            return jsCreateInstant(context, &s->ts);
        /* Fast path for ZonedDateTime */
        if (jsZoneddatetimeGetTimespec(context, item, &ts) == 0)
            return jsCreateInstant(context, &ts);
        /* Convert to primitive string */
        prim = context->ToPrimitive(item, JS_HINT_STRING);
        if (JS_IsException(prim))
            return JS_EXCEPTION;
        if (!JS_IsString(prim)) {
            context->FreeValue(prim);
            return context->ThrowTypeError("cannot convert to Temporal.Instant");
        }
        str = context->ToCString(prim);
        if (!str) {
            context->FreeValue(prim);
            return JS_EXCEPTION;
        }
        r = (tiParseInstantString(context, str, &ts) == 0)
            ? jsCreateInstant(context, &ts)
            : JS_EXCEPTION;
        context->FreeCString(str);
        context->FreeValue(prim);
        return r;
    }
    if (!JS_IsString(item))
        return context->ThrowTypeError("cannot convert to Temporal.Instant");
    str = context->ToCString(item);
    if (!str)
        return JS_EXCEPTION;
    r = (tiParseInstantString(context, str, &ts) == 0)
        ? jsCreateInstant(context, &ts)
        : JS_EXCEPTION;
    context->FreeCString(str);
    return r;
}

/* --- Instant methods --- */

/* Temporal.Instant constructor */
static JSValue jsInstantConstructor(JSContext *context, JSValueConst new_target,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSTimeSpec ts;
    if (JS_IsUndefined(argumentValues[0])) {
        return context->ThrowTypeError("Temporal.Instant requires an epochNanoseconds argument");
    }
    if (tiBigintToTimespec(context, argumentValues[0], &ts) < 0)
        return JS_EXCEPTION;
    return jsCreateInstant2(context, new_target, &ts);
}

/* Temporal.Instant.fromEpochMilliseconds */
/* NumberToBigInt semantics: throws RangeError for non-integral, NaN, Infinity, undefined */
static int jsNumberToInt64(JSContext *context, JSValueConst value, int64_t *pres)
{
    double d;
    if (context->ToFloat64(&d, value))
        return -1;
    if (!isfinite(d) || floor(d) != d) {
        context->ThrowRangeError("number cannot be converted to BigInt");
        return -1;
    }
    *pres = (int64_t)d;
    return 0;
}

static void millisecondsToTimespec(int64_t ms, JSTimeSpec *ts)
{
    ts->secs = ms / 1000;
    int64_t rem = (ms % 1000) * 1000000;
    if (rem < 0) {
        rem += 1000000000;
        ts->secs -= 1;
    }
    ts->nsecs = (uint32_t)rem;
}

static JSValue js_instant_fromEpochMilliseconds(JSContext *context, JSValueConst thisValue,
                                                 int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)thisValue;
    (void)thisValue;
    int64_t ms;
    JSTimeSpec ts;
    JSValueConst value = argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED;
    if (jsNumberToInt64(context, value, &ms) < 0)
        return JS_EXCEPTION;
    millisecondsToTimespec(ms, &ts);
    return jsCreateInstant(context, &ts);
}

/* Temporal.Instant.fromEpochNanoseconds */
static JSValue js_instant_fromEpochNanoseconds(JSContext *context, JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    (void)argumentCount;
    JSTimeSpec ts;
    if (tiBigintToTimespec(context, argumentValues[0], &ts) < 0)
        return JS_EXCEPTION;
    return jsCreateInstant(context, &ts);
}

/* Temporal.Instant.compare */
static JSValue jsInstantCompare(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    (void)argumentCount;
    JSValue a, b;
    JSInstantData *s1, *s2;
    int cmp;
    a = tiToTemporalInstant(context, argumentValues[0]);
    if (JS_IsException(a))
        return JS_EXCEPTION;
    b = tiToTemporalInstant(context, argumentValues[1]);
    if (JS_IsException(b)) {
        context->FreeValue(a);
        return JS_EXCEPTION;
    }
    s1 = (JSInstantData*)JS_GetOpaque(a, jsInstantClassId);
    s2 = (JSInstantData*)JS_GetOpaque(b, jsInstantClassId);
    if (s1->ts.secs < s2->ts.secs)
        cmp = -1;
    else if (s1->ts.secs > s2->ts.secs)
        cmp = 1;
    else if (s1->ts.nsecs < s2->ts.nsecs)
        cmp = -1;
    else if (s1->ts.nsecs > s2->ts.nsecs)
        cmp = 1;
    else
        cmp = 0;
    context->FreeValue(a);
    context->FreeValue(b);
    return context->NewInt32(cmp);
}

/* Temporal.Instant.from */
static JSValue jsInstantFrom(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    (void)argumentCount;
    return tiToTemporalInstant(context, argumentValues[0]);
}

/* get epochMilliseconds */
static JSValue js_instant_get_epochMilliseconds(JSContext *context, JSValueConst thisValue)
{
    JSInstantData *s = (JSInstantData*)context->GetOpaque2(thisValue, jsInstantClassId);
    int64_t ms;
    if (!s)
        return JS_EXCEPTION;
    ms = s->ts.secs * 1000 + (int64_t)(s->ts.nsecs / 1000000);
    return context->NewFloat64((double)ms);
}

/* get epochNanoseconds */
static JSValue js_instant_get_epochNanoseconds(JSContext *context, JSValueConst thisValue)
{
    JSInstantData *s = (JSInstantData*)context->GetOpaque2(thisValue, jsInstantClassId);
    if (!s)
        return JS_EXCEPTION;
    return tiTimespecToBigint(context, &s->ts);
}

/* Temporal.Instant.prototype.equals */
static JSValue jsInstantEquals(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentCount;
    JSInstantData *s, *other;
    JSValue otherValue;
    s = (JSInstantData*)context->GetOpaque2(thisValue, jsInstantClassId);
    if (!s)
        return JS_EXCEPTION;
    otherValue = tiToTemporalInstant(context, argumentValues[0]);
    if (JS_IsException(otherValue))
        return JS_EXCEPTION;
    other = (JSInstantData*)JS_GetOpaque(otherValue, jsInstantClassId);
    if (!other) {
        context->FreeValue(otherValue);
        return context->ThrowTypeError("not an Instant");
    }
    {
        JSTimeSpec sTs = s->ts;
        int64_t otherSecs = other->ts.secs;
        uint32_t otherNsecs = other->ts.nsecs;
        context->FreeValue(otherValue);
        return context->NewBool(sTs.secs == otherSecs && sTs.nsecs == otherNsecs);
    }
}

/* Temporal.Instant.prototype.valueOf */
static JSValue js_instant_valueOf(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    (void)thisValue;
    return context->ThrowTypeError("cannot compare Temporal.Instant with < or >");
}

/* Forward declarations */
static JSValue js_instant_toString(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues);

/* --- Rounding helpers --- */

int tiParseRoundingMode(JSContext *context, JSValueConst value, TIRoundingMode *out)
{
    const char *str;
    if (JS_IsUndefined(value)) {
        *out = ROUND_HALF_EXPAND;
        return 0;
    }
    str = context->ToCStringNZ(value);
    if (!str)
        return -1;
    if (!strcmp(str, "ceil"))
        *out = ROUND_CEIL;
    else if (!strcmp(str, "floor"))
        *out = ROUND_FLOOR;
    else if (!strcmp(str, "expand"))
        *out = ROUND_EXPAND;
    else if (!strcmp(str, "trunc"))
        *out = ROUND_TRUNC;
    else if (!strcmp(str, "halfCeil"))
        *out = ROUND_HALF_CEIL;
    else if (!strcmp(str, "halfFloor"))
        *out = ROUND_HALF_FLOOR;
    else if (!strcmp(str, "halfExpand"))
        *out = ROUND_HALF_EXPAND;
    else if (!strcmp(str, "halfTrunc"))
        *out = ROUND_HALF_TRUNC;
    else if (!strcmp(str, "halfEven"))
        *out = ROUND_HALF_EVEN;
    else {
        context->ThrowRangeError("invalid rounding mode");
        context->FreeCString(str);
        return -1;
    }
    context->FreeCString(str);
    return 0;
}

/* Standard rounding using Euclidean division.
   ceil/floor are mathematical (toward ±∞).
   expand rounds away from zero, trunc rounds toward zero. */
int64_t tiRoundToIncrement(int64_t x, int64_t increment, TIRoundingMode mode)
{
    int64_t q, r, qEuclid, rEuclid, floorQ, ceilQ, truncQ, result;

    if (increment == 1)
        return x;

    q = x / increment;
    r = x % increment;

    /* Convert to Euclidean division: x = q_euclid * inc + r_euclid, 0 <= r_euclid < inc */
    if (r < 0) {
        qEuclid = q - 1;
        rEuclid = r + increment;
    } else {
        qEuclid = q;
        rEuclid = r;
    }

    floorQ = qEuclid;
    ceilQ = (rEuclid == 0) ? qEuclid : qEuclid + 1;
    truncQ = (x >= 0) ? qEuclid : ((rEuclid == 0) ? qEuclid : qEuclid + 1);

    if (rEuclid == 0)
        return x;

    switch (mode) {
    case ROUND_CEIL:
        result = ceilQ * increment;
        break;
    case ROUND_FLOOR:
        result = floorQ * increment;
        break;
    case ROUND_EXPAND:
        result = (x > 0 ? ceilQ : floorQ) * increment;
        break;
    case ROUND_TRUNC:
        result = truncQ * increment;
        break;
    case ROUND_HALF_CEIL:
    case ROUND_HALF_FLOOR:
    case ROUND_HALF_EXPAND:
    case ROUND_HALF_TRUNC:
    case ROUND_HALF_EVEN: {
        int64_t distFloor = rEuclid;
        int64_t distCeil = increment - rEuclid;
        int up; /* 1 = ceil, 0 = floor */
        if (distFloor < distCeil) {
            up = 0;
        } else if (distFloor > distCeil) {
            up = 1;
        } else {
            switch (mode) {
            case ROUND_HALF_CEIL:
                up = 1;
                break;
            case ROUND_HALF_FLOOR:
                up = 0;
                break;
            case ROUND_HALF_EXPAND:
                up = (x > 0) ? 1 : 0; /* away from zero: positive→ceil, negative→floor */
                break;
            case ROUND_HALF_TRUNC:
                up = (x > 0) ? 0 : 1; /* toward zero: positive→floor, negative→ceil */
                break;
            case ROUND_HALF_EVEN:
                up = (floorQ % 2 == 0) ? 0 : 1;
                break;
            default:
                up = 0;
                break;
            }
        }
        result = up ? (ceilQ * increment) : (floorQ * increment);
        break;
    }
    default:
        result = x;
        break;
    }
    return result;
}

jsInt128T tiRoundToIncrement128(jsInt128T x, jsInt128T increment, TIRoundingMode mode)
{
    jsInt128T q, r, qEuclid, rEuclid, floorQ, ceilQ, truncQ, result;

    if (increment == 1)
        return x;

    q = x / increment;
    r = x % increment;

    /* Convert to Euclidean division */
    if (r < 0) {
        qEuclid = q - 1;
        rEuclid = r + increment;
    } else {
        qEuclid = q;
        rEuclid = r;
    }

    floorQ = qEuclid;
    ceilQ = (rEuclid == 0) ? qEuclid : qEuclid + 1;
    truncQ = (x >= 0) ? qEuclid : ((rEuclid == 0) ? qEuclid : qEuclid + 1);

    if (rEuclid == 0)
        return x;

    switch (mode) {
    case ROUND_CEIL:
        result = ceilQ * increment;
        break;
    case ROUND_FLOOR:
        result = floorQ * increment;
        break;
    case ROUND_EXPAND:
        result = (x > 0 ? ceilQ : floorQ) * increment;
        break;
    case ROUND_TRUNC:
        result = truncQ * increment;
        break;
    case ROUND_HALF_CEIL:
    case ROUND_HALF_FLOOR:
    case ROUND_HALF_EXPAND:
    case ROUND_HALF_TRUNC:
    case ROUND_HALF_EVEN: {
        jsInt128T distFloor = rEuclid;
        jsInt128T distCeil = increment - rEuclid;
        int up;
        if (distFloor < distCeil) {
            up = 0;
        } else if (distFloor > distCeil) {
            up = 1;
        } else {
            switch (mode) {
            case ROUND_HALF_CEIL:
                up = 1;
                break;
            case ROUND_HALF_FLOOR:
                up = 0;
                break;
            case ROUND_HALF_EXPAND:
                up = (x > 0) ? 1 : 0;
                break;
            case ROUND_HALF_TRUNC:
                up = (x > 0) ? 0 : 1;
                break;
            case ROUND_HALF_EVEN:
                up = (floorQ % 2 == 0) ? 0 : 1;
                break;
            default:
                up = 0;
                break;
            }
        }
        result = up ? (ceilQ * increment) : (floorQ * increment);
        break;
    }
    default:
        result = x;
        break;
    }
    return result;
}

/* As-if-positive rounding used by toString: treat negative as positive then negate */
int64_t tiRoundToIncrementAsIfPositive(int64_t x, int64_t increment, TIRoundingMode mode)
{
    int64_t q, r, floorQ, ceilQ, result;
    int hasRemainder;
    
    if (increment == 1)
        return x;
    
    q = x / increment;
    r = x % increment;
    hasRemainder = (r != 0);
    
    if (x >= 0) {
        floorQ = q;
        ceilQ = hasRemainder ? q + 1 : q;
    } else {
        floorQ = hasRemainder ? q - 1 : q;
        ceilQ = q;
    }
    
    if (!hasRemainder)
        return x;
    
    switch (mode) {
    case ROUND_CEIL:
    case ROUND_EXPAND:
        result = ceilQ * increment;
        break;
    case ROUND_FLOOR:
    case ROUND_TRUNC:
        result = floorQ * increment;
        break;
    case ROUND_HALF_CEIL:
    case ROUND_HALF_FLOOR:
    case ROUND_HALF_EXPAND:
    case ROUND_HALF_TRUNC:
    case ROUND_HALF_EVEN: {
        int64_t absR = r >= 0 ? r : -r;
        int64_t rEuclid = (x >= 0) ? absR : (increment - absR);
        int64_t distFloor = rEuclid;
        int64_t distCeil = increment - rEuclid;
        int up;
        if (distFloor < distCeil) {
            up = 0;
        } else if (distFloor > distCeil) {
            up = 1;
        } else {
            /* Tie: round as if positive, then negate */
            switch (mode) {
            case ROUND_HALF_CEIL:
                up = 1; /* ceil for positive → negate → ceil for negative */
                break;
            case ROUND_HALF_FLOOR:
                up = 0; /* floor for positive → negate → floor for negative */
                break;
            case ROUND_HALF_EXPAND:
                up = 1; /* away from zero for positive → negate → away from zero for negative */
                break;
            case ROUND_HALF_TRUNC:
                up = 0; /* toward zero for positive → negate → toward zero for negative */
                break;
            case ROUND_HALF_EVEN:
                /* For positive: if floor is even, floor; else ceil.
                   For negative x, floor(|x|/inc) = -ceil_q.
                   If -ceil_q is even (i.e., ceil_q is even), choose ceil_q.
                   Otherwise choose floor_q. */
                up = (ceilQ % 2 == 0) ? 1 : 0;
                break;
            default:
                up = 0;
                break;
            }
        }
        result = up ? (ceilQ * increment) : (floorQ * increment);
        break;
    }
    default:
        result = x;
        break;
    }
    return result;
}

/* js_int128_t variant of AsIfPositive rounding, used to avoid overflow for large epoch nanoseconds */
jsInt128T tiRoundToIncrementAsIfPositive128(jsInt128T x, jsInt128T increment, TIRoundingMode mode)
{
    jsInt128T q, r, floorQ, ceilQ, result;
    int hasRemainder;

    if (increment == 1)
        return x;

    q = x / increment;
    r = x % increment;
    hasRemainder = (r != 0);

    if (x >= 0) {
        floorQ = q;
        ceilQ = hasRemainder ? q + 1 : q;
    } else {
        floorQ = hasRemainder ? q - 1 : q;
        ceilQ = q;
    }

    if (!hasRemainder)
        return x;

    switch (mode) {
    case ROUND_CEIL:
    case ROUND_EXPAND:
        result = ceilQ * increment;
        break;
    case ROUND_FLOOR:
    case ROUND_TRUNC:
        result = floorQ * increment;
        break;
    case ROUND_HALF_CEIL:
    case ROUND_HALF_FLOOR:
    case ROUND_HALF_EXPAND:
    case ROUND_HALF_TRUNC:
    case ROUND_HALF_EVEN: {
        jsInt128T absR = r >= 0 ? r : -r;
        jsInt128T rEuclid = (x >= 0) ? absR : (increment - absR);
        jsInt128T distFloor = rEuclid;
        jsInt128T distCeil = increment - rEuclid;
        int up;
        if (distFloor < distCeil) {
            up = 0;
        } else if (distFloor > distCeil) {
            up = 1;
        } else {
            switch (mode) {
            case ROUND_HALF_CEIL:
                up = 1;
                break;
            case ROUND_HALF_FLOOR:
                up = 0;
                break;
            case ROUND_HALF_EXPAND:
                up = 1;
                break;
            case ROUND_HALF_TRUNC:
                up = 0;
                break;
            case ROUND_HALF_EVEN:
                up = (ceilQ % 2 == 0) ? 1 : 0;
                break;
            default:
                up = 0;
                break;
            }
        }
        result = up ? (ceilQ * increment) : (floorQ * increment);
        break;
    }
    default:
        result = x;
        break;
    }
    return result;
}

static int tiUnitIsTimeUnit(TIUnit unit)
{
    return unit >= TI_UNIT_HOUR;
}

/* Convert nanosecond count to Duration with given largestUnit */
static void tiNanosecondsToDuration(jsInt128T totalNanoseconds, TIUnit largestUnit, JSDurationData *d)
{
    jsInt128T absNanoseconds = totalNanoseconds >= 0 ? totalNanoseconds : -totalNanoseconds;
    int negative = totalNanoseconds < 0;

    memset(d, 0, sizeof(*d));

    if (largestUnit <= TI_UNIT_SECOND) {
        int64_t totalSeconds = (int64_t)(absNanoseconds / 1000000000LL);
        int64_t remainderNanoseconds = (int64_t)(absNanoseconds % 1000000000LL);

        if (largestUnit <= TI_UNIT_HOUR) {
            d->hours = totalSeconds / 3600;
            totalSeconds %= 3600;
        }
        if (largestUnit <= TI_UNIT_MINUTE) {
            d->minutes = totalSeconds / 60;
            totalSeconds %= 60;
        }
        d->seconds = totalSeconds;

        d->milliseconds = remainderNanoseconds / 1000000LL;
        remainderNanoseconds %= 1000000LL;
        d->microseconds.int128Value = remainderNanoseconds / 1000LL;
        d->nanoseconds.int128Value = remainderNanoseconds % 1000LL;
    } else {
        if (largestUnit <= TI_UNIT_MILLISECOND) {
            d->milliseconds = (int64_t)(absNanoseconds / 1000000LL);
            absNanoseconds %= 1000000LL;
        }
        if (largestUnit <= TI_UNIT_MICROSECOND) {
            d->microseconds.int128Value = (int64_t)(absNanoseconds / 1000LL);
            absNanoseconds %= 1000LL;
        }
        if (largestUnit <= TI_UNIT_NANOSECOND) {
            d->nanoseconds.int128Value = (int64_t)absNanoseconds;
        }
    }

    if (negative) {
        d->hours = -d->hours;
        d->minutes = -d->minutes;
        d->seconds = -d->seconds;
        d->milliseconds = -d->milliseconds;
        d->microseconds.int128Value = -d->microseconds.int128Value;
        d->nanoseconds.int128Value = -d->nanoseconds.int128Value;
    }
}

/* Temporal.Instant.prototype.round */
static JSValue jsInstantRound(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSInstantData *s;
    JSValue options;
    const char *unitString;
    int64_t unitNanoseconds, increment = 1;
    TIRoundingMode mode = ROUND_TRUNC;
    jsInt128T totalNanoseconds, roundedNanoseconds;
    JSTimeSpec result;
    
    s = (JSInstantData*)context->GetOpaque2(thisValue, jsInstantClassId);
    if (!s)
        return JS_EXCEPTION;
    if (JS_IsUndefined(argumentValues[0]))
        return context->ThrowTypeError("round requires an options object");

    /* Accept string as smallestUnit shorthand */
    if (JS_IsString(argumentValues[0])) {
        unitString = context->ToCStringNZ(argumentValues[0]);
        if (!unitString)
            return JS_EXCEPTION;
        {
            TIUnit u = tiStringToUnit(unitString, strlen(unitString));
            unitNanoseconds = tiUnitToNanoseconds(u);
        }
        context->FreeCString(unitString);
        if (unitNanoseconds == 0)
            return context->ThrowRangeError("invalid smallestUnit");
        options = JS_NULL;
        mode = ROUND_HALF_EXPAND;
    } else if (JS_IsObject(argumentValues[0])) {
        options = context->DupValue(argumentValues[0]);
        
        if (tiGetRoundingIncrementOption(context, options, &increment) < 0) {
            context->FreeValue(options);
            return JS_EXCEPTION;
        }
        /* roundingMode */
        if (tiGetRoundingModeOption(context, options, &mode) < 0) {
            context->FreeValue(options);
            return JS_EXCEPTION;
        }
        
        /* smallestUnit */
        {
            TIUnit smallestUnit;
            if (tiParseUnitOption(context, options, CSTR("smallestUnit"), &smallestUnit, TI_UNIT_OPT_ALLOW_UNDEFINED, TI_UNIT_INVALID) < 0) {
                context->FreeValue(options);
                return JS_EXCEPTION;
            }
            unitNanoseconds = tiUnitToNanoseconds(smallestUnit);
        }
        
        context->FreeValue(options);
    } else {
        return context->ThrowTypeError("round requires an options object");
    }
    
    /* Validate smallestUnit */
    if (unitNanoseconds == 0)
        return context->ThrowRangeError("invalid smallestUnit");
    
    /* Validate roundingIncrement against maximum for smallestUnit */
    {
        int64_t maximum;
        switch (unitNanoseconds) {
        case 3600000000000LL: maximum = 24; break;
        case 60000000000LL:   maximum = 1440; break;
        case 1000000000LL:    maximum = 86400; break;
        case 1000000LL:       maximum = 86400000; break;
        case 1000LL:          maximum = 86400000000LL; break;
        case 1LL:             maximum = 86400000000000LL; break;
        default:              maximum = 0; break;
        }
        if (increment > maximum || maximum % increment != 0) {
            return context->ThrowRangeError("roundingIncrement does not divide evenly into the unit");
        }
    }
    
    /* Convert instant to total nanoseconds using js_int128_t to avoid overflow */
    totalNanoseconds = tiTimespecToNanoseconds(&s->ts);
    
    /* Round */
    {
        jsInt128T incrementNanoseconds = unitNanoseconds * increment;
        roundedNanoseconds = tiRoundToIncrementAsIfPositive128(totalNanoseconds, incrementNanoseconds, mode);
    }
    
    /* Convert back to JSTimeSpec */
    tiNanosecondsToTimespec(roundedNanoseconds, &result);
    return jsCreateInstant(context, &result);
}

/* Temporal.Instant.prototype.toJSON */
static JSValue js_instant_toJSON(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    return js_instant_toString(context, thisValue, 0, NULL);
}

/* Temporal.Instant.prototype.toLocaleString */
static JSValue js_instant_toLocaleString(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues)
{
    JSInstantData *s = (JSInstantData*)context->GetOpaque2(thisValue, jsInstantClassId);
    if (!s)
        return JS_EXCEPTION;
    return ti_temporal_toLocaleString(context, thisValue, argumentCount, argumentValues, 0, js_instant_toString);
}

/* Convert a JSValue (number or bigint) to js_int128_t. Returns 0 on success, -1 on exception. */
static int jsValueToInt128(JSContext *context, JSValueConst value, jsInt128T *result)
{
    if (context->IsBigInt(value)) {
        JSValue str = context->ToString(value);
        if (JS_IsException(str))
            return -1;
        const char *s = context->ToCString(str);
        if (!s) {
            context->FreeValue(str);
            return -1;
        }
        jsInt128T v = 0;
        int sign = 1;
        const char *p = s;
        if (*p == '-') {
            sign = -1;
            p++;
        }
        while (*p >= '0' && *p <= '9') {
            v = v * 10 + (*p - '0');
            p++;
        }
        *result = sign * v;
        context->FreeCString(s);
        context->FreeValue(str);
        return 0;
    } else {
        double d;
        if (context->ToFloat64(&d, value))
            return -1;
        if (!isfinite(d) || floor(d) != d) {
            context->ThrowRangeError("value must be an integer");
            return -1;
        }
        *result = (jsInt128T)d;
        return 0;
    }
}

/* Read duration-like properties from an object and return total nanoseconds as js_int128_t.
   Also validates no date units and no mixed signs. */
static int tiReadInstantDurationNanoseconds(JSContext *context, JSValueConst item, jsInt128T *totalNanoseconds)
{
    JSValue value;
    jsInt128T ns = 0;
    int hasPositive = 0, hasNegative = 0;
    int hasAny = 0;

    *totalNanoseconds = 0;
    if (JS_IsString(item)) {
        const char *str = context->ToCString(item);
        JSDurationData d;
        int returnValue;
        if (!str)
            return -1;
        returnValue = jsParseDurationString(context, str, &d);
        context->FreeCString(str);
        if (returnValue < 0)
            return -1;
        if (durationHasMixedSigns(&d)) {
            context->ThrowRangeError("mixed signs in duration fields");
            return -1;
        }
        if (d.years != 0 || d.months != 0 || d.weeks != 0 || d.days != 0) {
            context->ThrowRangeError("date units not allowed for Instant arithmetic");
            return -1;
        }
        ns += (jsInt128T)d.hours * 3600 * 1000000000;
        ns += (jsInt128T)d.minutes * 60 * 1000000000;
        ns += (jsInt128T)d.seconds * 1000000000;
        ns += (jsInt128T)d.milliseconds * 1000000;
        ns += (jsInt128T)d.microseconds.int128Value * 1000;
        ns += (jsInt128T)d.nanoseconds.int128Value;
        *totalNanoseconds = ns;
        return 0;
    }
    if (!JS_IsObject(item)) {
        context->ThrowTypeError("expected object");
        return -1;
    }

    /* days */
    value = context->GetPropertyStr(item, CSTR("days"));
    if (!JS_IsUndefined(value)) {
        jsInt128T v;
        if (jsValueToInt128(context, value, &v) < 0) {
            context->FreeValue(value);
            return -1;
        }
        if (v != 0) {
            context->ThrowRangeError("date units not allowed for Instant arithmetic");
            context->FreeValue(value);
            return -1;
        }
        context->FreeValue(value);
    }
    /* hours */
    value = context->GetPropertyStr(item, CSTR("hours"));
    if (!JS_IsUndefined(value)) {
        jsInt128T v;
        if (jsValueToInt128(context, value, &v) < 0) {
            context->FreeValue(value);
            return -1;
        }
        if (v > 0) hasPositive = 1;
        if (v < 0) hasNegative = 1;
        ns += v * 3600 * 1000000000;
        hasAny = 1;
        context->FreeValue(value);
    }
    /* microseconds */
    value = context->GetPropertyStr(item, CSTR("microseconds"));
    if (!JS_IsUndefined(value)) {
        jsInt128T v;
        if (jsValueToInt128(context, value, &v) < 0) {
            context->FreeValue(value);
            return -1;
        }
        if (v > 0) hasPositive = 1;
        if (v < 0) hasNegative = 1;
        ns += v * 1000;
        hasAny = 1;
        context->FreeValue(value);
    }
    /* milliseconds */
    value = context->GetPropertyStr(item, CSTR("milliseconds"));
    if (!JS_IsUndefined(value)) {
        jsInt128T v;
        if (jsValueToInt128(context, value, &v) < 0) {
            context->FreeValue(value);
            return -1;
        }
        if (v > 0) hasPositive = 1;
        if (v < 0) hasNegative = 1;
        ns += v * 1000000;
        hasAny = 1;
        context->FreeValue(value);
    }
    /* minutes */
    value = context->GetPropertyStr(item, CSTR("minutes"));
    if (!JS_IsUndefined(value)) {
        jsInt128T v;
        if (jsValueToInt128(context, value, &v) < 0) {
            context->FreeValue(value);
            return -1;
        }
        if (v > 0) hasPositive = 1;
        if (v < 0) hasNegative = 1;
        ns += v * 60 * 1000000000;
        hasAny = 1;
        context->FreeValue(value);
    }
    /* months */
    value = context->GetPropertyStr(item, CSTR("months"));
    if (!JS_IsUndefined(value)) {
        jsInt128T v;
        if (jsValueToInt128(context, value, &v) < 0) {
            context->FreeValue(value);
            return -1;
        }
        if (v != 0) {
            context->ThrowRangeError("date units not allowed for Instant arithmetic");
            context->FreeValue(value);
            return -1;
        }
        context->FreeValue(value);
    }
    /* nanoseconds */
    value = context->GetPropertyStr(item, CSTR("nanoseconds"));
    if (!JS_IsUndefined(value)) {
        jsInt128T v;
        if (jsValueToInt128(context, value, &v) < 0) {
            context->FreeValue(value);
            return -1;
        }
        if (v > 0) hasPositive = 1;
        if (v < 0) hasNegative = 1;
        ns += v;
        hasAny = 1;
        context->FreeValue(value);
    }
    /* seconds */
    value = context->GetPropertyStr(item, CSTR("seconds"));
    if (!JS_IsUndefined(value)) {
        jsInt128T v;
        if (jsValueToInt128(context, value, &v) < 0) {
            context->FreeValue(value);
            return -1;
        }
        if (v > 0) hasPositive = 1;
        if (v < 0) hasNegative = 1;
        ns += v * 1000000000;
        hasAny = 1;
        context->FreeValue(value);
    }
    /* weeks */
    value = context->GetPropertyStr(item, CSTR("weeks"));
    if (!JS_IsUndefined(value)) {
        jsInt128T v;
        if (jsValueToInt128(context, value, &v) < 0) {
            context->FreeValue(value);
            return -1;
        }
        if (v != 0) {
            context->ThrowRangeError("date units not allowed for Instant arithmetic");
            context->FreeValue(value);
            return -1;
        }
        context->FreeValue(value);
    }
    /* years */
    value = context->GetPropertyStr(item, CSTR("years"));
    if (!JS_IsUndefined(value)) {
        jsInt128T v;
        if (jsValueToInt128(context, value, &v) < 0) {
            context->FreeValue(value);
            return -1;
        }
        if (v != 0) {
            context->ThrowRangeError("date units not allowed for Instant arithmetic");
            context->FreeValue(value);
            return -1;
        }
        context->FreeValue(value);
    }

    if (hasPositive && hasNegative) {
        context->ThrowRangeError("mixed signs in duration fields");
        return -1;
    }
    if (!hasAny) {
        context->ThrowTypeError("no duration properties found");
        return -1;
    }

    *totalNanoseconds = ns;
    return 0;
}

/* Temporal.Instant.prototype.toZonedDateTimeISO */
static JSValue js_instant_toZonedDateTimeISO(JSContext *context, JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSInstantData *s;
    JSValue result;

    s = (JSInstantData*)context->GetOpaque2(thisValue, jsInstantClassId);
    if (!s)
        return JS_EXCEPTION;
    /* Validate timeZone */
    {
        int64_t offsetNanoseconds;
        JSValue r = tiParseTemporalTimezoneStringValue(context, argumentValues[0], &offsetNanoseconds);
        if (JS_IsException(r))
            return JS_EXCEPTION;
        context->FreeValue(r);
    }

    /* Get canonical time zone identifier */
    {
        JSValue canon = tiCanonicalizeTimezoneString(context, argumentValues[0]);
        const char *timeZone;
        if (JS_IsException(canon))
            return JS_EXCEPTION;
        if (JS_IsUndefined(canon))
            return context->ThrowRangeError("invalid time zone");
        timeZone = context->ToCString(canon);
        if (!timeZone) {
            context->FreeValue(canon);
            return JS_EXCEPTION;
        }
        result = jsCreateZoneddatetime(context, &s->ts, timeZone, CAL_ISO8601);
        context->FreeCString(timeZone);
        context->FreeValue(canon);
        return result;
    }
}

/* Temporal.Instant.prototype.add */
/* Shared implementation for Instant.prototype.add and subtract.
   is_add: 1 for add, 0 for subtract. */
static JSValue jsInstantAddSubtract(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues, int isAdd)
{
    (void)argumentCount;
    (void)context;
    JSInstantData *s;
    jsInt128T totalNanoseconds;
    JSTimeSpec result;

    s = (JSInstantData*)context->GetOpaque2(thisValue, jsInstantClassId);
    if (!s)
        return JS_EXCEPTION;
    if (tiReadInstantDurationNanoseconds(context, argumentValues[0], &totalNanoseconds) < 0)
        return JS_EXCEPTION;

    if (!isAdd)
        totalNanoseconds = -totalNanoseconds;

    totalNanoseconds += tiTimespecToNanoseconds(&s->ts);
    tiNanosecondsToTimespec(totalNanoseconds, &result);
    return jsCreateInstant(context, &result);
}

/* Shared implementation for Instant.prototype.until and since.
   is_since: 0 for until (diff = other - this), 1 for since (diff = this - other) */
static JSValue jsInstantDifference(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues, int isSince)
{
    JSInstantData *s, *other;
    JSValue otherValue = JS_UNDEFINED;
    JSValue options = JS_UNDEFINED;
    JSValue v = JS_UNDEFINED;
    JSDurationData d;
    TIUnit smallestUnit = TI_UNIT_INVALID, largestUnit = TI_UNIT_INVALID;
    TIRoundingMode mode = ROUND_TRUNC;
    int64_t increment = 1;
    jsInt128T totalNanoseconds, roundedNanoseconds;

    s = (JSInstantData*)context->GetOpaque2(thisValue, jsInstantClassId);
    if (!s)
        return JS_EXCEPTION;
    /* Convert other first */
    otherValue = tiToTemporalInstant(context, argumentValues[0]);
    if (JS_IsException(otherValue))
        return JS_EXCEPTION;
    other = (JSInstantData*)JS_GetOpaque(otherValue, jsInstantClassId);
    if (!other) {
        context->FreeValue(otherValue);
        return JS_EXCEPTION;
    }

    /* Parse options: GetOptionsObject semantics */
    if (argumentCount >= 2 && !JS_IsUndefined(argumentValues[1])) {
        if (!JS_IsObject(argumentValues[1])) {
            context->FreeValue(otherValue);
            return context->ThrowTypeError("options must be an object");
        }
        options = context->DupValue(argumentValues[1]);

        if (tiParseUnitOption(context, options, CSTR("largestUnit"), &largestUnit, TI_UNIT_OPT_ALLOW_UNDEFINED, TI_UNIT_INVALID) < 0)
            goto fail;
        if (tiGetRoundingIncrementOption(context, options, &increment) < 0)
            goto fail;
        if (tiGetRoundingModeOptionDefault(context, options, &mode, ROUND_TRUNC) < 0)
            goto fail;
        if (tiParseUnitOption(context, options, CSTR("smallestUnit"), &smallestUnit, TI_UNIT_OPT_ALLOW_UNDEFINED, TI_UNIT_INVALID) < 0)
            goto fail;

        context->FreeValue(options);
    }

    /* Apply defaults */
    if (smallestUnit == TI_UNIT_INVALID) {
        smallestUnit = TI_UNIT_NANOSECOND;
        if (largestUnit == TI_UNIT_INVALID)
            largestUnit = TI_UNIT_SECOND;
    } else {
        if (largestUnit == TI_UNIT_INVALID) {
            if (smallestUnit < TI_UNIT_SECOND)
                largestUnit = smallestUnit;
            else
                largestUnit = TI_UNIT_SECOND;
        }
    }

    /* Validate units are time units (not date units) */
    if (largestUnit != TI_UNIT_INVALID && !tiUnitIsTimeUnit(largestUnit)) {
        context->FreeValue(otherValue);
        return context->ThrowRangeError("invalid largestUnit");
    }
    if (smallestUnit != TI_UNIT_INVALID && !tiUnitIsTimeUnit(smallestUnit)) {
        context->FreeValue(otherValue);
        return context->ThrowRangeError("invalid smallestUnit");
    }

    /* Validate smallestUnit <= largestUnit (fineness) */
    if (smallestUnit < largestUnit) {
        context->FreeValue(otherValue);
        return context->ThrowRangeError("smallestUnit must not be larger than largestUnit");
    }

    /* Validate roundingIncrement against maximum for smallestUnit */
    if (smallestUnit != TI_UNIT_INVALID && increment > 1) {
        int64_t maximum;
        switch (smallestUnit) {
        case TI_UNIT_HOUR:        maximum = 24; break;
        case TI_UNIT_MINUTE:      maximum = 60; break;
        case TI_UNIT_SECOND:      maximum = 60; break;
        case TI_UNIT_MILLISECOND: maximum = 1000; break;
        case TI_UNIT_MICROSECOND: maximum = 1000; break;
        case TI_UNIT_NANOSECOND:  maximum = 1000; break;
        default:                  maximum = 0; break;
        }
        if (maximum > 0) {
            int64_t maximumAllowed = maximum - 1; /* inclusive = false */
            if (increment > maximumAllowed || maximum % increment != 0) {
                context->FreeValue(otherValue);
                return context->ThrowRangeError("roundingIncrement does not divide evenly into the unit");
            }
        }
    }

    /* Compute diff in nanoseconds using js_int128_t to avoid overflow */
    if (isSince) {
        totalNanoseconds = tiTimespecToNanoseconds(&s->ts);
        totalNanoseconds -= tiTimespecToNanoseconds(&other->ts);
    } else {
        totalNanoseconds = tiTimespecToNanoseconds(&other->ts);
        totalNanoseconds -= tiTimespecToNanoseconds(&s->ts);
    }

    /* Round to smallestUnit */
    {
        int64_t unitNanoseconds = tiUnitToNanoseconds(smallestUnit);
        int64_t incrementNanoseconds = unitNanoseconds * increment;
        roundedNanoseconds = tiRoundToIncrement128(totalNanoseconds, incrementNanoseconds, mode);
    }

    /* Convert to Duration */
    tiNanosecondsToDuration(roundedNanoseconds, largestUnit, &d);

    context->FreeValue(otherValue);
    return jsCreateDuration(context, &d);

fail:
    context->FreeValue(v);
    context->FreeValue(options);
    context->FreeValue(otherValue);
    return JS_EXCEPTION;
}

/* Temporal.Instant.prototype.until */
/* Temporal.Instant.prototype.subtract */
/* Convert epoch seconds to ISO date components */
void tiEpochSecondToDate(int64_t epochSecond, int64_t *year, int *month, int *day,
                           int *hour, int *minute, int *second)
{
    int64_t days, doy, y, m, d = 1, rem;
    int is_leap;
    static const int mdaysCum[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    
    days = floorDiv64(epochSecond, 86400ULL);
    rem = epochSecond - days * 86400LL;
    
    if (hour) {
        *hour = (int)(rem / 3600);
        rem %= 3600;
    }
    if (minute) {
        *minute = (int)(rem / 60);
        rem %= 60;
    }
    if (second)
        *second = (int)(rem % 60);
    
    /* Find year from days since 1970-01-01 */
    y = 1970;
    if (days >= 0) {
        while (days >= 365 + tiIsLeapYear(y)) {
            days -= 365 + tiIsLeapYear(y);
            y++;
        }
    } else {
        while (days < 0) {
            y--;
            days += 365 + tiIsLeapYear(y);
        }
    }
    is_leap = tiIsLeapYear(y);
    doy = days;
    
    /* Find month from day-of-year */
    for (m = 11; m >= 0; m--) {
        int start = mdaysCum[(int)m];
        if (m >= 2)
            start += is_leap;
        if (doy >= start) {
            d = doy - start + 1;
            break;
        }
    }
    
    if (year)
        *year = y;
    if (month)
        *month = (int)m + 1;
    if (day)
        *day = (int)d;
}

/* Format Instant as ISO string */
static JSValue js_instant_toString(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    JSInstantData *s = (JSInstantData*)context->GetOpaque2(thisValue, jsInstantClassId);
    char buffer[64];
    int64_t year;
    int month, day, hour, minute, second;
    int64_t epochSecond;
    uint32_t nsec;
    int n;
    int64_t unitNanoseconds = 1; /* default nanosecond */
    int showSeconds = 1; /* 1 = show seconds field */
    int frac_digits = -1; /* -1 = auto, 0-9 = explicit */
    int has_smallestUnit = 0;
    int hasTimezone = 0;
    int64_t offset_sec = 0;
    char timeZoneName[64] = "";
    TIRoundingMode mode = ROUND_TRUNC;
    JSValue options = JS_UNDEFINED;
    
    if (!s)
        return JS_EXCEPTION;
    
    /* Parse options if provided */
    if (argumentCount > 0 && !JS_IsUndefined(argumentValues[0])) {
        int fsdIsAuto = 0, fsdNumber = 0;
        JSValue vTimeZone;
        int suValid = 0;
        
        if (!JS_IsObject(argumentValues[0]))
            return context->ThrowTypeError("options must be an object");
        options = context->DupValue(argumentValues[0]);
        
        /* Read all options in spec order before any algorithmic validation */
        /* fractionalSecondDigits */
        {
            int fsd = tiGetFractionalSecondDigitsOption(context, options, &fsdNumber);
            if (fsd < 0) {
                context->FreeValue(options);
                return JS_EXCEPTION;
            }
            if (fsdNumber == -1)
                fsdIsAuto = 1;
            else
                fsdIsAuto = 0;
        }

        /* roundingMode */
        if (tiGetRoundingModeOptionDefault(context, options, &mode, ROUND_TRUNC) < 0) {
            context->FreeValue(options);
            return JS_EXCEPTION;
        }

        /* smallestUnit */
        {
            TIUnit su = TI_UNIT_INVALID;
            if (tiParseUnitOption(context, options, CSTR("smallestUnit"), &su, TI_UNIT_OPT_ALLOW_UNDEFINED, TI_UNIT_INVALID) < 0) {
                context->FreeValue(options);
                return JS_EXCEPTION;
            }
            if (su != TI_UNIT_INVALID) {
                has_smallestUnit = 1;
                switch (su) {
                case TI_UNIT_MINUTE:
                    unitNanoseconds = 60000000000LL; showSeconds = 0; frac_digits = 0; suValid = 1; break;
                case TI_UNIT_SECOND:
                    unitNanoseconds = 1000000000LL; showSeconds = 1; frac_digits = 0; suValid = 1; break;
                case TI_UNIT_MILLISECOND:
                    unitNanoseconds = 1000000LL; showSeconds = 1; frac_digits = 3; suValid = 1; break;
                case TI_UNIT_MICROSECOND:
                    unitNanoseconds = 1000LL; showSeconds = 1; frac_digits = 6; suValid = 1; break;
                case TI_UNIT_NANOSECOND:
                    unitNanoseconds = 1LL; showSeconds = 1; frac_digits = 9; suValid = 1; break;
                default:
                    break;
                }
            }
        }
        
        /* timeZone */
        vTimeZone = context->GetPropertyStr(options, CSTR("timeZone"));
        if (JS_IsException(vTimeZone)) {
            context->FreeValue(options);
            return JS_EXCEPTION;
        }
        if (!JS_IsUndefined(vTimeZone)) {
            int64_t offsetNanoseconds;
            const char *timeZoneString;
            int returnValue;
            if (!JS_IsString(vTimeZone)) {
                context->FreeValue(vTimeZone);
                context->FreeValue(options);
                return context->ThrowTypeError("timeZone must be a string");
            }
            timeZoneString = context->ToCString(vTimeZone);
            returnValue = tiParseTemporalTimezoneString(timeZoneString, &offsetNanoseconds);
            if (returnValue < 0) {
                context->FreeCString(timeZoneString);
                context->FreeValue(vTimeZone);
                context->FreeValue(options);
                return context->ThrowRangeError("invalid time zone");
            }
            if (offsetNanoseconds == 0) {
                /* Named timezone - try full string first, then extract from brackets */
                if (tiTimeZoneFindId(timeZoneString) >= 0) {
                    pstrcpy(timeZoneName, sizeof(timeZoneName), timeZoneString);
                } else {
                    const char *bo = strchr(timeZoneString, '[');
                    const char *byteCode = bo ? strchr(bo, ']') : NULL;
                    if (bo && byteCode && byteCode[1] == '\0' && byteCode > bo + 1) {
                        int innerLength = (int)(byteCode - bo - 1);
                        if (innerLength < (int)sizeof(timeZoneName)) {
                            memcpy(timeZoneName, bo + 1, (size_t)innerLength);
                            timeZoneName[innerLength] = '\0';
                        }
                    }
                }
            } else {
                offset_sec = offsetNanoseconds / 1000000000;
            }
            hasTimezone = 1;
            context->FreeCString(timeZoneString);
            context->FreeValue(vTimeZone);
        } else {
            context->FreeValue(vTimeZone);
        }
        
        context->FreeValue(options);
        
        /* Validate smallestUnit after all reads */
        if (has_smallestUnit && !suValid)
            return context->ThrowRangeError("invalid smallestUnit");

        /* Apply fractionalSecondDigits only if smallestUnit is not present */
        if (!has_smallestUnit && !fsdIsAuto) {
            frac_digits = fsdNumber;
        }
    }
    
    epochSecond = s->ts.secs;
    nsec = s->ts.nsecs;
    
    /* Apply rounding/truncation based on smallestUnit */
    if (unitNanoseconds > 1 || frac_digits >= 0) {
        jsInt128T totalNanoseconds;
        jsInt128T roundedNanoseconds;
        
        /* Use js_int128_t to avoid overflow for large negative epoch seconds */
        totalNanoseconds = tiSecondNanosecondToNanoseconds(epochSecond, nsec);
        
        if (unitNanoseconds > 1) {
            roundedNanoseconds = tiRoundToIncrementAsIfPositive128(totalNanoseconds, unitNanoseconds, mode);
        } else if (frac_digits >= 0) {
            jsInt128T inc = 1;
            int i;
            for (i = 0; i < (9 - frac_digits); i++)
                inc *= 10;
            roundedNanoseconds = tiRoundToIncrementAsIfPositive128(totalNanoseconds, inc, mode);
        } else {
            roundedNanoseconds = totalNanoseconds;
        }
        
        epochSecond = (int64_t)(roundedNanoseconds / 1000000000);
        nsec = (uint32_t)(roundedNanoseconds % 1000000000);
        if (roundedNanoseconds < 0 && nsec != 0) {
            nsec += 1000000000;
            epochSecond -= 1;
        }
    }
    
    /* Apply time zone offset for display */
    if (hasTimezone && timeZoneName[0] != '\0') {
        int timeZoneId = tiTimeZoneFindId(timeZoneName);
        if (timeZoneId >= 0)
            offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, epochSecond);
    }
    if (hasTimezone)
        epochSecond += offset_sec;
    
    /* Round offset to nearest minute for display (half-expand away from zero) */
    if (hasTimezone) {
        if (offset_sec >= 0)
            offset_sec = (offset_sec + 30) / 60 * 60;
        else
            offset_sec = (offset_sec - 30) / 60 * 60;
    }
    
    tiEpochSecondToDate(epochSecond, &year, &month, &day, &hour, &minute, &second);
    
    if (year < 0) {
        n = snprintf(buffer, sizeof(buffer), "-%06" PRId64 "-%02d-%02dT%02d:%02d",
                     -year, month, day, hour, minute);
    } else if (year >= 10000) {
        n = snprintf(buffer, sizeof(buffer), "+%06" PRId64 "-%02d-%02dT%02d:%02d",
                     year, month, day, hour, minute);
    } else {
        n = snprintf(buffer, sizeof(buffer), "%04" PRId64 "-%02d-%02dT%02d:%02d",
                     year, month, day, hour, minute);
    }
    
    if (showSeconds) {
        int m = snprintf(buffer + n, sizeof(buffer) - (size_t)n, ":%02d", second);
        n += m;
        
        if (frac_digits == 0) {
            if (hasTimezone) {
                int offSecond = (int)(offset_sec >= 0 ? offset_sec : -offset_sec);
                snprintf(buffer + n, sizeof(buffer) - (size_t)n, "%c%02d:%02d",
                         offset_sec >= 0 ? '+' : '-', offSecond / 3600, (offSecond % 3600) / 60);
            } else {
                snprintf(buffer + n, sizeof(buffer) - (size_t)n, "Z");
            }
        } else if (frac_digits > 0) {
            char frac[16];
            snprintf(frac, sizeof(frac), "%09u", nsec);
            frac[frac_digits] = '\0';
            if (hasTimezone) {
                int offSecond = (int)(offset_sec >= 0 ? offset_sec : -offset_sec);
                snprintf(buffer + n, sizeof(buffer) - (size_t)n, ".%s%c%02d:%02d", frac,
                         offset_sec >= 0 ? '+' : '-', offSecond / 3600, (offSecond % 3600) / 60);
            } else {
                snprintf(buffer + n, sizeof(buffer) - (size_t)n, ".%sZ", frac);
            }
        } else {
            /* Auto: show only non-zero fraction digits */
            if (nsec > 0) {
                char frac[16];
                int fracN;
                fracN = snprintf(frac, sizeof(frac), "%09u", nsec);
                while (fracN > 0 && frac[fracN - 1] == '0')
                    fracN--;
                frac[fracN] = '\0';
                if (hasTimezone) {
                    int offSecond = (int)(offset_sec >= 0 ? offset_sec : -offset_sec);
                    snprintf(buffer + n, sizeof(buffer) - (size_t)n, ".%s%c%02d:%02d", frac,
                             offset_sec >= 0 ? '+' : '-', offSecond / 3600, (offSecond % 3600) / 60);
                } else {
                    snprintf(buffer + n, sizeof(buffer) - (size_t)n, ".%sZ", frac);
                }
            } else {
                if (hasTimezone) {
                    int offSecond = (int)(offset_sec >= 0 ? offset_sec : -offset_sec);
                    snprintf(buffer + n, sizeof(buffer) - (size_t)n, "%c%02d:%02d",
                             offset_sec >= 0 ? '+' : '-', offSecond / 3600, (offSecond % 3600) / 60);
                } else {
                    snprintf(buffer + n, sizeof(buffer) - (size_t)n, "Z");
                }
            }
        }
    } else {
        if (hasTimezone) {
            int offSecond = (int)(offset_sec >= 0 ? offset_sec : -offset_sec);
            snprintf(buffer + n, sizeof(buffer) - (size_t)n, "%c%02d:%02d",
                     offset_sec >= 0 ? '+' : '-', offSecond / 3600, (offSecond % 3600) / 60);
        } else {
            snprintf(buffer + n, sizeof(buffer) - (size_t)n, "Z");
        }
    }
    
    return context->NewString(CString::FromArray(buffer));
}

static const JSCFunctionListEntry jsInstantPrototypeFunctions[] = {
    JS_CGETSET_DEF("epochMilliseconds", js_instant_get_epochMilliseconds, NULL),
    JS_CGETSET_DEF("epochNanoseconds", js_instant_get_epochNanoseconds, NULL),
    JS_CFUNC_DEF("equals", 1, jsInstantEquals),
    JS_CFUNC_DEF("toString", 0, js_instant_toString),
    JS_CFUNC_DEF("toJSON", 0, js_instant_toJSON),
    JS_CFUNC_DEF("toLocaleString", 0, js_instant_toLocaleString),
    JS_CFUNC_DEF("toZonedDateTimeISO", 1, js_instant_toZonedDateTimeISO),
    JS_CFUNC_MAGIC_DEF("add", 1, jsInstantAddSubtract, 1),
    JS_CFUNC_MAGIC_DEF("subtract", 1, jsInstantAddSubtract, 0),
    JS_CFUNC_MAGIC_DEF("until", 1, jsInstantDifference, 0),
    JS_CFUNC_MAGIC_DEF("since", 1, jsInstantDifference, 1),
    JS_CFUNC_DEF("round", 1, jsInstantRound),
    JS_CFUNC_DEF("valueOf", 0, js_instant_valueOf),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Temporal.Instant", JS_PROP_CONFIGURABLE),
};

static const JSCFunctionListEntry jsInstantStaticFunctions[] = {
    JS_CFUNC_DEF("from", 1, jsInstantFrom),
    JS_CFUNC_DEF("fromEpochMilliseconds", 1, js_instant_fromEpochMilliseconds),
    JS_CFUNC_DEF("fromEpochNanoseconds", 1, js_instant_fromEpochNanoseconds),
    JS_CFUNC_DEF("compare", 2, jsInstantCompare),
};

int jsAddInstant(JSContext *context, JSValue temporalObject)
{
    JSValue constructor;
    
    JS_NewClassID(&jsInstantClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsInstantClassId, &jsInstantClass);
    
    constructor = context->NewCConstructor((int)jsInstantClassId, CSTR("Instant"),
                               (JSCFunction *)jsInstantConstructor, 1,
                               JS_CFUNC_constructor, 0,
                               JS_UNDEFINED,
                               jsInstantStaticFunctions, countof(jsInstantStaticFunctions),
                               jsInstantPrototypeFunctions, countof(jsInstantPrototypeFunctions),
                               JS_NEW_CTOR_NO_GLOBAL);
    if (JS_IsException(constructor))
        return -1;
    if (context->DefinePropertyValueStr(temporalObject, CSTR("Instant"), constructor,
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
        return -1;
    return 0;
}
