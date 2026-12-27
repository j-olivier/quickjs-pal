/*
 * QuickJS Temporal.PlainTime implementation
 */

#include <string.h>
#include <math.h>

#include "internal.h"
#include "util/cutils.h"
#include "temporal_private.h"

JSClassID jsPlaintimeClassId;

static void jsPlaintimeFinalizer(JSRuntime *runtime, JSValue value)
{
    JSPlainTimeData *s = (JSPlainTimeData*)JS_GetOpaque(value, jsPlaintimeClassId);
    if (s)
        runtime->Free(s);
}

static const JSClassDef jsPlaintimeClass = {
    "Temporal.PlainTime",
    .finalizer = jsPlaintimeFinalizer,
};

static JSValue jsCreatePlaintime2(JSContext *context, JSValueConst new_target, const JSPlainTimeData *t)
{
    JSPlainTimeData *s;
    JSValue object;
    s = (JSPlainTimeData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;
    *s = *t;
    object = context->CreateFromConstructor(new_target, jsPlaintimeClassId);
    if (JS_IsException(object)) {
        jsFree(context, s);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(object, s);
    return object;
}

JSValue jsCreatePlaintime(JSContext *context, const JSPlainTimeData *t)
{
    return jsCreatePlaintime2(context, JS_UNDEFINED, t);
}

/* Forward declaration */
JSValue jsPlaintimeFrom(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues);

static int plainTimeToIntegerWithTruncation(JSContext *context, JSValueConst value, int *pres)
{
    double d;
    if (JS_IsUndefined(value)) {
        *pres = 0;
        return 0;
    }
    if (context->ToFloat64(&d, value))
        return -1;
    if (!isfinite(d)) {
        context->ThrowRangeError("value must be an integer");
        return -1;
    }
    if (d < INT32_MIN || d > INT32_MAX) {
        context->ThrowRangeError("value out of range");
        return -1;
    }
    *pres = (int)(d < 0 ? ceil(d) : floor(d));
    return 0;
}

/* Validate time fields */
static int plainTimeIsValidTime(int hour, int minute, int second,
                             int millisecond, int microsecond, int nanosecond)
{
    if (hour < 0 || hour > 23)
        return 0;
    if (minute < 0 || minute > 59)
        return 0;
    if (second < 0 || second > 59)
        return 0;
    if (millisecond < 0 || millisecond > 999)
        return 0;
    if (microsecond < 0 || microsecond > 999)
        return 0;
    if (nanosecond < 0 || nanosecond > 999)
        return 0;
    return 1;
}

/* Temporal.PlainTime constructor */
static JSValue jsPlaintimeConstructor(JSContext *context, JSValueConst new_target,
                                         int argumentCount, JSValueConst *argumentValues)
{
    JSPlainTimeData t = {0};
    if (argumentCount > 0 && plainTimeToIntegerWithTruncation(context, argumentValues[0], &t.hour) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 1 && plainTimeToIntegerWithTruncation(context, argumentValues[1], &t.minute) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 2 && plainTimeToIntegerWithTruncation(context, argumentValues[2], &t.second) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 3 && plainTimeToIntegerWithTruncation(context, argumentValues[3], &t.millisecond) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 4 && plainTimeToIntegerWithTruncation(context, argumentValues[4], &t.microsecond) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 5 && plainTimeToIntegerWithTruncation(context, argumentValues[5], &t.nanosecond) < 0)
        return JS_EXCEPTION;
    if (!plainTimeIsValidTime(t.hour, t.minute, t.second, t.millisecond, t.microsecond, t.nanosecond))
        return context->ThrowRangeError("invalid PlainTime");
    return jsCreatePlaintime2(context, new_target, &t);
}

/* Getters */
enum {
    PLAINTIME_HOUR = 0,
    PLAINTIME_MINUTE,
    PLAINTIME_SECOND,
    PLAINTIME_MILLISECOND,
    PLAINTIME_MICROSECOND,
    PLAINTIME_NANOSECOND,
};

static JSValue jsPlaintimeGetField(JSContext *context, JSValueConst thisValue, int magic)
{
    JSPlainTimeData *s = (JSPlainTimeData*)context->GetOpaque2(thisValue, jsPlaintimeClassId);
    if (!s)
        return JS_EXCEPTION;
    switch (magic) {
    case PLAINTIME_HOUR: return context->NewInt32(s->hour);
    case PLAINTIME_MINUTE: return context->NewInt32(s->minute);
    case PLAINTIME_SECOND: return context->NewInt32(s->second);
    case PLAINTIME_MILLISECOND: return context->NewInt32(s->millisecond);
    case PLAINTIME_MICROSECOND: return context->NewInt32(s->microsecond);
    case PLAINTIME_NANOSECOND: return context->NewInt32(s->nanosecond);
    default: return JS_UNDEFINED;
    }
}

/* Temporal.PlainTime.prototype.equals */
static JSValue jsPlaintimeEquals(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSPlainTimeData *s, *other;
    JSValue otherValue;
    int returnValue;
    s = (JSPlainTimeData*)context->GetOpaque2(thisValue, jsPlaintimeClassId);
    if (!s)
        return JS_EXCEPTION;
    otherValue = jsPlaintimeFrom(context, JS_UNDEFINED, 1, argumentValues);
    if (JS_IsException(otherValue))
        return JS_EXCEPTION;
    other = (JSPlainTimeData*)JS_GetOpaque(otherValue, jsPlaintimeClassId);
    if (!other) {
        context->FreeValue(otherValue);
        return context->NewBool(0);
    }
    returnValue = s->hour == other->hour && s->minute == other->minute &&
          s->second == other->second && s->millisecond == other->millisecond &&
          s->microsecond == other->microsecond && s->nanosecond == other->nanosecond;
    context->FreeValue(otherValue);
    return context->NewBool(returnValue);
}

/* Format PlainTime as ISO string */
static JSValue js_plaintime_toString(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSPlainTimeData *s;
    JSPlainTimeData rounded = {0};
    char buffer[64];
    int n;
    int precision_type = -1; /* -1 = auto, 0 = second, 1-9 = digits, 10 = minute, 11 = second, 12 = ms, 13 = us, 14 = ns */
    int fsdIsAuto = 1;
    int fsdValue = 0;
    TIUnit smallestUnit = TI_UNIT_INVALID;
    TIRoundingMode roundingMode = ROUND_TRUNC;
    int has_smallestUnit = 0;
    s = (JSPlainTimeData*)context->GetOpaque2(thisValue, jsPlaintimeClassId);
    if (!s)
        return JS_EXCEPTION;

    if (argumentCount >= 1 && !JS_IsUndefined(argumentValues[0])) {
        if (!JS_IsObject(argumentValues[0]))
            return context->ThrowTypeError("options must be an object");

        /* Step 1: Read fractionalSecondDigits */
        {
            int fsd = tiGetFractionalSecondDigitsOption(context, argumentValues[0], &fsdValue);
            if (fsd < 0)
                return JS_EXCEPTION;
            if (fsdValue != -1)
                fsdIsAuto = 0;
        }

        /* Step 2: Read roundingMode */
        {
            TIRoundingMode mode;
            if (tiGetRoundingModeOptionDefault(context, argumentValues[0], &mode, ROUND_TRUNC) < 0)
                return JS_EXCEPTION;
            roundingMode = mode;
        }

        /* Step 3: Read smallestUnit */
        {
            TIUnit unit;
            if (tiParseUnitOption(context, argumentValues[0], CSTR("smallestUnit"), &unit, TI_UNIT_OPT_ALLOW_UNDEFINED, TI_UNIT_INVALID) < 0)
                return JS_EXCEPTION;
            if (unit != TI_UNIT_INVALID) {
                smallestUnit = unit;
                has_smallestUnit = 1;
            }
        }
    }

    /* Validation */
    if (has_smallestUnit && (smallestUnit == TI_UNIT_INVALID || smallestUnit < TI_UNIT_MINUTE || smallestUnit > TI_UNIT_NANOSECOND))
        return context->ThrowRangeError("invalid smallestUnit");

    /* Determine precision: smallestUnit overrides fractionalSecondDigits */
    if (has_smallestUnit && smallestUnit >= TI_UNIT_MINUTE && smallestUnit <= TI_UNIT_NANOSECOND) {
        precision_type = tiPrecisionFromSmallestUnit(smallestUnit);
    } else if (!fsdIsAuto) {
        precision_type = fsdValue;
    } else {
        precision_type = -1; /* auto */
    }

    /* Apply rounding if precision is not auto and not nanosecond (increment > 1) */
    rounded = *s;
    if (precision_type >= 0 && precision_type != 14) {
        int64_t totalNanoseconds = ((int64_t)s->hour * 3600 + s->minute * 60 + s->second) * 1000000000LL
                         + s->millisecond * 1000000LL + s->microsecond * 1000LL + s->nanosecond;
        int64_t incrementNanoseconds;

        switch (precision_type) {
        case 0:
        case 11:
            incrementNanoseconds = 1000000000LL;
            break;
        case 10:
            incrementNanoseconds = 60000000000LL;
            break;
        case 12:
            incrementNanoseconds = 1000000LL;
            break;
        case 13:
            incrementNanoseconds = 1000LL;
            break;
        default: /* 1-9 digits */
            incrementNanoseconds = 1;
            {
                int i;
                for (i = 0; i < 9 - precision_type; i++) incrementNanoseconds *= 10;
            }
            break;
        }

        int64_t roundedNanoseconds = tiRoundToIncrementAsIfPositive(totalNanoseconds, incrementNanoseconds, roundingMode);
        roundedNanoseconds %= 86400000000000LL;

        rounded.hour = (int)(roundedNanoseconds / 3600000000000LL);
        roundedNanoseconds %= 3600000000000LL;
        rounded.minute = (int)(roundedNanoseconds / 60000000000LL);
        roundedNanoseconds %= 60000000000LL;
        rounded.second = (int)(roundedNanoseconds / 1000000000LL);
        roundedNanoseconds %= 1000000000LL;
        rounded.millisecond = (int)(roundedNanoseconds / 1000000LL);
        roundedNanoseconds %= 1000000LL;
        rounded.microsecond = (int)(roundedNanoseconds / 1000LL);
        rounded.nanosecond = (int)(roundedNanoseconds % 1000LL);
    }

    /* Format */
    if (precision_type == 10) { /* minute */
        n = snprintf(buffer, sizeof(buffer), "%02d:%02d", rounded.hour, rounded.minute);
    } else {
        n = snprintf(buffer, sizeof(buffer), "%02d:%02d:%02d",
                     rounded.hour, rounded.minute, rounded.second);

        if (precision_type != 0 && precision_type != 11) {
            /* Add fractional part */
            int digits = 9;
            if (precision_type >= 1 && precision_type <= 9)
                digits = precision_type;
            else if (precision_type == 12)
                digits = 3;
            else if (precision_type == 13)
                digits = 6;
            else if (precision_type == 14)
                digits = 9;

            char frac[16];
            snprintf(frac, sizeof(frac), "%03d%03d%03d",
                     rounded.millisecond, rounded.microsecond, rounded.nanosecond);

            if (precision_type == -1) {
                /* auto: drop trailing zeros */
                while (digits > 0 && frac[digits - 1] == '0')
                    digits--;
            }

            if (digits > 0) {
                frac[digits] = '\0';
                snprintf(buffer + n, sizeof(buffer) - (size_t)n, ".%s", frac);
            }
        }
    }

    return context->NewString(CString::FromArray(buffer));
}


static JSValue js_plaintime_toJSON(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    return js_plaintime_toString(context, thisValue, 0, NULL);
}

static JSValue js_plaintime_toLocaleString(JSContext *context, JSValueConst thisValue,
                                            int argumentCount, JSValueConst *argumentValues)
{
    JSPlainTimeData *s = (JSPlainTimeData*)context->GetOpaque2(thisValue, jsPlaintimeClassId);
    if (!s)
        return JS_EXCEPTION;
    return ti_temporal_toLocaleString(context, thisValue, argumentCount, argumentValues, 2, js_plaintime_toString);
}

static JSValue js_plaintime_valueOf(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    (void)thisValue;
    return context->ThrowTypeError("cannot compare Temporal.PlainTime with < or >");
}

/* Temporal.PlainTime.compare */
static JSValue jsPlaintimeCompare(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)thisValue;
    JSPlainTimeData *s1, *s2;
    JSValue a, b;
    int cmp;
    a = jsPlaintimeFrom(context, JS_UNDEFINED, 1, &argumentValues[0]);
    if (JS_IsException(a))
        return JS_EXCEPTION;
    b = jsPlaintimeFrom(context, JS_UNDEFINED, 1, &argumentValues[1]);
    if (JS_IsException(b)) {
        context->FreeValue(a);
        return JS_EXCEPTION;
    }
    s1 = (JSPlainTimeData*)JS_GetOpaque(a, jsPlaintimeClassId);
    s2 = (JSPlainTimeData*)JS_GetOpaque(b, jsPlaintimeClassId);
    if (!s1 || !s2) {
        context->FreeValue(a);
        context->FreeValue(b);
        return context->ThrowTypeError("compare arguments must be PlainTime objects");
    }
    if (s1->hour != s2->hour) {
        cmp = s1->hour < s2->hour ? -1 : 1;
    } else if (s1->minute != s2->minute) {
        cmp = s1->minute < s2->minute ? -1 : 1;
    } else if (s1->second != s2->second) {
        cmp = s1->second < s2->second ? -1 : 1;
    } else if (s1->millisecond != s2->millisecond) {
        cmp = s1->millisecond < s2->millisecond ? -1 : 1;
    } else if (s1->microsecond != s2->microsecond) {
        cmp = s1->microsecond < s2->microsecond ? -1 : 1;
    } else if (s1->nanosecond != s2->nanosecond) {
        cmp = s1->nanosecond < s2->nanosecond ? -1 : 1;
    } else {
        cmp = 0;
    }
    context->FreeValue(a);
    context->FreeValue(b);
    return context->NewInt32(cmp);
}

/* Helper: convert PlainTime to total nanoseconds from midnight */
static int64_t plainTimeToNanoseconds(const JSPlainTimeData *t)
{
    return ((int64_t)t->hour * 3600000000000LL +
            (int64_t)t->minute * 60000000000LL +
            (int64_t)t->second * 1000000000LL +
            (int64_t)t->millisecond * 1000000LL +
            (int64_t)t->microsecond * 1000LL +
            (int64_t)t->nanosecond);
}

/* Helper: convert nanoseconds from midnight to PlainTime */
static void plainTimeFromNanoseconds(int64_t ns, JSPlainTimeData *t)
{
    int64_t rem;
    t->hour = (int)(ns / 3600000000000LL);
    rem = ns % 3600000000000LL;
    if (rem < 0) {
        t->hour -= 1;
        rem += 3600000000000LL;
    }
    t->minute = (int)(rem / 60000000000LL);
    rem = rem % 60000000000LL;
    t->second = (int)(rem / 1000000000LL);
    rem = rem % 1000000000LL;
    t->millisecond = (int)(rem / 1000000LL);
    rem = rem % 1000000LL;
    t->microsecond = (int)(rem / 1000LL);
    t->nanosecond = (int)(rem % 1000LL);
}

/* Temporal.PlainTime.prototype.add */
static JSValue jsPlaintimeAddSubtract(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues,
                                          int isAdd)
{
    (void)argumentCount;
    JSPlainTimeData *s;
    JSDurationData d;
    int64_t resultNanoseconds;
    JSPlainTimeData result;
    int sign = isAdd ? 1 : -1;
    s = (JSPlainTimeData*)context->GetOpaque2(thisValue, jsPlaintimeClassId);
    if (!s)
        return JS_EXCEPTION;
    if (jsToTemporalDuration(context, argumentValues[0], &d) < 0)
        return JS_EXCEPTION;
    if (durationHasMixedSigns(&d))
        return context->ThrowRangeError("mixed signs in duration fields");
    if (durationIsOutOfRange(&d))
        return context->ThrowRangeError("duration out of range");
    {
        jsInt128T total = (jsInt128T)plainTimeToNanoseconds(s) +
            sign * tiDurationTimeFieldsToNanoseconds(&d);
        /* Wrap around 24 hours */
        total = ((total % 86400000000000LL) + 86400000000000LL) % 86400000000000LL;
        resultNanoseconds = (int64_t)total;
    }
    plainTimeFromNanoseconds(resultNanoseconds, &result);
    return jsCreatePlaintime(context, &result);
}

/* Temporal.PlainTime.prototype.round */
static JSValue jsPlaintimeRound(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSPlainTimeData *s;
    JSValue options = JS_UNDEFINED;
    JSValue v = JS_UNDEFINED;
    TIUnit smallestUnit = TI_UNIT_INVALID;
    TIRoundingMode mode = ROUND_HALF_EXPAND;
    int64_t increment = 1;
    int64_t totalNanoseconds, roundedNanoseconds, unitNanoseconds;
    JSPlainTimeData result;

    s = (JSPlainTimeData*)context->GetOpaque2(thisValue, jsPlaintimeClassId);
    if (!s)
        return JS_EXCEPTION;
    if (JS_IsString(argumentValues[0])) {
        size_t length;
        const char *str = context->ToCStringLen(&length, argumentValues[0]);
        if (!str)
            return JS_EXCEPTION;
        options = context->NewObjectProto(JS_NULL);
        context->SetPropertyStr(options, CSTR("smallestUnit"), context->NewStringLen(str, length));
        context->FreeCString(str);
    } else if (!JS_IsObject(argumentValues[0])) {
        return context->ThrowTypeError("round options must be an object or string");
    } else {
        options = context->DupValue(argumentValues[0]);
    }

    if (tiGetRoundingIncrementOption(context, options, &increment) < 0) {
        context->FreeValue(options);
        return JS_EXCEPTION;
    }
    if (tiGetRoundingModeOption(context, options, &mode) < 0) {
        context->FreeValue(options);
        return JS_EXCEPTION;
    }
    if (tiParseUnitOption(context, options, CSTR("smallestUnit"), &smallestUnit, 0, (TIUnit)0) < 0) {
        context->FreeValue(options);
        return JS_EXCEPTION;
    }
    if (smallestUnit < TI_UNIT_HOUR || smallestUnit > TI_UNIT_NANOSECOND) {
        context->ThrowRangeError("invalid smallestUnit");
        context->FreeValue(options);
        return JS_EXCEPTION;
    }
    /* Validate roundingIncrement against per-unit maximum (inclusive = false) */
    {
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
        if (increment >= maximum || maximum % increment != 0) {
            context->ThrowRangeError("roundingIncrement does not divide evenly into the unit");
            goto roundFail;
        }
    }



    totalNanoseconds = plainTimeToNanoseconds(s);

    switch (smallestUnit) {
    case TI_UNIT_HOUR: unitNanoseconds = 3600000000000LL; break;
    case TI_UNIT_MINUTE: unitNanoseconds = 60000000000LL; break;
    case TI_UNIT_SECOND: unitNanoseconds = 1000000000LL; break;
    case TI_UNIT_MILLISECOND: unitNanoseconds = 1000000LL; break;
    case TI_UNIT_MICROSECOND: unitNanoseconds = 1000LL; break;
    case TI_UNIT_NANOSECOND: unitNanoseconds = 1LL; break;
    default: unitNanoseconds = 1LL; break;
    }

    roundedNanoseconds = tiRoundToIncrement(totalNanoseconds, unitNanoseconds * increment, mode);
    /* Wrap around midnight for PlainTime */
    roundedNanoseconds = roundedNanoseconds % 86400000000000LL;
    if (roundedNanoseconds < 0)
        roundedNanoseconds += 86400000000000LL;
    plainTimeFromNanoseconds(roundedNanoseconds, &result);
    context->FreeValue(options);
    return jsCreatePlaintime(context, &result);

roundFail:
    context->FreeValue(v);
    context->FreeValue(options);
    return JS_EXCEPTION;
}

/* Helper: convert nanoseconds to JSDurationData for PlainTime difference */
static void plainTimeNanosecondsToDuration(int64_t ns, TIUnit largestUnit, JSDurationData *d)
{
    int64_t rem;
    int sign = (ns < 0) ? -1 : 1;
    memset(d, 0, sizeof(*d));
    if (ns < 0)
        ns = -ns;

    if (largestUnit == TI_UNIT_HOUR) {
        d->hours = sign * (ns / 3600000000000LL);
        rem = ns % 3600000000000LL;
    } else {
        d->hours = 0;
        rem = ns;
    }

    if (largestUnit == TI_UNIT_MINUTE) {
        d->minutes = sign * (rem / 60000000000LL);
        rem = rem % 60000000000LL;
    } else if (largestUnit == TI_UNIT_HOUR) {
        d->minutes = sign * (rem / 60000000000LL);
        rem = rem % 60000000000LL;
    } else {
        d->minutes = 0;
    }

    if (largestUnit == TI_UNIT_SECOND) {
        d->seconds = sign * (rem / 1000000000LL);
        rem = rem % 1000000000LL;
    } else if (largestUnit == TI_UNIT_HOUR || largestUnit == TI_UNIT_MINUTE) {
        d->seconds = sign * (rem / 1000000000LL);
        rem = rem % 1000000000LL;
    } else {
        d->seconds = 0;
    }

    if (largestUnit == TI_UNIT_MILLISECOND) {
        d->milliseconds = sign * (rem / 1000000LL);
        rem = rem % 1000000LL;
    } else if (largestUnit < TI_UNIT_MILLISECOND) {
        d->milliseconds = sign * (rem / 1000000LL);
        rem = rem % 1000000LL;
    } else {
        d->milliseconds = 0;
    }

    if (largestUnit == TI_UNIT_MICROSECOND) {
        d->microseconds.int128Value = sign * (rem / 1000LL);
        rem = rem % 1000LL;
    } else if (largestUnit < TI_UNIT_MICROSECOND) {
        d->microseconds.int128Value = sign * (rem / 1000LL);
        rem = rem % 1000LL;
    } else {
        d->microseconds.int128Value = 0;
    }

    if (largestUnit == TI_UNIT_NANOSECOND) {
        d->nanoseconds.int128Value = sign * rem;
    } else if (largestUnit < TI_UNIT_NANOSECOND) {
        d->nanoseconds.int128Value = sign * rem;
    } else {
        d->nanoseconds.int128Value = 0;
    }
}

/* Temporal.PlainTime.prototype.until */
static JSValue jsPlaintimeDifference(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues, int isSince)
{
    JSPlainTimeData *s, *other;
    JSValue otherValue = JS_UNDEFINED;
    JSValue options = JS_UNDEFINED;
    JSDurationData d;
    TIUnit smallestUnit = TI_UNIT_INVALID, largestUnit = TI_UNIT_INVALID;
    TIRoundingMode mode = ROUND_TRUNC;
    int64_t increment = 1;
    int64_t thisNanoseconds, otherNanoseconds, diffNanoseconds;

    s = (JSPlainTimeData*)context->GetOpaque2(thisValue, jsPlaintimeClassId);
    if (!s)
        return JS_EXCEPTION;
    otherValue = jsPlaintimeFrom(context, JS_UNDEFINED, 1, argumentValues);
    if (JS_IsException(otherValue))
        return JS_EXCEPTION;
    other = (JSPlainTimeData*)JS_GetOpaque(otherValue, jsPlaintimeClassId);
    if (!other) {
        context->FreeValue(otherValue);
        return JS_EXCEPTION;
    }

    if (argumentCount >= 2 && !JS_IsUndefined(argumentValues[1])) {
        if (!JS_IsObject(argumentValues[1])) {
            context->FreeValue(otherValue);
            return context->ThrowTypeError("options must be an object");
        }
        options = context->DupValue(argumentValues[1]);

        if (tiParseUnitOption(context, options, CSTR("largestUnit"), &largestUnit, TI_UNIT_OPT_ALLOW_UNDEFINED | TI_UNIT_OPT_ALLOW_AUTO, TI_UNIT_INVALID) < 0)
            goto fail;
        if (tiGetRoundingIncrementOption(context, options, &increment) < 0)
            goto fail;
        if (tiGetRoundingModeOptionDefault(context, options, &mode, ROUND_TRUNC) < 0)
            goto fail;
        if (tiParseUnitOption(context, options, CSTR("smallestUnit"), &smallestUnit, TI_UNIT_OPT_ALLOW_UNDEFINED, TI_UNIT_INVALID) < 0)
            goto fail;

        /* Validate unit restrictions */
        if (largestUnit != TI_UNIT_INVALID && largestUnit != TI_UNIT_AUTO && largestUnit < TI_UNIT_HOUR) {
            context->ThrowRangeError("invalid largestUnit");
            goto fail;
        }
        if (smallestUnit != TI_UNIT_INVALID && smallestUnit < TI_UNIT_HOUR) {
            context->ThrowRangeError("invalid smallestUnit");
            goto fail;
        }
        /* Validate roundingIncrement against per-unit maximum (inclusive = false) */
        {
            int64_t maximum;
            TIUnit effSu = (smallestUnit == TI_UNIT_INVALID) ? TI_UNIT_NANOSECOND : smallestUnit;
            switch (effSu) {
            case TI_UNIT_HOUR:        maximum = 24; break;
            case TI_UNIT_MINUTE:      maximum = 60; break;
            case TI_UNIT_SECOND:      maximum = 60; break;
            case TI_UNIT_MILLISECOND: maximum = 1000; break;
            case TI_UNIT_MICROSECOND: maximum = 1000; break;
            case TI_UNIT_NANOSECOND:  maximum = 1000; break;
            default:                  maximum = 0; break;
            }
            if (increment >= maximum || maximum % increment != 0) {
                context->ThrowRangeError("roundingIncrement does not divide evenly into the unit");
                goto fail;
            }
        }
        /* Validate largestUnit >= smallestUnit in magnitude */
        {
            TIUnit effLu = (largestUnit == TI_UNIT_INVALID || largestUnit == TI_UNIT_AUTO) ? TI_UNIT_HOUR : largestUnit;
            TIUnit effSu = (smallestUnit == TI_UNIT_INVALID) ? TI_UNIT_NANOSECOND : smallestUnit;
            if (effLu > effSu) {
                context->ThrowRangeError("largestUnit must be larger than smallestUnit");
                goto fail;
            }
        }
        context->FreeValue(options);
        options = JS_UNDEFINED;
    }

    thisNanoseconds = plainTimeToNanoseconds(s);
    otherNanoseconds = plainTimeToNanoseconds(other);
    diffNanoseconds = isSince ? (thisNanoseconds - otherNanoseconds) : (otherNanoseconds - thisNanoseconds);

    {
        int64_t unitNanoseconds;
        TIUnit su = smallestUnit;
        if (su == -1)
            su = TI_UNIT_NANOSECOND;
        switch (su) {
        case TI_UNIT_HOUR: unitNanoseconds = 3600000000000LL; break;
        case TI_UNIT_MINUTE: unitNanoseconds = 60000000000LL; break;
        case TI_UNIT_SECOND: unitNanoseconds = 1000000000LL; break;
        case TI_UNIT_MILLISECOND: unitNanoseconds = 1000000LL; break;
        case TI_UNIT_MICROSECOND: unitNanoseconds = 1000LL; break;
        case TI_UNIT_NANOSECOND: unitNanoseconds = 1LL; break;
        default: unitNanoseconds = 1LL; break;
        }
        diffNanoseconds = tiRoundToIncrement(diffNanoseconds, unitNanoseconds * increment, mode);
    }

    if (largestUnit == TI_UNIT_INVALID || largestUnit == TI_UNIT_AUTO)
        largestUnit = TI_UNIT_HOUR;
    plainTimeNanosecondsToDuration(diffNanoseconds, largestUnit, &d);
    context->FreeValue(otherValue);
    return jsCreateDuration(context, &d);

fail:
    context->FreeValue(options);
    context->FreeValue(otherValue);
    return JS_EXCEPTION;
}

/* Temporal.PlainTime.from */
JSValue jsPlaintimeFrom(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    JSPlainTimeData t = {0};
    JSValue value, result = JS_UNDEFINED;
    value = argumentValues[0];
    if (JS_IsObject(value)) {
        JSPlainTimeData *s = (JSPlainTimeData*)JS_GetOpaque(value, jsPlaintimeClassId);
        if (s) {
            result = jsCreatePlaintime(context, s);
        }
        if (JS_IsUndefined(result)) {
            JSPlainDateTimeData *pdt = (JSPlainDateTimeData*)JS_GetOpaque(value, jsPlaindatetimeClassId);
            if (pdt) {
                JSPlainTimeData pt;
                pt.hour = pdt->hour;
                pt.minute = pdt->minute;
                pt.second = pdt->second;
                pt.millisecond = pdt->millisecond;
                pt.microsecond = pdt->microsecond;
                pt.nanosecond = pdt->nanosecond;
                result = jsCreatePlaintime(context, &pt);
            }
        }
        if (JS_IsUndefined(result)) {
            JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(value, jsZoneddatetimeClassId);
            if (zdt) {
                JSPlainTimeData pt;
                /* Convert epoch nanoseconds to time of day, applying timezone offset */
                jsInt128T ns = tiTimespecToNanoseconds(&zdt->ts);
                {
                    int64_t offsetNanoseconds = 0;
                    int returnValue = tiParseTemporalTimezoneString(zdt->timeZone, &offsetNanoseconds);
                    if (returnValue == 0) {
                        ns += offsetNanoseconds;
                    }
                }
                {
                    int64_t dayNanoseconds = 86400000000000LL;
                    int64_t rem = (int64_t)(ns % dayNanoseconds);
                    if (rem < 0) rem += dayNanoseconds;
                    plainTimeFromNanoseconds(rem, &pt);
                }
                result = jsCreatePlaintime(context, &pt);
            }
        }
        if (!JS_IsUndefined(result)) {
            /* Read options for PlainTime/PlainDateTime/ZonedDateTime instances */
            if (argumentCount >= 2) {
                if (JS_IsNull(argumentValues[1])) {
                    context->FreeValue(result);
                    return context->ThrowTypeError("options must be an object");
                }
                if (!JS_IsUndefined(argumentValues[1])) {
                    if (!JS_IsObject(argumentValues[1])) {
                        context->FreeValue(result);
                        return context->ThrowTypeError("options must be an object");
                    }
                    {
                        int oc = 1;
                        if (tiGetOverflowOption(context, argumentValues[1], &oc) < 0) {
                            context->FreeValue(result);
                            return JS_EXCEPTION;
                        }
                    }
                }
            }
            return result;
        }
        /* Property bag */
        {
            TIPreparedFields fields;
            if (tiPrepareCalendarFields(context, value,
                                            TI_FIELD_HOUR | TI_FIELD_MINUTE | TI_FIELD_SECOND |
                                            TI_FIELD_MILLISECOND | TI_FIELD_MICROSECOND | TI_FIELD_NANOSECOND,
                                            0, 0, &fields, CAL_ISO8601) < 0)
                return JS_EXCEPTION;
            if (!fields.presentMask)
                return context->ThrowTypeError("invalid PlainTime");
            if (fields.presentMask & TI_FIELD_HOUR) t.hour = fields.hour;
            if (fields.presentMask & TI_FIELD_MINUTE) t.minute = fields.minute;
            if (fields.presentMask & TI_FIELD_SECOND) t.second = fields.second;
            if (fields.presentMask & TI_FIELD_MILLISECOND) t.millisecond = fields.millisecond;
            if (fields.presentMask & TI_FIELD_MICROSECOND) t.microsecond = fields.microsecond;
            if (fields.presentMask & TI_FIELD_NANOSECOND) t.nanosecond = fields.nanosecond;
        }
        /* Now read options */
        {
            int overflowReject = 0;
            if (argumentCount >= 2) {
                if (JS_IsNull(argumentValues[1]))
                    return context->ThrowTypeError("options must be an object");
                if (!JS_IsUndefined(argumentValues[1])) {
                    if (!JS_IsObject(argumentValues[1]))
                        return context->ThrowTypeError("options must be an object");
                    {
                        int oc = 1;
                        if (tiGetOverflowOption(context, argumentValues[1], &oc) < 0)
                            return JS_EXCEPTION;
                        if (!oc)
                            overflowReject = 1;
                    }
                }
            }
            /* Handle leap second: second 60 is normalized to 59 with constrain, rejected with reject */
            if (t.second == 60) {
                if (overflowReject)
                    return context->ThrowRangeError("invalid PlainTime");
                t.second = 59;
            }
            if (!overflowReject) {
                if (t.hour < 0) t.hour = 0;
                if (t.hour > 23) t.hour = 23;
                if (t.minute < 0) t.minute = 0;
                if (t.minute > 59) t.minute = 59;
                if (t.second < 0) t.second = 0;
                if (t.second > 59) t.second = 59;
                if (t.millisecond < 0) t.millisecond = 0;
                if (t.millisecond > 999) t.millisecond = 999;
                if (t.microsecond < 0) t.microsecond = 0;
                if (t.microsecond > 999) t.microsecond = 999;
                if (t.nanosecond < 0) t.nanosecond = 0;
                if (t.nanosecond > 999) t.nanosecond = 999;
            }
        }
        if (!plainTimeIsValidTime(t.hour, t.minute, t.second, t.millisecond, t.microsecond, t.nanosecond))
            return context->ThrowRangeError("invalid PlainTime");
        return jsCreatePlaintime(context, &t);
    }
    if (JS_IsString(value)) {
        const char *str = context->ToCString(value);
        TISODateTimeParseResult r = {0};
        if (!str)
            return JS_EXCEPTION;
        if (tiParseIsoDatetimeString(context, str, &r, TI_PARSE_PLAIN_TIME) < 0) {
            context->FreeCString(str);
            return context->ThrowRangeError("invalid PlainTime string");
        }
        context->FreeCString(str);
        if (r.second == 60) r.second = 59;
        if (!plainTimeIsValidTime(r.hour, r.minute, r.second, r.millisecond, r.microsecond, r.nanosecond))
            return context->ThrowRangeError("invalid PlainTime");
        if (argumentCount >= 2) {
            if (JS_IsNull(argumentValues[1]))
                return context->ThrowTypeError("options must be an object");
            if (!JS_IsUndefined(argumentValues[1])) {
                if (!JS_IsObject(argumentValues[1]))
                    return context->ThrowTypeError("options must be an object");
                {
                    int oc = 1;
                    if (tiGetOverflowOption(context, argumentValues[1], &oc) < 0)
                        return JS_EXCEPTION;
                }
            }
        }
        t.hour = r.hour;
        t.minute = r.minute;
        t.second = r.second;
        t.millisecond = r.millisecond;
        t.microsecond = r.microsecond;
        t.nanosecond = r.nanosecond;
        return jsCreatePlaintime(context, &t);
    }
    return context->ThrowTypeError("unsupported argument type for Temporal.PlainTime.from");
}

/* Temporal.PlainTime.prototype.with */
static JSValue jsPlaintimeWith(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    JSPlainTimeData *s;
    JSPlainTimeData t;
    TIPreparedFields fields;
    int overflowReject = 0;
    s = (JSPlainTimeData*)context->GetOpaque2(thisValue, jsPlaintimeClassId);
    if (!s)
        return JS_EXCEPTION;
    t = *s;
    if (tiIsPartialTemporalObject(context, argumentValues[0]) < 0)
        return JS_EXCEPTION;
    if (tiPrepareCalendarFields(context, argumentValues[0],
                                    TI_FIELD_HOUR | TI_FIELD_MINUTE | TI_FIELD_SECOND |
                                    TI_FIELD_MILLISECOND | TI_FIELD_MICROSECOND | TI_FIELD_NANOSECOND,
                                    0, 1, &fields, CAL_ISO8601) < 0)
        return JS_EXCEPTION;
    /* Merge fields */
    if (fields.presentMask & TI_FIELD_HOUR) t.hour = fields.hour;
    if (fields.presentMask & TI_FIELD_MINUTE) t.minute = fields.minute;
    if (fields.presentMask & TI_FIELD_SECOND) t.second = fields.second;
    if (fields.presentMask & TI_FIELD_MILLISECOND) t.millisecond = fields.millisecond;
    if (fields.presentMask & TI_FIELD_MICROSECOND) t.microsecond = fields.microsecond;
    if (fields.presentMask & TI_FIELD_NANOSECOND) t.nanosecond = fields.nanosecond;
    /* Read and validate overflow option */
    if (argumentCount >= 2 && !JS_IsUndefined(argumentValues[1])) {
        if (!JS_IsObject(argumentValues[1]))
            return context->ThrowTypeError("options must be an object");
        {
            int oc = 1;
            if (tiGetOverflowOption(context, argumentValues[1], &oc) < 0)
                return JS_EXCEPTION;
            if (!oc)
                overflowReject = 1;
        }
    }
    /* Handle leap second */
    if (t.second == 60) {
        if (overflowReject)
            return context->ThrowRangeError("invalid PlainTime");
        t.second = 59;
    }
    if (overflowReject) {
        if (!plainTimeIsValidTime(t.hour, t.minute, t.second, t.millisecond, t.microsecond, t.nanosecond))
            return context->ThrowRangeError("invalid PlainTime");
    } else {
        /* constrain */
        if (t.hour < 0) t.hour = 0;
        if (t.hour > 23) t.hour = 23;
        if (t.minute < 0) t.minute = 0;
        if (t.minute > 59) t.minute = 59;
        if (t.second < 0) t.second = 0;
        if (t.second > 59) t.second = 59;
        if (t.millisecond < 0) t.millisecond = 0;
        if (t.millisecond > 999) t.millisecond = 999;
        if (t.microsecond < 0) t.microsecond = 0;
        if (t.microsecond > 999) t.microsecond = 999;
        if (t.nanosecond < 0) t.nanosecond = 0;
        if (t.nanosecond > 999) t.nanosecond = 999;
    }
    return jsCreatePlaintime(context, &t);
}

static const JSCFunctionListEntry jsPlaintimePrototypeFunctions[] = {
    JS_CGETSET_MAGIC_DEF("hour", jsPlaintimeGetField, NULL, PLAINTIME_HOUR),
    JS_CGETSET_MAGIC_DEF("minute", jsPlaintimeGetField, NULL, PLAINTIME_MINUTE),
    JS_CGETSET_MAGIC_DEF("second", jsPlaintimeGetField, NULL, PLAINTIME_SECOND),
    JS_CGETSET_MAGIC_DEF("millisecond", jsPlaintimeGetField, NULL, PLAINTIME_MILLISECOND),
    JS_CGETSET_MAGIC_DEF("microsecond", jsPlaintimeGetField, NULL, PLAINTIME_MICROSECOND),
    JS_CGETSET_MAGIC_DEF("nanosecond", jsPlaintimeGetField, NULL, PLAINTIME_NANOSECOND),
    JS_CFUNC_DEF("equals", 1, jsPlaintimeEquals),
    JS_CFUNC_DEF("toString", 0, js_plaintime_toString),
    JS_CFUNC_DEF("toJSON", 0, js_plaintime_toJSON),
    JS_CFUNC_DEF("toLocaleString", 0, js_plaintime_toLocaleString),
    JS_CFUNC_DEF("with", 1, jsPlaintimeWith),
    JS_CFUNC_MAGIC_DEF("add", 1, jsPlaintimeAddSubtract, 1),
    JS_CFUNC_MAGIC_DEF("subtract", 1, jsPlaintimeAddSubtract, 0),
    JS_CFUNC_DEF("round", 1, jsPlaintimeRound),
    JS_CFUNC_MAGIC_DEF("until", 1, jsPlaintimeDifference, 0),
    JS_CFUNC_MAGIC_DEF("since", 1, jsPlaintimeDifference, 1),
    JS_CFUNC_DEF("valueOf", 0, js_plaintime_valueOf),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Temporal.PlainTime", JS_PROP_CONFIGURABLE),
};

static const JSCFunctionListEntry jsPlaintimeStaticFunctions[] = {
    JS_CFUNC_DEF("from", 1, jsPlaintimeFrom),
    JS_CFUNC_DEF("compare", 2, jsPlaintimeCompare),
};

int jsAddPlaintime(JSContext *context, JSValue temporalObject)
{
    JSValue constructor;
    
    JS_NewClassID(&jsPlaintimeClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsPlaintimeClassId, &jsPlaintimeClass);
    
    constructor = context->NewCConstructor((int)jsPlaintimeClassId, CSTR("PlainTime"),
                               (JSCFunction *)jsPlaintimeConstructor, 0,
                               JS_CFUNC_constructor, 0,
                               JS_UNDEFINED,
                               jsPlaintimeStaticFunctions, countof(jsPlaintimeStaticFunctions),
                               jsPlaintimePrototypeFunctions, countof(jsPlaintimePrototypeFunctions),
                               JS_NEW_CTOR_NO_GLOBAL);
    if (JS_IsException(constructor))
        return -1;
    if (context->DefinePropertyValueStr(temporalObject, CSTR("PlainTime"), constructor,
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
        return -1;
    return 0;
}
