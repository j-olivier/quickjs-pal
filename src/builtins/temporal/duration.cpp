/*
 * QuickJS Temporal.Duration implementation (minimal)
 */

#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <math.h>
#include "util/jsassert.h"

#include "internal.h"
#include "util/cutils.h"
#include "temporal_private.h"

static JSClassID jsDurationClassId;

static void jsDurationFinalizer(JSRuntime *runtime, JSValue value)
{
    JSDurationData *s = (JSDurationData*)JS_GetOpaque(value, jsDurationClassId);
    if (s) {
        runtime->Free(s);
    }
}

static const JSClassDef jsDurationClass = {
    "Temporal.Duration",
    .finalizer = jsDurationFinalizer,
};

static void durationRoundFieldsToFloat64(JSDurationData *d)
{
    d->milliseconds = (int64_t)(double)d->milliseconds;
    d->microseconds.int128Value = (jsInt128T)(double)d->microseconds.int128Value;
    d->nanoseconds.int128Value = (jsInt128T)(double)d->nanoseconds.int128Value;
}

static TIUnit durationGetLargestUnit(const JSDurationData *d)
{
    if (d->years != 0) return TI_UNIT_YEAR;
    if (d->months != 0) return TI_UNIT_MONTH;
    if (d->weeks != 0) return TI_UNIT_WEEK;
    if (d->days != 0) return TI_UNIT_DAY;
    if (d->hours != 0) return TI_UNIT_HOUR;
    if (d->minutes != 0) return TI_UNIT_MINUTE;
    if (d->seconds != 0) return TI_UNIT_SECOND;
    if (d->milliseconds != 0) return TI_UNIT_MILLISECOND;
    if (d->microseconds.int128Value != 0) return TI_UNIT_MICROSECOND;
    if (d->nanoseconds.int128Value != 0) return TI_UNIT_NANOSECOND;
    return TI_UNIT_NANOSECOND;
}

static TIUnit tiLargerOfTwoUnits(TIUnit a, TIUnit b)
{
    return a < b ? a : b;
}

static JSValue jsCreateDuration2(JSContext *context, JSValueConst new_target, const JSDurationData *d)
{
    JSDurationData *s;
    JSValue object;
    s = (JSDurationData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;
    *s = *d;
    /* Round fields to float64-representable integers to match spec behavior */
    durationRoundFieldsToFloat64(s);
    object = context->CreateFromConstructor(new_target, jsDurationClassId);
    if (JS_IsException(object)) {
        jsFree(context, s);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(object, s);
    return object;
}

JSValue jsCreateDuration(JSContext *context, const JSDurationData *d)
{
    return jsCreateDuration2(context, JS_UNDEFINED, d);
}

static int toIntegerIfIntegral(JSContext *context, JSValueConst value, int64_t *pres)
{
    double d;
    if (JS_IsUndefined(value)) {
        *pres = 0;
        return 0;
    }
    if (context->ToFloat64(&d, value))
        return -1;
    if (!isfinite(d) || floor(d) != d) {
        context->ThrowRangeError("value must be an integer");
        return -1;
    }
    if (d >= 0x1p63 || d < -0x1p63) {
        context->ThrowRangeError("value out of range");
        return -1;
    }
    *pres = (int64_t)d;
    return 0;
}

static int toIntegerIfIntegral128(JSContext *context, JSValueConst value, jsInt128T *pres)
{
    double d;
    if (JS_IsUndefined(value)) {
        *pres = 0;
        return 0;
    }
    if (context->ToFloat64(&d, value))
        return -1;
    if (!isfinite(d) || floor(d) != d) {
        context->ThrowRangeError("value must be an integer");
        return -1;
    }
    if (d >= 0x1p127 || d < -0x1p127) {
        context->ThrowRangeError("value out of range");
        return -1;
    }
    *pres = (jsInt128T)d;
    return 0;
}

#define DURATION_MAX_SECONDS 9007199254740991LL

int durationHasMixedSigns(const JSDurationData *d)
{
    int sign = 0;
    int64_t vals[] = { d->years, d->months, d->weeks, d->days, d->hours,
                       d->minutes, d->seconds, d->milliseconds };
    int i;
    for (i = 0; i < 8; i++) {
        if (vals[i] != 0) {
            if (sign == 0)
                sign = vals[i] > 0 ? 1 : -1;
            else if ((vals[i] > 0 ? 1 : -1) != sign)
                return 1;
        }
    }
    if (d->microseconds.int128Value != 0) {
        if (sign == 0)
            sign = d->microseconds.int128Value > 0 ? 1 : -1;
        else if ((d->microseconds.int128Value > 0 ? 1 : -1) != sign)
            return 1;
    }
    if (d->nanoseconds.int128Value != 0) {
        if (sign == 0)
            sign = d->nanoseconds.int128Value > 0 ? 1 : -1;
        else if ((d->nanoseconds.int128Value > 0 ? 1 : -1) != sign)
            return 1;
    }
    return 0;
}

int durationIsOutOfRange(const JSDurationData *d)
{
    const int64_t MAX_YEARS = 4294967295LL;
    const int64_t MAX_MONTHS = 4294967295LL;
    const int64_t MAX_WEEKS = 4294967295LL;
    /* These limits prevent overflow in multiplication and are derived from
       the total nanoseconds limit 10^9 * 2^53. */
    const int64_t MAX_DAYS_ALONE = 104249991374LL;
    const int64_t MAX_HOURS_ALONE = 2501999792983LL;
    const int64_t MAX_MINUTES_ALONE = 150119987579016LL;
    const int64_t MAX_SECONDS_ALONE = 9007199254740991LL;
    int64_t absDays, absHours, absMinutes, absSeconds;
    int64_t absMilliseconds;
    jsInt128T absMicroseconds, absNanoseconds;
    JSTimeSpec total = {0, 0};
    JSTimeSpec ts;

    if (d->years < -MAX_YEARS || d->years > MAX_YEARS)
        return 1;
    if (d->months < -MAX_MONTHS || d->months > MAX_MONTHS)
        return 1;
    if (d->weeks < -MAX_WEEKS || d->weeks > MAX_WEEKS)
        return 1;

    /* Quick reject for individual fields that are too large, preventing
       overflow in the subsequent total computation. */
    if (d->days < -MAX_DAYS_ALONE || d->days > MAX_DAYS_ALONE)
        return 1;
    if (d->hours < -MAX_HOURS_ALONE || d->hours > MAX_HOURS_ALONE)
        return 1;
    if (d->minutes < -MAX_MINUTES_ALONE || d->minutes > MAX_MINUTES_ALONE)
        return 1;
    if (d->seconds < -MAX_SECONDS_ALONE || d->seconds > MAX_SECONDS_ALONE)
        return 1;

    /* Since duration_has_mixed_signs() is already checked, all non-zero
       fields have the same sign. Use absolute values for safe addition. */
    absDays = d->days < 0 ? -d->days : d->days;
    absHours = d->hours < 0 ? -d->hours : d->hours;
    absMinutes = d->minutes < 0 ? -d->minutes : d->minutes;
    absSeconds = d->seconds < 0 ? -d->seconds : d->seconds;
    absMilliseconds = d->milliseconds < 0 ? -d->milliseconds : d->milliseconds;
    absMicroseconds = d->microseconds.int128Value < 0 ? -d->microseconds.int128Value : d->microseconds.int128Value;
    absNanoseconds = d->nanoseconds.int128Value < 0 ? -d->nanoseconds.int128Value : d->nanoseconds.int128Value;

    /* Accumulate total nanoseconds as (seconds, nanoseconds) using
       non-negative arithmetic to avoid signed overflow. */
    ts.secs = absDays * 86400LL;
    ts.nsecs = 0;
    total.secs += ts.secs;

    ts.secs = absHours * 3600LL;
    ts.nsecs = 0;
    total.secs += ts.secs;

    ts.secs = absMinutes * 60LL;
    ts.nsecs = 0;
    total.secs += ts.secs;

    ts.secs = absSeconds;
    ts.nsecs = 0;
    total.secs += ts.secs;

    {
        uint64_t n = (uint64_t)total.nsecs + (uint64_t)(absMilliseconds % 1000) * 1000000;
        total.secs += absMilliseconds / 1000 + (int64_t)(n / 1000000000);
        total.nsecs = (uint32_t)(n % 1000000000);
    }

    {
        uint64_t n = (uint64_t)total.nsecs + (uint64_t)(absMicroseconds % 1000000) * 1000;
        total.secs += (int64_t)(absMicroseconds / 1000000) + (int64_t)(n / 1000000000);
        total.nsecs = (uint32_t)(n % 1000000000);
    }

    {
        uint64_t n = (uint64_t)total.nsecs + (uint64_t)(absNanoseconds % 1000000000);
        total.secs += (int64_t)(absNanoseconds / 1000000000) + (int64_t)(n / 1000000000);
        total.nsecs = (uint32_t)(n % 1000000000);
    }

    if (total.secs >= 9007199254740992LL)
        return 1;
    return 0;
}

static int64_t roundHalfAwayFromZero(double x)
{
    if (x >= 0)
        return (int64_t)floor(x + 0.5);
    else
        return (int64_t)ceil(x - 0.5);
}

static void distributeFractionalTime(double hours, double minutes, double seconds,
                                        double milliseconds, double microseconds, double nanoseconds,
                                        JSDurationData *out)
{
    /* Distribute fractional parts downward only. Integer components in each
       unit are preserved as-is per ParseTemporalDurationString. */
    double frac;
    out->hours = (int64_t)floor(hours);
    frac = (hours - (double)out->hours) * 60;
    minutes += frac;
    
    out->minutes = (int64_t)floor(minutes);
    frac = (minutes - (double)out->minutes) * 60;
    seconds += frac;
    
    out->seconds = (int64_t)floor(seconds);
    frac = (seconds - (double)out->seconds) * 1000;
    milliseconds += frac;
    
    out->milliseconds = (int64_t)floor(milliseconds);
    frac = (milliseconds - (double)out->milliseconds) * 1000;
    microseconds += frac;
    
    out->microseconds.int128Value = (int64_t)floor(microseconds);
    frac = (microseconds - (double)out->microseconds.int128Value) * 1000;
    nanoseconds += frac;
    
    /* Final nanoseconds rounded with halfExpand */
    out->nanoseconds.int128Value = roundHalfAwayFromZero(nanoseconds);
    /* Normalize subseconds only (they all came from fractional seconds) */
    if (out->nanoseconds.int128Value >= 1000) {
        out->microseconds.int128Value += out->nanoseconds.int128Value / 1000;
        out->nanoseconds.int128Value %= 1000;
    } else if (out->nanoseconds.int128Value < 0) {
        out->microseconds.int128Value += (out->nanoseconds.int128Value - 999) / 1000;
        out->nanoseconds.int128Value = 1000 + (out->nanoseconds.int128Value % 1000);
        if (out->nanoseconds.int128Value == 1000) {
            out->nanoseconds.int128Value = 0;
            out->microseconds.int128Value += 1;
        }
    }
    if (out->microseconds.int128Value >= 1000) {
        out->milliseconds += (int64_t)(out->microseconds.int128Value / 1000);
        out->microseconds.int128Value %= 1000;
    } else if (out->microseconds.int128Value < 0) {
        out->milliseconds += (int64_t)((out->microseconds.int128Value - 999) / 1000);
        out->microseconds.int128Value = 1000 + (out->microseconds.int128Value % 1000);
        if (out->microseconds.int128Value == 1000) {
            out->microseconds.int128Value = 0;
            out->milliseconds += 1;
        }
    }
    if (out->milliseconds >= 1000) {
        out->seconds += out->milliseconds / 1000;
        out->milliseconds %= 1000;
    } else if (out->milliseconds < 0) {
        out->seconds += (out->milliseconds - 999) / 1000;
        out->milliseconds = 1000 + (out->milliseconds % 1000);
        if (out->milliseconds == 1000) {
            out->milliseconds = 0;
            out->seconds += 1;
        }
    }
}

int jsParseDurationString(JSContext *context, const char *str, JSDurationData *out)
{
    const char *p;
    int negative = 0;
    int hasT = 0;
    double number = 0;
    int inTime = 0;
    int has_value = 0;
    double hours = 0, minutes = 0, seconds = 0;
    double milliseconds = 0, microseconds = 0, nanoseconds = 0;
    int hasMinutes = 0, hasSeconds = 0;
    int fracHours = 0, fracMinutes = 0;
    memset(out, 0, sizeof(*out));
    p = str;
    if (*p == '-') {
        negative = 1;
        p++;
    } else if (*p == '+') {
        p++;
    }
    if (*p != 'P' && *p != 'p') {
        context->ThrowRangeError("invalid duration string");
        return -1;
    }
    p++;
    while (*p) {
        char c;
        char *end;
        char numberBuffer[64];
        int numberLength;
        if (*p == 'T' || *p == 't') {
            if (hasT) {
                context->ThrowRangeError("invalid duration string");
                return -1;
            }
            hasT = 1;
            inTime = 1;
            p++;
            continue;
        }
        if (*p < '0' || *p > '9') {
            context->ThrowRangeError("invalid duration string");
            return -1;
        }
        /* Copy number to buffer, replacing comma with dot for strtod */
        numberLength = 0;
        while ((*p >= '0' && *p <= '9') || *p == '.' || *p == ',') {
            if (numberLength < (int)(sizeof(numberBuffer) - 1)) {
                numberBuffer[numberLength] = (*p == ',') ? '.' : *p;
                numberLength++;
            }
            p++;
        }
        if (numberLength >= (int)(sizeof(numberBuffer) - 1)) {
            context->ThrowRangeError("invalid duration string");
            return -1;
        }
        /* Reject trailing decimal point (e.g. "2.") or leading decimal (".1") */
        if (numberBuffer[0] == '.' || (numberLength > 0 && numberBuffer[numberLength - 1] == '.')) {
            context->ThrowRangeError("invalid duration string");
            return -1;
        }
        /* Reject multiple decimal points */
        {
            int dotCount = 0, i;
            for (i = 0; i < numberLength; i++)
                if (numberBuffer[i] == '.')
                    dotCount++;
            if (dotCount > 1) {
                context->ThrowRangeError("invalid duration string");
                return -1;
            }
        }
        numberBuffer[numberLength] = '\0';
        number = strtod(numberBuffer, &end);
        if (end == numberBuffer || !isfinite(number)) {
            context->ThrowRangeError("invalid duration string");
            return -1;
        }
        c = *p;
        if (!c) {
            context->ThrowRangeError("invalid duration string");
            return -1;
        }
        has_value = 1;
        if (inTime) {
            switch (c) {
            case 'H': case 'h':
                if (floor(number) != number) fracHours = 1;
                hours += number;
                break;
            case 'M': case 'm':
                hasMinutes = 1;
                if (floor(number) != number) fracMinutes = 1;
                minutes += number;
                break;
            case 'S': case 's':
                hasSeconds = 1;
                {
                    int dotPosition = -1, i;
                    for (i = 0; i < numberLength; i++) {
                        if (numberBuffer[i] == '.') {
                            dotPosition = i;
                            break;
                        }
                    }
                    if (dotPosition >= 0) {
                        int frac_digits = numberLength - dotPosition - 1;
                        char intBuffer[32];
                        int64_t intSecond;
                        if (frac_digits > 9) {
                            context->ThrowRangeError("invalid duration string");
                            return -1;
                        }
                        /* Parse integer part separately to avoid double rounding */
                        if (dotPosition >= (int)sizeof(intBuffer))
                            dotPosition = sizeof(intBuffer) - 1;
                        memcpy(intBuffer, numberBuffer, (size_t)dotPosition);
                        intBuffer[dotPosition] = '\0';
                        intSecond = strtoll(intBuffer, NULL, 10);
                        if (intSecond > DURATION_MAX_SECONDS || intSecond < -DURATION_MAX_SECONDS) {
                            context->ThrowRangeError("duration out of range");
                            return -1;
                        }
                        seconds += (double)intSecond;
                        /* Distribute fractional part to ms/us/ns */
                        {
                            char fracBuffer[16];
                            int64_t fracValue;
                            int j;
                            for (j = 0; j < frac_digits && j < 9; j++)
                                fracBuffer[j] = numberBuffer[dotPosition + 1 + j];
                            for (; j < 9; j++)
                                fracBuffer[j] = '0';
                            fracBuffer[9] = '\0';
                            fracValue = strtoll(fracBuffer, NULL, 10);
                            milliseconds += (double)(fracValue / 1000000);
                            microseconds += (double)((fracValue / 1000) % 1000);
                            nanoseconds += (double)(fracValue % 1000);
                        }
                    } else {
                        int64_t intSecond = strtoll(numberBuffer, NULL, 10);
                        if (intSecond > DURATION_MAX_SECONDS || intSecond < -DURATION_MAX_SECONDS) {
                            context->ThrowRangeError("duration out of range");
                            return -1;
                        }
                        seconds += (double)intSecond;
                    }
                }
                break;
            default:
                context->ThrowRangeError("invalid duration string");
                return -1;
            }
        } else {
            switch (c) {
            case 'Y': case 'y':
                if (floor(number) != number) {
                    context->ThrowRangeError("invalid duration string");
                    return -1;
                }
                out->years = (int64_t)number;
                break;
            case 'M': case 'm':
                if (floor(number) != number) {
                    context->ThrowRangeError("invalid duration string");
                    return -1;
                }
                out->months = (int64_t)number;
                break;
            case 'W': case 'w':
                if (floor(number) != number) {
                    context->ThrowRangeError("invalid duration string");
                    return -1;
                }
                out->weeks = (int64_t)number;
                break;
            case 'D': case 'd':
                if (floor(number) != number) {
                    context->ThrowRangeError("invalid duration string");
                    return -1;
                }
                out->days = (int64_t)number;
                break;
            default:
                context->ThrowRangeError("invalid duration string");
                return -1;
            }
        }
        p++;
    }
    if (!has_value) {
        context->ThrowRangeError("invalid duration string");
        return -1;
    }
    if (*p) {
        context->ThrowRangeError("invalid duration string");
        return -1;
    }
    /* If a unit is fractional, no lower time unit may be present */
    if ((fracHours && (hasMinutes || hasSeconds)) ||
        (fracMinutes && hasSeconds)) {
        context->ThrowRangeError("invalid duration string");
        return -1;
    }
    /* Distribute fractional time units */
    distributeFractionalTime(hours, minutes, seconds, milliseconds, microseconds, nanoseconds, out);
    if (negative) {
        out->years = -out->years;
        out->months = -out->months;
        out->weeks = -out->weeks;
        out->days = -out->days;
        out->hours = -out->hours;
        out->minutes = -out->minutes;
        out->seconds = -out->seconds;
        out->milliseconds = -out->milliseconds;
        out->microseconds.int128Value = -out->microseconds.int128Value;
        out->nanoseconds.int128Value = -out->nanoseconds.int128Value;
    }
    return 0;
}

/* Convert an arbitrary value to a JSDurationData */
/* Read a single duration property. Returns 1 if found, 0 if undefined, -1 on error. */
static int readDurationProperty(JSContext *context, JSValueConst object, CString name,
                                   int use128, int64_t *outI64, jsInt128T *outI128)
{
    JSValue v = context->GetPropertyStr(object, name);
    if (JS_IsUndefined(v))
        return 0;
    if (use128) {
        if (toIntegerIfIntegral128(context, v, outI128) < 0) {
            context->FreeValue(v);
            return -1;
        }
    } else {
        if (toIntegerIfIntegral(context, v, outI64) < 0) {
            context->FreeValue(v);
            return -1;
        }
    }
    context->FreeValue(v);
    return 1;
}

int jsToTemporalDuration(JSContext *context, JSValueConst item, JSDurationData *out)
{
    JSDurationData *s;
    int hasAny = 0;
    jsInt128T temporaryMicroseconds = 0, temporaryNanoseconds = 0;
    int returnValue;
    memset(out, 0, sizeof(*out));
    if (JS_IsObject(item)) {
        /* If it's already a Duration, extract its data */
        s = (JSDurationData*)JS_GetOpaque(item, jsDurationClassId);
        if (s) {
            *out = *s;
            return 0;
        }
        /* Read duration-like properties in alphabetical order per spec */
        returnValue = readDurationProperty(context, item, CSTR("days"), 0, &out->days, NULL);
        if (returnValue < 0) return -1;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, item, CSTR("hours"), 0, &out->hours, NULL);
        if (returnValue < 0) return -1;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, item, CSTR("microseconds"), 1, NULL, &temporaryMicroseconds);
        if (returnValue < 0) return -1;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, item, CSTR("milliseconds"), 0, &out->milliseconds, NULL);
        if (returnValue < 0) return -1;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, item, CSTR("minutes"), 0, &out->minutes, NULL);
        if (returnValue < 0) return -1;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, item, CSTR("months"), 0, &out->months, NULL);
        if (returnValue < 0) return -1;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, item, CSTR("nanoseconds"), 1, NULL, &temporaryNanoseconds);
        if (returnValue < 0) return -1;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, item, CSTR("seconds"), 0, &out->seconds, NULL);
        if (returnValue < 0) return -1;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, item, CSTR("weeks"), 0, &out->weeks, NULL);
        if (returnValue < 0) return -1;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, item, CSTR("years"), 0, &out->years, NULL);
        if (returnValue < 0) return -1;
        hasAny |= returnValue;
        out->microseconds.int128Value = temporaryMicroseconds;
        out->nanoseconds.int128Value = temporaryNanoseconds;
        if (!hasAny) {
            context->ThrowTypeError("no duration properties found");
            return -1;
        }
        if (durationHasMixedSigns(out)) {
            context->ThrowRangeError("mixed-sign duration not allowed");
            return -1;
        }
        return 0;
    }
    if (JS_IsString(item)) {
        const char *str = context->ToCString(item);
        if (!str)
            return -1;
        returnValue = jsParseDurationString(context, str, out);
        context->FreeCString(str);
        return returnValue;
    }
    context->ThrowTypeError("cannot convert argument to Temporal.Duration");
    return -1;
}

/* Temporal.Duration constructor */
static JSValue jsDurationConstructor(JSContext *context, JSValueConst new_target,
                                        int argumentCount, JSValueConst *argumentValues)
{
    JSDurationData d = {0};
    jsInt128T temporaryMicroseconds = 0, temporaryNanoseconds = 0;
    if (argumentCount > 0 && toIntegerIfIntegral(context, argumentValues[0], &d.years) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 1 && toIntegerIfIntegral(context, argumentValues[1], &d.months) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 2 && toIntegerIfIntegral(context, argumentValues[2], &d.weeks) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 3 && toIntegerIfIntegral(context, argumentValues[3], &d.days) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 4 && toIntegerIfIntegral(context, argumentValues[4], &d.hours) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 5 && toIntegerIfIntegral(context, argumentValues[5], &d.minutes) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 6 && toIntegerIfIntegral(context, argumentValues[6], &d.seconds) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 7 && toIntegerIfIntegral(context, argumentValues[7], &d.milliseconds) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 8 && toIntegerIfIntegral128(context, argumentValues[8], &temporaryMicroseconds) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 9 && toIntegerIfIntegral128(context, argumentValues[9], &temporaryNanoseconds) < 0)
        return JS_EXCEPTION;
    d.microseconds.int128Value = temporaryMicroseconds;
    d.nanoseconds.int128Value = temporaryNanoseconds;
    if (durationHasMixedSigns(&d))
        return context->ThrowRangeError("duration out of range");
    if (durationIsOutOfRange(&d))
        return context->ThrowRangeError("duration out of range");
    return jsCreateDuration2(context, new_target, &d);
}

/* Temporal.Duration.from */
static JSValue jsDurationFrom(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSDurationData d = {0};
    JSValue value;
    (void)thisValue;
    if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
        return JS_EXCEPTION;
    value = argumentValues[0];
    if (JS_IsObject(value)) {
        if (jsToTemporalDuration(context, value, &d) < 0)
            return JS_EXCEPTION;
        if (durationHasMixedSigns(&d))
            return context->ThrowRangeError("duration out of range");
        if (durationIsOutOfRange(&d))
            return context->ThrowRangeError("duration out of range");
        return jsCreateDuration(context, &d);
    }
    if (JS_IsString(value)) {
        const char *str = context->ToCString(value);
        int returnValue;
        if (!str)
            return JS_EXCEPTION;
        returnValue = jsParseDurationString(context, str, &d);
        context->FreeCString(str);
        if (returnValue < 0)
            return JS_EXCEPTION;
        if (durationHasMixedSigns(&d))
            return context->ThrowRangeError("duration out of range");
        if (durationIsOutOfRange(&d))
            return context->ThrowRangeError("duration out of range");
        return jsCreateDuration(context, &d);
    }
    return context->ThrowTypeError("unsupported argument type for Temporal.Duration.from");
}

#define DURATION_GETTER(name) \
static JSValue js_duration_get_##name(JSContext *context, JSValueConst thisValue) \
{ \
    JSDurationData *s = (JSDurationData*)context->GetOpaque2(thisValue, jsDurationClassId); \
    if (!s) \
        return JS_EXCEPTION; \
    return context->NewFloat64((double)s->name); \
}

DURATION_GETTER(years)
DURATION_GETTER(months)
DURATION_GETTER(weeks)
DURATION_GETTER(days)
DURATION_GETTER(hours)
DURATION_GETTER(minutes)
DURATION_GETTER(seconds)
DURATION_GETTER(milliseconds)

static JSValue js_duration_get_microseconds(JSContext *context, JSValueConst thisValue)
{
    JSDurationData *s = (JSDurationData*)context->GetOpaque2(thisValue, jsDurationClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewFloat64((double)s->microseconds.int128Value);
}

static JSValue js_duration_get_nanoseconds(JSContext *context, JSValueConst thisValue)
{
    JSDurationData *s = (JSDurationData*)context->GetOpaque2(thisValue, jsDurationClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewFloat64((double)s->nanoseconds.int128Value);
}

static JSValue js_duration_get_blank(JSContext *context, JSValueConst thisValue)
{
    JSDurationData *s = (JSDurationData*)context->GetOpaque2(thisValue, jsDurationClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewBool(s->years == 0 && s->months == 0 && s->weeks == 0 &&
                           s->days == 0 && s->hours == 0 && s->minutes == 0 &&
                           s->seconds == 0 && s->milliseconds == 0 &&
                           s->microseconds.int128Value == 0 && s->nanoseconds.int128Value == 0);
}

static JSValue jsDurationNegated(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSDurationData *s = (JSDurationData*)context->GetOpaque2(thisValue, jsDurationClassId);
    (void)argumentCount;
    (void)argumentValues;
    JSDurationData d;
    if (!s)
        return JS_EXCEPTION;
    d.years = -s->years;
    d.months = -s->months;
    d.weeks = -s->weeks;
    d.days = -s->days;
    d.hours = -s->hours;
    d.minutes = -s->minutes;
    d.seconds = -s->seconds;
    d.milliseconds = -s->milliseconds;
    d.microseconds.int128Value = -s->microseconds.int128Value;
    d.nanoseconds.int128Value = -s->nanoseconds.int128Value;
    return jsCreateDuration(context, &d);
}

static JSValue jsDurationAbs(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSDurationData *s = (JSDurationData*)context->GetOpaque2(thisValue, jsDurationClassId);
    (void)argumentCount;
    (void)argumentValues;
    JSDurationData d;
    if (!s)
        return JS_EXCEPTION;
    d.years = s->years < 0 ? -s->years : s->years;
    d.months = s->months < 0 ? -s->months : s->months;
    d.weeks = s->weeks < 0 ? -s->weeks : s->weeks;
    d.days = s->days < 0 ? -s->days : s->days;
    d.hours = s->hours < 0 ? -s->hours : s->hours;
    d.minutes = s->minutes < 0 ? -s->minutes : s->minutes;
    d.seconds = s->seconds < 0 ? -s->seconds : s->seconds;
    d.milliseconds = s->milliseconds < 0 ? -s->milliseconds : s->milliseconds;
    d.microseconds.int128Value = s->microseconds.int128Value < 0 ? -s->microseconds.int128Value : s->microseconds.int128Value;
    d.nanoseconds.int128Value = s->nanoseconds.int128Value < 0 ? -s->nanoseconds.int128Value : s->nanoseconds.int128Value;
    return jsCreateDuration(context, &d);
}

static JSValue js_duration_get_sign(JSContext *context, JSValueConst thisValue)
{
    JSDurationData *s = (JSDurationData*)context->GetOpaque2(thisValue, jsDurationClassId);
    int sign = 0;
    if (!s)
        return JS_EXCEPTION;
    if (s->years > 0 || s->months > 0 || s->weeks > 0 || s->days > 0 || s->hours > 0 ||
        s->minutes > 0 || s->seconds > 0 || s->milliseconds > 0 || s->microseconds.int128Value > 0 ||
        s->nanoseconds.int128Value > 0)
        sign = 1;
    else if (s->years < 0 || s->months < 0 || s->weeks < 0 || s->days < 0 || s->hours < 0 ||
             s->minutes < 0 || s->seconds < 0 || s->milliseconds < 0 || s->microseconds.int128Value < 0 ||
             s->nanoseconds.int128Value < 0)
        sign = -1;
    return context->NewInt32(sign);
}

static JSValue jsDurationWith(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSDurationData *s;
    JSDurationData d;
    JSValue value;
    int hasAny = 0;
    jsInt128T temporaryMicroseconds, temporaryNanoseconds;
    s = (JSDurationData*)context->GetOpaque2(thisValue, jsDurationClassId);
    if (!s)
        return JS_EXCEPTION;
    d = *s;
    temporaryMicroseconds = d.microseconds.int128Value;
    temporaryNanoseconds = d.nanoseconds.int128Value;
    value = argumentValues[0];
    if (!JS_IsObject(value))
        return context->ThrowTypeError("with argument must be an object");
    {
        int returnValue;
        /* Read in alphabetical order per spec */
        returnValue = readDurationProperty(context, value, CSTR("days"), 0, &d.days, NULL);
        if (returnValue < 0) return JS_EXCEPTION;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, value, CSTR("hours"), 0, &d.hours, NULL);
        if (returnValue < 0) return JS_EXCEPTION;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, value, CSTR("microseconds"), 1, NULL, &temporaryMicroseconds);
        if (returnValue < 0) return JS_EXCEPTION;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, value, CSTR("milliseconds"), 0, &d.milliseconds, NULL);
        if (returnValue < 0) return JS_EXCEPTION;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, value, CSTR("minutes"), 0, &d.minutes, NULL);
        if (returnValue < 0) return JS_EXCEPTION;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, value, CSTR("months"), 0, &d.months, NULL);
        if (returnValue < 0) return JS_EXCEPTION;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, value, CSTR("nanoseconds"), 1, NULL, &temporaryNanoseconds);
        if (returnValue < 0) return JS_EXCEPTION;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, value, CSTR("seconds"), 0, &d.seconds, NULL);
        if (returnValue < 0) return JS_EXCEPTION;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, value, CSTR("weeks"), 0, &d.weeks, NULL);
        if (returnValue < 0) return JS_EXCEPTION;
        hasAny |= returnValue;
        returnValue = readDurationProperty(context, value, CSTR("years"), 0, &d.years, NULL);
        if (returnValue < 0) return JS_EXCEPTION;
        hasAny |= returnValue;
    }
    d.microseconds.int128Value = temporaryMicroseconds;
    d.nanoseconds.int128Value = temporaryNanoseconds;
    if (!hasAny)
        return context->ThrowTypeError("no duration properties found");
    if (durationHasMixedSigns(&d))
        return context->ThrowRangeError("duration out of range");
    if (durationIsOutOfRange(&d))
        return context->ThrowRangeError("duration out of range");
    return jsCreateDuration(context, &d);
}

static jsInt128T durationToTotalNanoseconds(const JSDurationData *d)
{
    int64_t totalSeconds = d->years * 31536000LL +
                            d->months * 2592000LL +
                            d->weeks * 604800LL +
                            d->days * 86400LL +
                            d->hours * 3600LL +
                            d->minutes * 60LL +
                            d->seconds;
    jsInt128T totalNanoseconds = (jsInt128T)totalSeconds * 1000000000LL;
    totalNanoseconds += (jsInt128T)d->milliseconds * 1000000LL;
    totalNanoseconds += d->microseconds.int128Value * 1000LL;
    totalNanoseconds += d->nanoseconds.int128Value;
    return totalNanoseconds;
}

static int int128FitsInInt64(jsInt128T v)
{
    return v >= INT64_MIN && v <= INT64_MAX;
}

static int durationFromTotalNanoseconds(jsInt128T totalNanoseconds, TIUnit largestUnit, JSDurationData *d)
{
    int negative = totalNanoseconds < 0;
    jsInt128T absNanoseconds = negative ? -totalNanoseconds : totalNanoseconds;

    memset(d, 0, sizeof(*d));

    if (largestUnit <= TI_UNIT_SECOND) {
        int64_t totalSeconds = (int64_t)(absNanoseconds / 1000000000LL);
        int32_t remainderNanoseconds = (int32_t)(absNanoseconds % 1000000000LL);

        if (largestUnit <= TI_UNIT_YEAR) {
            d->years = totalSeconds / 31536000;
            totalSeconds %= 31536000;
        }
        if (largestUnit <= TI_UNIT_MONTH) {
            d->months = totalSeconds / 2592000;
            totalSeconds %= 2592000;
        }
        if (largestUnit <= TI_UNIT_WEEK) {
            d->weeks = totalSeconds / 604800;
            totalSeconds %= 604800;
        }
        if (largestUnit <= TI_UNIT_DAY) {
            d->days = totalSeconds / 86400;
            totalSeconds %= 86400;
        }
        if (largestUnit <= TI_UNIT_HOUR) {
            d->hours = totalSeconds / 3600;
            totalSeconds %= 3600;
        }
        if (largestUnit <= TI_UNIT_MINUTE) {
            d->minutes = totalSeconds / 60;
            totalSeconds %= 60;
        }
        d->seconds = totalSeconds;

        if (largestUnit <= TI_UNIT_MILLISECOND) {
            d->milliseconds = remainderNanoseconds / 1000000;
            remainderNanoseconds %= 1000000;
        }
        if (largestUnit <= TI_UNIT_MICROSECOND) {
            d->microseconds.int128Value = remainderNanoseconds / 1000;
            remainderNanoseconds %= 1000;
        }
        d->nanoseconds.int128Value = remainderNanoseconds;
    } else {
        if (largestUnit <= TI_UNIT_MILLISECOND) {
            jsInt128T v = absNanoseconds / 1000000LL;
            if (!int128FitsInInt64(v)) return -1;
            d->milliseconds = (int64_t)v;
            absNanoseconds %= 1000000LL;
        }
        if (largestUnit <= TI_UNIT_MICROSECOND) {
            d->microseconds.int128Value = absNanoseconds / 1000LL;
            absNanoseconds %= 1000LL;
        }
        d->nanoseconds.int128Value = absNanoseconds;
    }

    if (negative) {
        d->years = -d->years;
        d->months = -d->months;
        d->weeks = -d->weeks;
        d->days = -d->days;
        d->hours = -d->hours;
        d->minutes = -d->minutes;
        d->seconds = -d->seconds;
        d->milliseconds = -d->milliseconds;
        d->microseconds.int128Value = -d->microseconds.int128Value;
        d->nanoseconds.int128Value = -d->nanoseconds.int128Value;
    }
    return 0;
}

static JSValue jsDurationAddSubtract(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues, int sign)
{
    (void)argumentCount;
    JSDurationData *s;
    JSDurationData d;
    JSDurationData result;
    s = (JSDurationData*)context->GetOpaque2(thisValue, jsDurationClassId);
    if (!s)
        return JS_EXCEPTION;
    if (jsToTemporalDuration(context, argumentValues[0], &d) < 0)
        return JS_EXCEPTION;
    if (s->years != 0 || s->months != 0 || s->weeks != 0 || d.years != 0 || d.months != 0 || d.weeks != 0)
        return context->ThrowRangeError("duration contains calendar units");
    {
        TIUnit largestUnit = tiLargerOfTwoUnits(durationGetLargestUnit(s), durationGetLargestUnit(&d));
        jsInt128T total1 = durationToTotalNanoseconds(s);
        jsInt128T total2 = durationToTotalNanoseconds(&d);
        jsInt128T sum = total1 + sign * total2;
        if (durationFromTotalNanoseconds(sum, largestUnit, &result) < 0)
            return context->ThrowRangeError("duration out of range");
    }
    durationRoundFieldsToFloat64(&result);
    if (durationIsOutOfRange(&result))
        return context->ThrowRangeError("duration out of range");
    return jsCreateDuration(context, &result);
}

static JSValue jsDurationAdd(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    return jsDurationAddSubtract(context, thisValue, argumentCount, argumentValues, 1);
}

static JSValue jsDurationSubtract(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    return jsDurationAddSubtract(context, thisValue, argumentCount, argumentValues, -1);
}

static void durationRoundFieldsToFloat64(JSDurationData *d);
static JSValue tiToTemporalRelativeToString(JSContext *context, const char *str);
static JSValue tiConvertRelativeToPropertyBag(JSContext *context, JSValueConst object);
static double tiIsoTotalInUnit(int relativeYear, int relativeMonth, int relativeDay,
                             int targetYear, int targetMonth, int targetDay,
                             TIUnit unit, int64_t relativeTimeNanoseconds, int64_t targetTimeNanoseconds);

/* Temporal.Duration.compare */
static JSValue jsDurationCompare(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    JSDurationData d1, d2;
    JSValue relativeTo = JS_UNDEFINED;
    if (jsToTemporalDuration(context, argumentValues[0], &d1) < 0)
        return JS_EXCEPTION;
    if (jsToTemporalDuration(context, argumentValues[1], &d2) < 0)
        return JS_EXCEPTION;
    /* Round to float64 to match spec observable behavior */
    durationRoundFieldsToFloat64(&d1);
    durationRoundFieldsToFloat64(&d2);
    if (durationIsOutOfRange(&d1))
        return context->ThrowRangeError("duration out of range");
    if (durationIsOutOfRange(&d2))
        return context->ThrowRangeError("duration out of range");
    /* Validate options object (spec step 3: GetOptionsObject) */
    if (tiValidateOptionsObject(context, argumentCount >= 3 ? argumentValues[2] : JS_UNDEFINED) < 0)
        return JS_EXCEPTION;
    /* Read relativeTo from options (spec step 4: GetTemporalRelativeToOption) */
    if (argumentCount >= 3 && !JS_IsUndefined(argumentValues[2])) {
        relativeTo = context->GetPropertyStr(argumentValues[2], CSTR("relativeTo"));
        if (JS_IsException(relativeTo))
            return JS_EXCEPTION;
        if (!JS_IsUndefined(relativeTo)) {
            if (JS_IsObject(relativeTo)) {
                JSPlainDateTimeData *pdt = (JSPlainDateTimeData*)JS_GetOpaque(relativeTo, jsPlaindatetimeClassId);
                if (pdt && (pdt->calendar == CAL_ISO8601 || pdt->calendar == CAL_GREGORY)) {
                    JSValue plainDate = jsCreatePlaindate(context, pdt->year, pdt->month, pdt->day);
                    context->FreeValue(relativeTo);
                    relativeTo = plainDate;
                    if (JS_IsException(relativeTo))
                        return JS_EXCEPTION;
                }
                if (!JS_GetOpaque(relativeTo, jsPlaindateClassId) &&
                    !JS_GetOpaque(relativeTo, jsPlaindatetimeClassId) &&
                    !JS_GetOpaque(relativeTo, jsZoneddatetimeClassId)) {
                    JSValue converted = tiConvertRelativeToPropertyBag(context, relativeTo);
                    context->FreeValue(relativeTo);
                    relativeTo = converted;
                    if (JS_IsException(relativeTo))
                        return JS_EXCEPTION;
                }
            } else if (JS_IsString(relativeTo)) {
                const char *rt_str = context->ToCString(relativeTo);
                if (!rt_str) {
                    context->FreeValue(relativeTo);
                    return JS_EXCEPTION;
                }
                context->FreeValue(relativeTo);
                relativeTo = tiToTemporalRelativeToString(context, rt_str);
                context->FreeCString(rt_str);
                if (JS_IsException(relativeTo))
                    return JS_EXCEPTION;
            }
        }
    }
    /* Early exit if all fields are equal (spec step 5) */
    if (d1.years == d2.years && d1.months == d2.months && d1.weeks == d2.weeks &&
        d1.days == d2.days && d1.hours == d2.hours && d1.minutes == d2.minutes &&
        d1.seconds == d2.seconds && d1.milliseconds == d2.milliseconds &&
        d1.microseconds.int128Value == d2.microseconds.int128Value && d1.nanoseconds.int128Value == d2.nanoseconds.int128Value) {
        context->FreeValue(relativeTo);
        return context->NewInt32(0);
    }
    /* If calendar units are present, relativeTo is required */
    if (d1.years != 0 || d1.months != 0 || d1.weeks != 0 ||
        d2.years != 0 || d2.months != 0 || d2.weeks != 0) {
        if (JS_IsUndefined(relativeTo))
            return context->ThrowRangeError("relativeTo is required");
    }
    /* If relativeTo is ISO PlainDate/PlainDateTime, use actual calendar
       arithmetic instead of approximate total nanoseconds. */
    if (!JS_IsUndefined(relativeTo)) {
        JSPlainDateData *pd = (JSPlainDateData*)JS_GetOpaque(relativeTo, jsPlaindateClassId);
        JSPlainDateTimeData *pdt = (JSPlainDateTimeData*)JS_GetOpaque(relativeTo, jsPlaindatetimeClassId);
        if (pd && (pd->calendar == CAL_ISO8601 || pd->calendar == CAL_GREGORY)) {
            /* For time-only durations, skip calendar arithmetic and compare directly */
            if (d1.years == 0 && d1.months == 0 && d1.weeks == 0 && d1.days == 0 &&
                d2.years == 0 && d2.months == 0 && d2.weeks == 0 && d2.days == 0) {
                context->FreeValue(relativeTo);
                goto compareTotalNanoseconds;
            }
            int y1, m1, d1d, h1, min1, s1, ms1, us1, ns1;
            int y2, m2, d2d, h2, min2, s2, ms2, us2, ns2;
            jsInt128T microsecondsValue = d1.microseconds.int128Value;
            jsInt128T nanosecondsValue = d1.nanoseconds.int128Value;
            if (tiIsoDatetimeAddDuration(
                pd->year, pd->month, pd->day, 0, 0, 0, 0, 0, 0,
                d1.years, d1.months, d1.weeks, d1.days,
                d1.hours, d1.minutes, d1.seconds, d1.milliseconds, microsecondsValue, nanosecondsValue,
                &y1, &m1, &d1d, &h1, &min1, &s1, &ms1, &us1, &ns1) < 0) {
                context->FreeValue(relativeTo);
                return context->ThrowRangeError("duration out of range");
            }
            if (!tiIsDateWithinIsoLimits(y1, m1, d1d)) {
                context->FreeValue(relativeTo);
                return context->ThrowRangeError("duration out of range");
            }
            microsecondsValue = d2.microseconds.int128Value;
            nanosecondsValue = d2.nanoseconds.int128Value;
            if (tiIsoDatetimeAddDuration(
                pd->year, pd->month, pd->day, 0, 0, 0, 0, 0, 0,
                d2.years, d2.months, d2.weeks, d2.days,
                d2.hours, d2.minutes, d2.seconds, d2.milliseconds, microsecondsValue, nanosecondsValue,
                &y2, &m2, &d2d, &h2, &min2, &s2, &ms2, &us2, &ns2) < 0) {
                context->FreeValue(relativeTo);
                return context->ThrowRangeError("duration out of range");
            }
            if (!tiIsDateWithinIsoLimits(y2, m2, d2d)) {
                context->FreeValue(relativeTo);
                return context->ThrowRangeError("duration out of range");
            }
            {
                int64_t sec1 = plainDateTimeToOrdinalDays(y1, m1, d1d) * 86400LL + h1 * 3600LL + min1 * 60LL + s1;
                int64_t sec2 = plainDateTimeToOrdinalDays(y2, m2, d2d) * 86400LL + h2 * 3600LL + min2 * 60LL + s2;
                jsInt128T epoch1 = (jsInt128T)sec1 * 1000000000LL + (jsInt128T)ms1 * 1000000LL + (jsInt128T)us1 * 1000LL + (jsInt128T)ns1;
                jsInt128T epoch2 = (jsInt128T)sec2 * 1000000000LL + (jsInt128T)ms2 * 1000000LL + (jsInt128T)us2 * 1000LL + (jsInt128T)ns2;
                context->FreeValue(relativeTo);
                if (epoch1 < epoch2) return context->NewInt32(-1);
                if (epoch1 > epoch2) return context->NewInt32(1);
                return context->NewInt32(0);
            }
        } else if (pdt && (pdt->calendar == CAL_ISO8601 || pdt->calendar == CAL_GREGORY)) {
            /* For time-only durations, skip calendar arithmetic and compare directly */
            if (d1.years == 0 && d1.months == 0 && d1.weeks == 0 && d1.days == 0 &&
                d2.years == 0 && d2.months == 0 && d2.weeks == 0 && d2.days == 0) {
                context->FreeValue(relativeTo);
                goto compareTotalNanoseconds;
            }
            int y1, m1, d1d, h1, min1, s1, ms1, us1, ns1;
            int y2, m2, d2d, h2, min2, s2, ms2, us2, ns2;
            jsInt128T microsecondsValue = d1.microseconds.int128Value;
            jsInt128T nanosecondsValue = d1.nanoseconds.int128Value;
            if (tiIsoDatetimeAddDuration(
                pdt->year, pdt->month, pdt->day, pdt->hour, pdt->minute, pdt->second,
                pdt->millisecond, pdt->microsecond, pdt->nanosecond,
                d1.years, d1.months, d1.weeks, d1.days,
                d1.hours, d1.minutes, d1.seconds, d1.milliseconds, microsecondsValue, nanosecondsValue,
                &y1, &m1, &d1d, &h1, &min1, &s1, &ms1, &us1, &ns1) < 0) {
                context->FreeValue(relativeTo);
                return context->ThrowRangeError("duration out of range");
            }
            if (!tiIsDateWithinIsoLimits(y1, m1, d1d)) {
                context->FreeValue(relativeTo);
                return context->ThrowRangeError("duration out of range");
            }
            microsecondsValue = d2.microseconds.int128Value;
            nanosecondsValue = d2.nanoseconds.int128Value;
            if (tiIsoDatetimeAddDuration(
                pdt->year, pdt->month, pdt->day, pdt->hour, pdt->minute, pdt->second,
                pdt->millisecond, pdt->microsecond, pdt->nanosecond,
                d2.years, d2.months, d2.weeks, d2.days,
                d2.hours, d2.minutes, d2.seconds, d2.milliseconds, microsecondsValue, nanosecondsValue,
                &y2, &m2, &d2d, &h2, &min2, &s2, &ms2, &us2, &ns2) < 0) {
                context->FreeValue(relativeTo);
                return context->ThrowRangeError("duration out of range");
            }
            if (!tiIsDateWithinIsoLimits(y2, m2, d2d)) {
                context->FreeValue(relativeTo);
                return context->ThrowRangeError("duration out of range");
            }
            {
                int64_t sec1 = plainDateTimeToOrdinalDays(y1, m1, d1d) * 86400LL + h1 * 3600LL + min1 * 60LL + s1;
                int64_t sec2 = plainDateTimeToOrdinalDays(y2, m2, d2d) * 86400LL + h2 * 3600LL + min2 * 60LL + s2;
                jsInt128T epoch1 = (jsInt128T)sec1 * 1000000000LL + (jsInt128T)ms1 * 1000000LL + (jsInt128T)us1 * 1000LL + (jsInt128T)ns1;
                jsInt128T epoch2 = (jsInt128T)sec2 * 1000000000LL + (jsInt128T)ms2 * 1000000LL + (jsInt128T)us2 * 1000LL + (jsInt128T)ns2;
                context->FreeValue(relativeTo);
                if (epoch1 < epoch2) return context->NewInt32(-1);
                if (epoch1 > epoch2) return context->NewInt32(1);
                return context->NewInt32(0);
            }
        } else {
            JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(relativeTo, jsZoneddatetimeClassId);
            if (zdt) {
                /* Only use ZonedDateTime arithmetic if date units are present.
                   For time-only durations, fall through to plain nanosecond comparison
                   to avoid spurious out-of-range errors from adding to boundary instants. */
                if (d1.years == 0 && d1.months == 0 && d1.weeks == 0 && d1.days == 0 &&
                    d2.years == 0 && d2.months == 0 && d2.weeks == 0 && d2.days == 0) {
                    context->FreeValue(relativeTo);
                    goto compareTotalNanoseconds;
                }
                JSValue d1Object = jsCreateDuration(context, &d1);
                if (JS_IsException(d1Object)) {
                    context->FreeValue(relativeTo);
                    return JS_EXCEPTION;
                }
                JSValue after1 = jsZoneddatetimeAdd(context, relativeTo, 1, &d1Object);
                context->FreeValue(d1Object);
                if (JS_IsException(after1)) {
                    context->FreeValue(relativeTo);
                    return JS_EXCEPTION;
                }
                JSValue d2Object = jsCreateDuration(context, &d2);
                if (JS_IsException(d2Object)) {
                    context->FreeValue(after1);
                    context->FreeValue(relativeTo);
                    return JS_EXCEPTION;
                }
                JSValue after2 = jsZoneddatetimeAdd(context, relativeTo, 1, &d2Object);
                context->FreeValue(d2Object);
                context->FreeValue(relativeTo);
                if (JS_IsException(after2)) {
                    context->FreeValue(after1);
                    return JS_EXCEPTION;
                }
                JSZonedDateTimeData *a1 = (JSZonedDateTimeData*)JS_GetOpaque(after1, jsZoneddatetimeClassId);
                JSZonedDateTimeData *a2 = (JSZonedDateTimeData*)JS_GetOpaque(after2, jsZoneddatetimeClassId);
                jsInt128T ns1 = tiTimespecToNanoseconds(&a1->ts);
                jsInt128T ns2 = tiTimespecToNanoseconds(&a2->ts);
                context->FreeValue(after1);
                context->FreeValue(after2);
                if (ns1 < ns2) return context->NewInt32(-1);
                if (ns1 > ns2) return context->NewInt32(1);
                return context->NewInt32(0);
            }
        }
    }
    context->FreeValue(relativeTo);
compareTotalNanoseconds:
    /* Compare using exact js_int128_t arithmetic */
    {
        jsInt128T total1 = durationToTotalNanoseconds(&d1);
        jsInt128T total2 = durationToTotalNanoseconds(&d2);
        if (total1 < total2)
            return context->NewInt32(-1);
        if (total1 > total2)
            return context->NewInt32(1);
        return context->NewInt32(0);
    }
}

static int durationHasCalendarUnits(const JSDurationData *s)
{
    return s->years != 0 || s->months != 0 || s->weeks != 0;
}

/* Format an instant difference (in nanoseconds) as a JSDurationData time
   duration, capping fields according to largestUnit (a time unit:
   hour..nanosecond).  All date fields in out are zeroed. */
static void durationFormatTimeNanoseconds(jsInt128T totalNanoseconds, TIUnit largestUnit, JSDurationData *out)
{
    memset(out, 0, sizeof(*out));
    int sign = (totalNanoseconds < 0) ? -1 : 1;
    jsInt128T absNanoseconds = totalNanoseconds >= 0 ? totalNanoseconds : -totalNanoseconds;
    int64_t totalSeconds = (int64_t)(absNanoseconds / 1000000000LL);
    int32_t remainderNanoseconds = (int32_t)(absNanoseconds % 1000000000LL);

    if (largestUnit == TI_UNIT_HOUR) {
        out->hours = sign * (totalSeconds / 3600);
        totalSeconds %= 3600;
        out->minutes = sign * (totalSeconds / 60);
        totalSeconds %= 60;
        out->seconds = sign * totalSeconds;
        out->milliseconds = sign * (remainderNanoseconds / 1000000);
        remainderNanoseconds %= 1000000;
        out->microseconds.int128Value = sign * (remainderNanoseconds / 1000);
        out->nanoseconds.int128Value = sign * (remainderNanoseconds % 1000);
    } else if (largestUnit == TI_UNIT_MINUTE) {
        out->minutes = sign * (totalSeconds / 60);
        totalSeconds %= 60;
        out->seconds = sign * totalSeconds;
        out->milliseconds = sign * (remainderNanoseconds / 1000000);
        remainderNanoseconds %= 1000000;
        out->microseconds.int128Value = sign * (remainderNanoseconds / 1000);
        out->nanoseconds.int128Value = sign * (remainderNanoseconds % 1000);
    } else if (largestUnit == TI_UNIT_SECOND) {
        out->seconds = sign * totalSeconds;
        out->milliseconds = sign * (remainderNanoseconds / 1000000);
        remainderNanoseconds %= 1000000;
        out->microseconds.int128Value = sign * (remainderNanoseconds / 1000);
        out->nanoseconds.int128Value = sign * (remainderNanoseconds % 1000);
    } else if (largestUnit == TI_UNIT_MILLISECOND) {
        out->milliseconds = sign * (totalSeconds * 1000 + remainderNanoseconds / 1000000);
        remainderNanoseconds %= 1000000;
        out->microseconds.int128Value = sign * (remainderNanoseconds / 1000);
        out->nanoseconds.int128Value = sign * (remainderNanoseconds % 1000);
    } else if (largestUnit == TI_UNIT_MICROSECOND) {
        out->microseconds.int128Value = sign * (totalSeconds * 1000000LL + remainderNanoseconds / 1000);
        out->nanoseconds.int128Value = sign * (remainderNanoseconds % 1000);
    } else {
        /* TI_UNIT_NANOSECOND: everything in nanoseconds */
        out->nanoseconds.int128Value = sign * totalNanoseconds;
    }
}

static int clz128(jsUint128T a)
{
    if ((a >> 64) != 0)
        return clz64(a >> 64);
    else
        return clz64(a) + 64;
}

static jsUint128T shrRnd128(jsUint128T a, int n)
{
    jsUint128T addend;
    addend = ((jsUint128T)1 << (n - 1)) - 1 + ((a >> n) & 1);
    return (a + addend) >> n;
}

/* Divide a by b as a correctly-rounded double. */
static double durationTotalDivide(jsInt128T a, int64_t b)
{
    int aExp, bExp, qExp, rExp, sgn, shift;
    jsUint128T a1, q, r;
    uint64_t b1, m, result;

    if (a > -((int64_t)1 << 53) && a < ((int64_t)1 << 53) &&
        b > -((int64_t)1 << 53) && b < ((int64_t)1 << 53)) {
        /* fast case */
        return (double)(int64_t)a / (double)b;
    }

    if (a == 0)
        return 0;
    if (b < 0) {
        sgn = 1;
        b1 = -b;
    } else {
        sgn = 0;
        b1 = b;
    }

    if (a < 0) {
        sgn ^= 1;
        a1 = -a;
    } else {
        a1 = a;
    }

    aExp = 127 - clz128(a1); /* 2^a_exp <= a < 2^(a_exp + 1) */
    bExp = 63 - clz64(b1); /* 2^b_exp <= b < 2^(b_exp + 1) */

    /* Ensure that the quotient is >= 2^54: 
       2^(a_exp - b_exp - 1) < a/b < 2^(a_exp - b_exp + 1) */
    shift = maximumInt(54 - (aExp - bExp - 1), 0);
    a1 <<= shift;
    rExp = -shift;
    
    q = a1 / b1;
    r = a1 % b1;
    q |= (r != 0);
    qExp = 127 - clz128(q);
    assert(qExp >= 54);
    rExp += qExp - 1;
    shift = qExp - 52;
    m = shrRnd128(q, shift);
    if (m >= ((uint64_t)1 << 53))
        rExp++;
    result = ((uint64_t)sgn << 63) | ((uint64_t )(rExp + 1024) << 52) | (m & (((uint64_t)1 << 52) - 1));
    return uint64AsFloat64(result);
}

/* NudgeToCalendarUnit-style total for ZonedDateTime relativeTo.
   Computes total = (r1 * denominator + sign * numerator) / denominator
   where numerator = dest - start, denominator = end - start. */
static int durationTotalNudge(const char *timeZone, CalendarType calendar,
                                 JSTimeSpec origin, JSTimeSpec destination, JSDurationData *diff,
                                 TIUnit unit, double *out)
{
    /* Determine sign from the first non-zero field (same as InternalDurationSign) */
    int sign = 1;
    if (diff->years < 0) sign = -1;
    else if (diff->months < 0) sign = -1;
    else if (diff->weeks < 0) sign = -1;
    else if (diff->days < 0) sign = -1;
    else if (diff->hours < 0) sign = -1;
    else if (diff->minutes < 0) sign = -1;
    else if (diff->seconds < 0) sign = -1;
    else if (diff->milliseconds < 0) sign = -1;
    else if (diff->microseconds.int128Value < 0) sign = -1;
    else if (diff->nanoseconds.int128Value < 0) sign = -1;

    int64_t r1 = 0;
    JSDurationData startDirect = {0};
    JSDurationData endDirect = {0};

    switch (unit) {
    case TI_UNIT_YEAR:
        r1 = diff->years;
        startDirect.years = r1;
        startDirect.months = 0;
        startDirect.weeks = 0;
        startDirect.days = 0;
        endDirect.years = r1 + sign;
        endDirect.months = 0;
        endDirect.weeks = 0;
        endDirect.days = 0;
        break;
    case TI_UNIT_MONTH:
        r1 = diff->months;
        startDirect.years = diff->years;
        startDirect.months = r1;
        startDirect.weeks = 0;
        startDirect.days = 0;
        endDirect.years = diff->years;
        endDirect.months = r1 + sign;
        endDirect.weeks = 0;
        endDirect.days = 0;
        break;
    case TI_UNIT_WEEK: {
        /* Balance days into weeks like CalendarDateUntil(..., 'week') */
        int64_t wsy, wsm, wsd, wey, wem, wed;
        if (tiIsoCalendarDateAdd(0, 1, 1, diff->years, diff->months, 0, 0, (int*)&wsy, (int*)&wsm, (int*)&wsd) < 0)
            return -1;
        if (tiIsoCalendarDateAdd((int)wsy, (int)wsm, (int)wsd, 0, 0, 0, diff->days, (int*)&wey, (int*)&wem, (int*)&wed) < 0)
            return -1;
        int64_t wweeks = 0, wdays = 0;
        tiIsoCalendarDateUntil((int)wsy, (int)wsm, (int)wsd, (int)wey, (int)wem, (int)wed, TI_UNIT_WEEK,
                                    &wweeks, &wdays, NULL, NULL);
        r1 = diff->weeks + wweeks;
        startDirect.years = diff->years;
        startDirect.months = diff->months;
        startDirect.weeks = r1;
        startDirect.days = 0;
        endDirect.years = diff->years;
        endDirect.months = diff->months;
        endDirect.weeks = r1 + sign;
        endDirect.days = 0;
        break;
    }
    case TI_UNIT_DAY:
        r1 = diff->days;
        startDirect.years = diff->years;
        startDirect.months = diff->months;
        startDirect.weeks = diff->weeks;
        startDirect.days = r1;
        endDirect.years = diff->years;
        endDirect.months = diff->months;
        endDirect.weeks = diff->weeks;
        endDirect.days = r1 + sign;
        break;
    default:
        return -1;
    }

    JSTimeSpec startTs, endTs;
    if (tiZoneddatetimeAddDurationIso(timeZone, calendar, origin, &startDirect, 1, &startTs) < 0)
        return -1;
    if (tiZoneddatetimeAddDurationIso(timeZone, calendar, origin, &endDirect, 1, &endTs) < 0)
        return -1;

    jsInt128T startNanoseconds = tiTimespecToNanoseconds(&startTs);
    jsInt128T endNanoseconds = tiTimespecToNanoseconds(&endTs);
    jsInt128T destinationNanoseconds = tiTimespecToNanoseconds(&destination);

    /* Expand window if dest is outside */
    if (sign == 1) {
        if (!(startNanoseconds <= destinationNanoseconds && destinationNanoseconds <= endNanoseconds)) {
            r1 += sign;
            startDirect = endDirect;
            endDirect.years = startDirect.years;
            endDirect.months = startDirect.months;
            endDirect.weeks = startDirect.weeks;
            endDirect.days = startDirect.days;
            switch (unit) {
            case TI_UNIT_YEAR: endDirect.years += sign; endDirect.months = 0; endDirect.weeks = 0; endDirect.days = 0; break;
            case TI_UNIT_MONTH: endDirect.months += sign; endDirect.weeks = 0; endDirect.days = 0; break;
            case TI_UNIT_WEEK: endDirect.weeks += sign; endDirect.days = 0; break;
            case TI_UNIT_DAY: endDirect.days += sign; break;
            default: break;
            }
            if (tiZoneddatetimeAddDurationIso(timeZone, calendar, origin, &startDirect, 1, &startTs) < 0)
                return -1;
            if (tiZoneddatetimeAddDurationIso(timeZone, calendar, origin, &endDirect, 1, &endTs) < 0)
                return -1;
            startNanoseconds = tiTimespecToNanoseconds(&startTs);
            endNanoseconds = tiTimespecToNanoseconds(&endTs);
        }
    } else {
        if (!(endNanoseconds <= destinationNanoseconds && destinationNanoseconds <= startNanoseconds)) {
            r1 += sign;
            startDirect = endDirect;
            endDirect.years = startDirect.years;
            endDirect.months = startDirect.months;
            endDirect.weeks = startDirect.weeks;
            endDirect.days = startDirect.days;
            switch (unit) {
            case TI_UNIT_YEAR: endDirect.years += sign; endDirect.months = 0; endDirect.weeks = 0; endDirect.days = 0; break;
            case TI_UNIT_MONTH: endDirect.months += sign; endDirect.weeks = 0; endDirect.days = 0; break;
            case TI_UNIT_WEEK: endDirect.weeks += sign; endDirect.days = 0; break;
            case TI_UNIT_DAY: endDirect.days += sign; break;
            default: break;
            }
            if (tiZoneddatetimeAddDurationIso(timeZone, calendar, origin, &startDirect, 1, &startTs) < 0)
                return -1;
            if (tiZoneddatetimeAddDurationIso(timeZone, calendar, origin, &endDirect, 1, &endTs) < 0)
                return -1;
            startNanoseconds = tiTimespecToNanoseconds(&startTs);
            endNanoseconds = tiTimespecToNanoseconds(&endTs);
        }
    }

    jsInt128T numerator = destinationNanoseconds - startNanoseconds;
    int64_t denominator = endNanoseconds - startNanoseconds;

    if (denominator == 0) {
        *out = (double)r1;
    } else {
        *out = durationTotalDivide((jsInt128T)r1 * denominator + sign * numerator, denominator);
    }
    return 0;
}

/* Check if adding sign days to a ZonedDateTime would stay within instant limits.
   For now, only supports UTC. Returns TRUE if in range or cannot determine. */
static BOOL tiZoneddatetimeDayBoundaryInRange(JSZonedDateTimeData *zdt, int sign)
{
    if (strcmp(zdt->timeZone, "UTC") != 0)
        return TRUE;
    {
        jsInt128T epochNanoseconds = tiTimespecToNanoseconds(&zdt->ts);
        int64_t ordinal = (int64_t)(epochNanoseconds / 86400000000000LL);
        int64_t timeNanoseconds = (int64_t)(epochNanoseconds % 86400000000000LL);
        if (timeNanoseconds < 0) {
            timeNanoseconds += 86400000000000LL;
            ordinal -= 1;
        }
        ordinal += sign;
        {
            jsInt128T newEpochNanoseconds = (jsInt128T)ordinal * 86400000000000LL + timeNanoseconds;
            jsInt128T limit = (jsInt128T)INSTANT_MAX_SECS * 1000000000LL;
            return (newEpochNanoseconds >= -limit && newEpochNanoseconds <= limit);
        }
    }
}

/* Convert a relativeTo string to a Temporal object (PlainDate, PlainDateTime,
   or ZonedDateTime). Returns the object or JS_EXCEPTION on error. */
static JSValue tiToTemporalRelativeToString(JSContext *context, const char *str)
{
    TISODateTimeParseResult r;
    memset(&r, 0, sizeof(r));
    if (tiParseIsoDatetimeString(context, str, &r, TI_PARSE_DEFAULT) < 0)
        return context->ThrowRangeError("invalid relativeTo string");
    if (!r.hasDate)
        return context->ThrowRangeError("invalid relativeTo string");
    if (r.hasUtc && !r.hasTimeZoneAnnotation)
        return context->ThrowRangeError("invalid relativeTo string");

    if (r.hasTimeZoneAnnotation) {
        /* ZonedDateTime: call ZonedDateTime.from directly for proper
           offset/timezone validation */
        JSValue stringValue = context->NewString(CString::FromNul(str, CSTRING_MAX_LEN));
        JSValue result = jsZoneddatetimeFrom(context, JS_UNDEFINED, 1, &stringValue);
        context->FreeValue(stringValue);
        return result;
    } else {
        /* GetTemporalRelativeToOption returns PlainDate for all strings
           without time zone, discarding any time component. */
        if (r.hasCalendar && r.calendar != CAL_ISO8601)
            return context->ThrowRangeError("invalid calendar ID");
        return jsCreatePlaindate(context, r.year, r.month, r.day);
    }
}

static JSValue tiConvertRelativeToPropertyBag(JSContext *context, JSValueConst object)
{
    TIPreparedFields fields;
    JSValue result;
    CalendarType cal = CAL_ISO8601;
    uint32_t fieldMask = TI_FIELD_YEAR | TI_FIELD_MONTH | TI_FIELD_MONTH_CODE |
                          TI_FIELD_DAY | TI_FIELD_HOUR | TI_FIELD_MINUTE |
                          TI_FIELD_SECOND | TI_FIELD_MILLISECOND | TI_FIELD_MICROSECOND |
                          TI_FIELD_NANOSECOND | TI_FIELD_OFFSET | TI_FIELD_TIMEZONE;

    if (tiResolveCalendarFromObject(context, object, &cal) < 0)
        return JS_EXCEPTION;

    if (tiPrepareCalendarFields(context, object, fieldMask, 0, 0, &fields, cal) < 0)
        return JS_EXCEPTION;

    if (fields.presentMask & TI_FIELD_TIMEZONE) {
        result = tiCreateZoneddatetimeFromFields(context, &fields, 1, JS_UNDEFINED);
    } else {
        /* GetTemporalRelativeToOption returns PlainDate for all objects
           without time zone, discarding any time component. */
        result = tiCreatePlaindateFromFields(context, &fields, 1);
    }

    return result;
}

/* Compute exact total for ISO calendar total() with years/months/weeks unit.
   This implements NudgeToCalendarUnit behavior for the ISO calendar.
   rel_time_ns and target_time_ns are the time-of-day nanosecond offsets
   (hour*3600*1e9 + minute*60*1e9 + second*1e9 + ms*1e6 + us*1e3 + ns). */
static double tiIsoTotalInUnit(int relativeYear, int relativeMonth, int relativeDay,
                             int targetYear, int targetMonth, int targetDay,
                             TIUnit unit, int64_t relativeTimeNanoseconds, int64_t targetTimeNanoseconds)
{
    int64_t years = 0, months = 0, weeks = 0, days = 0;
    int64_t startOrd, endOrd, targetOrd;
    int sy, sm, sd, ey, em, ed;
    int sign;
    const int64_t DAY_NS = 86400000000000LL;

    targetOrd = plainDateTimeToOrdinalDays(targetYear, targetMonth, targetDay);

    if (unit == TI_UNIT_YEAR) {
        tiIsoCalendarDateUntil(relativeYear, relativeMonth, relativeDay,
                                    targetYear, targetMonth, targetDay,
                                    TI_UNIT_YEAR, &years, &months, &weeks, &days);
        sign = (years < 0 || (years == 0 && months < 0) ||
                (years == 0 && months == 0 && weeks < 0) ||
                (years == 0 && months == 0 && weeks == 0 && days < 0)) ? -1 : 1;
        tiIsoCalendarDateAdd(relativeYear, relativeMonth, relativeDay, years, 0, 0, 0, &sy, &sm, &sd);
        startOrd = plainDateTimeToOrdinalDays(sy, sm, sd);
        tiIsoCalendarDateAdd(relativeYear, relativeMonth, relativeDay, years + sign, 0, 0, 0, &ey, &em, &ed);
        endOrd = plainDateTimeToOrdinalDays(ey, em, ed);
        if (endOrd == startOrd) endOrd = startOrd + sign; /* shouldn't happen */
        jsInt128T number = (jsInt128T)years * (endOrd - startOrd) * DAY_NS
                     + ((jsInt128T)(targetOrd - startOrd) * DAY_NS + (targetTimeNanoseconds - relativeTimeNanoseconds)) * sign;
        int64_t den = (endOrd - startOrd) * DAY_NS;
        return durationTotalDivide(number, den);
    } else if (unit == TI_UNIT_MONTH) {
        tiIsoCalendarDateUntil(relativeYear, relativeMonth, relativeDay,
                                    targetYear, targetMonth, targetDay,
                                    TI_UNIT_MONTH, &years, &months, &weeks, &days);
        int64_t totalMonths = years * 12 + months;
        sign = (totalMonths < 0 || (totalMonths == 0 && weeks < 0) ||
                (totalMonths == 0 && weeks == 0 && days < 0)) ? -1 : 1;
        int64_t r1 = totalMonths;
        int64_t r2 = r1 + sign;

        tiIsoCalendarDateAdd(relativeYear, relativeMonth, relativeDay, 0, r1, 0, 0, &sy, &sm, &sd);
        startOrd = plainDateTimeToOrdinalDays(sy, sm, sd);
        tiIsoCalendarDateAdd(relativeYear, relativeMonth, relativeDay, 0, r2, 0, 0, &ey, &em, &ed);
        endOrd = plainDateTimeToOrdinalDays(ey, em, ed);

        jsInt128T startEpochNs = (jsInt128T)startOrd * DAY_NS + relativeTimeNanoseconds;
        jsInt128T endEpochNs = (jsInt128T)endOrd * DAY_NS + relativeTimeNanoseconds;
        jsInt128T destEpochNs = (jsInt128T)targetOrd * DAY_NS + targetTimeNanoseconds;

        BOOL inBounds = (sign == 1) ? (startEpochNs <= destEpochNs && destEpochNs <= endEpochNs)
                                     : (endEpochNs <= destEpochNs && destEpochNs <= startEpochNs);
        if (!inBounds) {
            r1 += sign;
            r2 += sign;
            tiIsoCalendarDateAdd(relativeYear, relativeMonth, relativeDay, 0, r1, 0, 0, &sy, &sm, &sd);
            startOrd = plainDateTimeToOrdinalDays(sy, sm, sd);
            tiIsoCalendarDateAdd(relativeYear, relativeMonth, relativeDay, 0, r2, 0, 0, &ey, &em, &ed);
            endOrd = plainDateTimeToOrdinalDays(ey, em, ed);
        }

        if (endOrd == startOrd) endOrd = startOrd + sign; /* shouldn't happen */

        jsInt128T number = (jsInt128T)r1 * (endOrd - startOrd) * DAY_NS
                     + ((jsInt128T)(targetOrd - startOrd) * DAY_NS + (targetTimeNanoseconds - relativeTimeNanoseconds)) * sign;
        int64_t den = (endOrd - startOrd) * DAY_NS;
        return durationTotalDivide(number, den);
    } else if (unit == TI_UNIT_WEEK) {
        tiIsoCalendarDateUntil(relativeYear, relativeMonth, relativeDay,
                                    targetYear, targetMonth, targetDay,
                                    TI_UNIT_WEEK, &years, &months, &weeks, &days);
        sign = (weeks < 0 || (weeks == 0 && days < 0)) ? -1 : 1;
        tiIsoCalendarDateAdd(relativeYear, relativeMonth, relativeDay, 0, 0, weeks, 0, &sy, &sm, &sd);
        startOrd = plainDateTimeToOrdinalDays(sy, sm, sd);
        tiIsoCalendarDateAdd(relativeYear, relativeMonth, relativeDay, 0, 0, weeks + sign, 0, &ey, &em, &ed);
        endOrd = plainDateTimeToOrdinalDays(ey, em, ed);
        if (endOrd == startOrd) endOrd = startOrd + sign; /* shouldn't happen */
        jsInt128T number = (jsInt128T)weeks * (endOrd - startOrd) * DAY_NS
                     + ((jsInt128T)(targetOrd - startOrd) * DAY_NS + (targetTimeNanoseconds - relativeTimeNanoseconds)) * sign;
        int64_t den = (endOrd - startOrd) * DAY_NS;
        return durationTotalDivide(number, den);
    }
    return 0.0;
}

static JSValue jsDurationTotal(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSDurationData *s;
    TIUnit unitEnum = TI_UNIT_INVALID;
    JSValue relativeTo_val = JS_UNDEFINED;
    double total;
    int has_relativeTo = 0;
    int isCalendarUnit;
    int hasCalendarUnits;
    int relativeYear = 0, relativeMonth = 0, relativeDay = 0;
    int relativeHour = 0, relativeMinute = 0, relativeSecond = 0, relativeMilliseconds = 0, relativeMicroseconds = 0, relativeNanoseconds = 0;
    int useIso = 0;

    if (JS_IsUndefined(argumentValues[0]))
        return context->ThrowTypeError("total requires a unit argument");

    if (!JS_IsString(argumentValues[0]) && !JS_IsObject(argumentValues[0]))
        return context->ThrowTypeError("total requires a unit argument");

    s = (JSDurationData*)context->GetOpaque2(thisValue, jsDurationClassId);
    if (!s)
        return JS_EXCEPTION;

    if (JS_IsString(argumentValues[0])) {
        /* String shorthand: unit is the argument, relativeTo is undefined */
        const char *unitString = context->ToCString(argumentValues[0]);
        if (!unitString)
            return JS_EXCEPTION;
        unitEnum = tiStringToUnit(unitString, strlen(unitString));
        context->FreeCString(unitString);
        if (unitEnum == TI_UNIT_INVALID)
            return context->ThrowRangeError("invalid unit");
    } else {
        /* Object argument: read relativeTo first, then unit */
        JSValue options = context->ToObject(argumentValues[0]);
        if (JS_IsException(options))
            return JS_EXCEPTION;

        relativeTo_val = context->GetPropertyStr(options, CSTR("relativeTo"));
        if (JS_IsException(relativeTo_val)) {
            context->FreeValue(options);
            return JS_EXCEPTION;
        }
        if (!JS_IsUndefined(relativeTo_val)) {
            if (!JS_IsString(relativeTo_val) && !JS_IsObject(relativeTo_val)) {
                context->FreeValue(options);
                context->FreeValue(relativeTo_val);
                return context->ThrowTypeError("invalid relativeTo");
            }
            has_relativeTo = 1;
        }

        /* Convert relativeTo string to Temporal object */
        if (has_relativeTo && JS_IsString(relativeTo_val)) {
            const char *rt_str = context->ToCString(relativeTo_val);
            if (!rt_str) {
                context->FreeValue(options);
                goto fail;
            }
            context->FreeValue(relativeTo_val);
            relativeTo_val = tiToTemporalRelativeToString(context, rt_str);
            context->FreeCString(rt_str);
            if (JS_IsException(relativeTo_val)) {
                context->FreeValue(options);
                goto fail;
            }
        }
        /* Convert PlainDateTime objects to PlainDate per GetTemporalRelativeToOption */
        if (has_relativeTo && JS_IsObject(relativeTo_val)) {
            JSPlainDateTimeData *pdt = (JSPlainDateTimeData*)JS_GetOpaque(relativeTo_val, jsPlaindatetimeClassId);
            if (pdt && (pdt->calendar == CAL_ISO8601 || pdt->calendar == CAL_GREGORY)) {
                JSValue plainDate = jsCreatePlaindate(context, pdt->year, pdt->month, pdt->day);
                context->FreeValue(relativeTo_val);
                relativeTo_val = plainDate;
                if (JS_IsException(relativeTo_val)) {
                    context->FreeValue(options);
                    goto fail;
                }
            }
        }
        /* Validate and convert relativeTo property bag before reading unit */
        if (has_relativeTo && JS_IsObject(relativeTo_val)) {
            if (!JS_GetOpaque(relativeTo_val, jsZoneddatetimeClassId) &&
                !JS_GetOpaque(relativeTo_val, jsPlaindateClassId) &&
                !JS_GetOpaque(relativeTo_val, jsPlaindatetimeClassId)) {
                JSValue converted = tiConvertRelativeToPropertyBag(context, relativeTo_val);
                context->FreeValue(relativeTo_val);
                relativeTo_val = converted;
                if (JS_IsException(relativeTo_val)) {
                    context->FreeValue(options);
                    goto fail;
                }
            }
        }

        if (tiParseUnitOption(context, options, CSTR("unit"), &unitEnum, 0, (TIUnit)0) < 0) {
            context->FreeValue(options);
            goto fail;
        }
        context->FreeValue(options);
    }

    isCalendarUnit = (unitEnum >= TI_UNIT_YEAR && unitEnum <= TI_UNIT_WEEK);
    hasCalendarUnits = durationHasCalendarUnits(s);

    /* Extract ISO date fields from relativeTo object */
    if (has_relativeTo && JS_IsObject(relativeTo_val)) {
        JSPlainDateData *pd = (JSPlainDateData*)JS_GetOpaque(relativeTo_val, jsPlaindateClassId);
        if (pd && (pd->calendar == CAL_ISO8601 || pd->calendar == CAL_GREGORY)) {
            relativeYear = pd->year; relativeMonth = pd->month; relativeDay = pd->day;
            useIso = 1;
        } else {
            JSPlainDateTimeData *pdt = (JSPlainDateTimeData*)JS_GetOpaque(relativeTo_val, jsPlaindatetimeClassId);
            if (pdt && (pdt->calendar == CAL_ISO8601 || pdt->calendar == CAL_GREGORY)) {
                relativeYear = pdt->year; relativeMonth = pdt->month; relativeDay = pdt->day;
                relativeHour = pdt->hour; relativeMinute = pdt->minute; relativeSecond = pdt->second;
                relativeMilliseconds = pdt->millisecond; relativeMicroseconds = pdt->microsecond; relativeNanoseconds = pdt->nanosecond;
                useIso = 1;
            } else {
                JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(relativeTo_val, jsZoneddatetimeClassId);
                if (zdt && (zdt->calendar == CAL_ISO8601 || zdt->calendar == CAL_GREGORY)) {
                    int64_t offset_sec = 0;
                    int timeZoneId = tiTimeZoneFindId(zdt->timeZone);
                    if (timeZoneId >= 0) {
                        offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, zdt->ts.secs);
                    } else {
                        int64_t offsetNanoseconds = 0;
                        int returnValue = tiParseTemporalTimezoneString(zdt->timeZone, &offsetNanoseconds);
                        if (returnValue >= 0)
                            offset_sec = offsetNanoseconds / 1000000000LL;
                    }
                    int64_t localSecond = zdt->ts.secs + offset_sec;
                    int localNanosecond = (int)zdt->ts.nsecs;
                    if (localNanosecond >= 1000000000) {
                        localSecond += 1;
                        localNanosecond -= 1000000000;
                    } else if (localNanosecond < 0) {
                        localSecond -= 1;
                        localNanosecond += 1000000000;
                    }
                    {
                        int64_t year64;
                        tiEpochSecondToDate(localSecond, &year64, &relativeMonth, &relativeDay, &relativeHour, &relativeMinute, &relativeSecond);
                        relativeYear = (int)year64;
                    }
                    relativeMilliseconds = localNanosecond / 1000000;
                    relativeMicroseconds = (localNanosecond / 1000) % 1000;
                    relativeNanoseconds = localNanosecond % 1000;
                    useIso = 1;
                }
            }
        }
    }

    /* If no relativeTo and either the duration or the unit involves calendar units, throw */
    if (!has_relativeTo && (hasCalendarUnits || isCalendarUnit)) {
        context->FreeValue(relativeTo_val);
        return context->ThrowRangeError("a starting point is required for durations with calendar units");
    }

    jsInt128T totalNanoseconds;
    int ty, tm, td, th, tmin, ts, tms, tus, tns;

    /* Zero duration always totals to 0, unless ZonedDateTime relativeTo
       requires NudgeToCalendarUnit validation for days. */
    if (s->years == 0 && s->months == 0 && s->weeks == 0 && s->days == 0 &&
        s->hours == 0 && s->minutes == 0 && s->seconds == 0 &&
        s->milliseconds == 0 && s->microseconds.int128Value == 0 && s->nanoseconds.int128Value == 0) {
        JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(relativeTo_val, jsZoneddatetimeClassId);
        if (zdt && unitEnum == TI_UNIT_DAY) {
            if (!tiZoneddatetimeDayBoundaryInRange(zdt, 1)) {
                context->FreeValue(relativeTo_val);
                return context->ThrowRangeError("relativeTo outside valid instant range");
            }
        }
        context->FreeValue(relativeTo_val);
        return context->NewFloat64(0);
    }

    /* ZonedDateTime relativeTo with ISO-like calendar: use AddZonedDateTime
       + DifferenceZonedDateTime per spec. */
    {
        JSZonedDateTimeData *zdt = NULL;
        if (has_relativeTo && JS_IsObject(relativeTo_val))
            zdt = (JSZonedDateTimeData*)JS_GetOpaque(relativeTo_val, jsZoneddatetimeClassId);
        if (zdt && (zdt->calendar == CAL_ISO8601 || zdt->calendar == CAL_GREGORY)) {
            JSTimeSpec origin = zdt->ts;
            JSTimeSpec target;
            JSDurationData addDirect = *s;
            if (tiZoneddatetimeAddDurationIso(zdt->timeZone, zdt->calendar, origin, &addDirect, 1, &target) < 0) {
                context->FreeValue(relativeTo_val);
                return context->ThrowRangeError("total result outside valid ISO range");
            }
            jsInt128T zonedDateTimeTotalNanoseconds = tiTimespecToNanoseconds(&target)
                                  - (tiTimespecToNanoseconds(&origin));

            if (unitEnum == TI_UNIT_DAY) {
                JSDurationData diff;
                if (tiZoneddatetimeDifferenceIso(zdt->timeZone, zdt->calendar, origin, target, TI_UNIT_DAY, &diff) < 0) {
                    context->FreeValue(relativeTo_val);
                    return context->ThrowRangeError("total result outside valid ISO range");
                }
                if (durationTotalNudge(zdt->timeZone, zdt->calendar, origin, target, &diff, TI_UNIT_DAY, &total) < 0) {
                    context->FreeValue(relativeTo_val);
                    return context->ThrowRangeError("total result outside valid ISO range");
                }
                context->FreeValue(relativeTo_val);
                return context->NewFloat64(total);
            } else if (unitEnum == TI_UNIT_YEAR) {
                JSDurationData diff;
                if (tiZoneddatetimeDifferenceIso(zdt->timeZone, zdt->calendar, origin, target, TI_UNIT_YEAR, &diff) < 0) {
                    context->FreeValue(relativeTo_val);
                    return context->ThrowRangeError("total result outside valid ISO range");
                }
                if (durationTotalNudge(zdt->timeZone, zdt->calendar, origin, target, &diff, TI_UNIT_YEAR, &total) < 0) {
                    context->FreeValue(relativeTo_val);
                    return context->ThrowRangeError("total result outside valid ISO range");
                }
                context->FreeValue(relativeTo_val);
                return context->NewFloat64(total);
            } else if (unitEnum == TI_UNIT_MONTH) {
                JSDurationData diff;
                if (tiZoneddatetimeDifferenceIso(zdt->timeZone, zdt->calendar, origin, target, TI_UNIT_MONTH, &diff) < 0) {
                    context->FreeValue(relativeTo_val);
                    return context->ThrowRangeError("total result outside valid ISO range");
                }
                if (durationTotalNudge(zdt->timeZone, zdt->calendar, origin, target, &diff, TI_UNIT_MONTH, &total) < 0) {
                    context->FreeValue(relativeTo_val);
                    return context->ThrowRangeError("total result outside valid ISO range");
                }
                context->FreeValue(relativeTo_val);
                return context->NewFloat64(total);
            } else if (unitEnum == TI_UNIT_WEEK) {
                JSDurationData diff;
                if (tiZoneddatetimeDifferenceIso(zdt->timeZone, zdt->calendar, origin, target, TI_UNIT_WEEK, &diff) < 0) {
                    context->FreeValue(relativeTo_val);
                    return context->ThrowRangeError("total result outside valid ISO range");
                }
                if (durationTotalNudge(zdt->timeZone, zdt->calendar, origin, target, &diff, TI_UNIT_WEEK, &total) < 0) {
                    context->FreeValue(relativeTo_val);
                    return context->ThrowRangeError("total result outside valid ISO range");
                }
                context->FreeValue(relativeTo_val);
                return context->NewFloat64(total);
            } else if (unitEnum == TI_UNIT_HOUR) {
                total = durationTotalDivide(zonedDateTimeTotalNanoseconds, 3600000000000ULL);
            } else if (unitEnum == TI_UNIT_MINUTE) {
                total = durationTotalDivide(zonedDateTimeTotalNanoseconds, 60000000000ULL);
            } else if (unitEnum == TI_UNIT_SECOND) {
                total = durationTotalDivide(zonedDateTimeTotalNanoseconds, 1000000000ULL);
            } else if (unitEnum == TI_UNIT_MILLISECOND) {
                total = durationTotalDivide(zonedDateTimeTotalNanoseconds, 1000000ULL);
            } else if (unitEnum == TI_UNIT_MICROSECOND) {
                total = durationTotalDivide(zonedDateTimeTotalNanoseconds, 1000ULL);
            } else if (unitEnum == TI_UNIT_NANOSECOND) {
                total = (double)zonedDateTimeTotalNanoseconds;
            } else {
                context->FreeValue(relativeTo_val);
                return context->ThrowRangeError("unit out of range");
            }
            context->FreeValue(relativeTo_val);
            return context->NewFloat64(total);
        }
    }

    /* Compute total nanoseconds as exact integer, then divide to avoid
       floating-point rounding order differences. For ISO calendar relativeTo
       with calendar-unit durations, compute the actual difference between
       relativeTo and relativeTo + duration. */
    if (has_relativeTo && (hasCalendarUnits || s->days != 0 || isCalendarUnit) && useIso) {
        jsInt128T microsecondsValue = s->microseconds.int128Value;
        jsInt128T nanosecondsValue = s->nanoseconds.int128Value;
        if (tiIsoDatetimeAddDuration(
            relativeYear, relativeMonth, relativeDay, relativeHour, relativeMinute, relativeSecond, relativeMilliseconds, relativeMicroseconds, relativeNanoseconds,
            s->years, s->months, s->weeks, s->days,
            s->hours, s->minutes, s->seconds, s->milliseconds, microsecondsValue, nanosecondsValue,
            &ty, &tm, &td, &th, &tmin, &ts, &tms, &tus, &tns) < 0) {
                context->FreeValue(relativeTo_val);
                return context->ThrowRangeError("total result outside valid ISO range");
            }
            if (!tiIsDateWithinIsoLimits(ty, tm, td)) {
                context->FreeValue(relativeTo_val);
                return context->ThrowRangeError("total result outside valid ISO range");
            }
            if (JS_GetOpaque(relativeTo_val, jsPlaindateClassId)) {
                if (!plainDateTimeIsWithinLimits(relativeYear, relativeMonth, relativeDay, relativeHour, relativeMinute, relativeSecond, relativeMilliseconds, relativeMicroseconds, relativeNanoseconds) ||
                    !plainDateTimeIsWithinLimits(ty, tm, td, th, tmin, ts, tms, tus, tns)) {
                    context->FreeValue(relativeTo_val);
                    return context->ThrowRangeError("relativeTo outside valid ISO range");
                }
            }
            {
                int64_t relativeTotalSeconds = plainDateTimeToOrdinalDays(relativeYear, relativeMonth, relativeDay) * 86400LL + relativeHour * 3600LL + relativeMinute * 60LL + relativeSecond;
                int64_t targetSecond = plainDateTimeToOrdinalDays(ty, tm, td) * 86400LL + th * 3600LL + tmin * 60LL + ts;
                jsInt128T relativeEpochNanoseconds = (jsInt128T)relativeTotalSeconds * 1000000000LL + (jsInt128T)relativeMilliseconds * 1000000LL + (jsInt128T)relativeMicroseconds * 1000LL + (jsInt128T)relativeNanoseconds;
                jsInt128T targetEpochNanoseconds = (jsInt128T)targetSecond * 1000000000LL + (jsInt128T)tms * 1000000LL + (jsInt128T)tus * 1000LL + (jsInt128T)tns;
                totalNanoseconds = targetEpochNanoseconds - relativeEpochNanoseconds;
            }
            /* NudgeToCalendarUnit validation: for calendar units with PlainDate
               or ZonedDateTime, ensure relativeTo + {unit: sign} is within ISO limits. */
            if (isCalendarUnit && (JS_GetOpaque(relativeTo_val, jsPlaindateClassId) ||
                                     (jsZoneddatetimeClassId && JS_GetOpaque(relativeTo_val, jsZoneddatetimeClassId)))) {
                int sign = (totalNanoseconds > 0) ? 1 : (totalNanoseconds < 0) ? -1 : 0;
                if (sign != 0) {
                    int ny, nm, nd;
                    int64_t addY = 0, addM = 0, addW = 0, addDirect = 0;
                    if (unitEnum == TI_UNIT_YEAR) addY = sign;
                    else if (unitEnum == TI_UNIT_MONTH) addM = sign;
                    else if (unitEnum == TI_UNIT_WEEK) addW = sign;
                    else if (unitEnum == TI_UNIT_DAY) addDirect = sign;
                    if (tiIsoCalendarDateAdd(relativeYear, relativeMonth, relativeDay, addY, addM, addW, addDirect, &ny, &nm, &nd) < 0 ||
                        !tiIsDateWithinIsoLimits(ny, nm, nd)) {
                        context->FreeValue(relativeTo_val);
                        return context->ThrowRangeError("total result outside valid ISO range");
                    }
                }
            }
        } else {
            if (has_relativeTo && useIso && JS_GetOpaque(relativeTo_val, jsPlaindateClassId)) {
                int ety, etm, etd, eth, etmin, ets, etms, etus, etns;
                if (tiIsoDatetimeAddDuration(
                    relativeYear, relativeMonth, relativeDay, relativeHour, relativeMinute, relativeSecond, relativeMilliseconds, relativeMicroseconds, relativeNanoseconds,
                    0, 0, 0, 0,
                    s->hours, s->minutes, s->seconds, s->milliseconds,
                    s->microseconds.int128Value, s->nanoseconds.int128Value,
                    &ety, &etm, &etd, &eth, &etmin, &ets, &etms, &etus, &etns) < 0) {
                    context->FreeValue(relativeTo_val);
                    return context->ThrowRangeError("relativeTo outside valid ISO range");
                }
                if (!plainDateTimeIsWithinLimits(relativeYear, relativeMonth, relativeDay, relativeHour, relativeMinute, relativeSecond, relativeMilliseconds, relativeMicroseconds, relativeNanoseconds) ||
                    !plainDateTimeIsWithinLimits(ety, etm, etd, eth, etmin, ets, etms, etus, etns)) {
                    context->FreeValue(relativeTo_val);
                    return context->ThrowRangeError("relativeTo outside valid ISO range");
                }
            }
            {
                int64_t totalSeconds = s->days * 86400LL +
                                        s->hours * 3600LL +
                                        s->minutes * 60LL +
                                        s->seconds;
                totalNanoseconds = (jsInt128T)totalSeconds * 1000000000LL +
                           (jsInt128T)s->milliseconds * 1000000LL +
                           s->microseconds.int128Value * 1000LL +
                           s->nanoseconds.int128Value;
            }
        }

        /* For ZonedDateTime relativeTo with time-only durations, validate
           that the result epoch nanoseconds are within Instant limits. */
        if (has_relativeTo && JS_IsObject(relativeTo_val)) {
            JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(relativeTo_val, jsZoneddatetimeClassId);
            if (zdt && s->years == 0 && s->months == 0 && s->weeks == 0 && s->days == 0) {
                jsInt128T zonedDateTimeEpochNanoseconds = tiTimespecToNanoseconds(&zdt->ts);
                jsInt128T targetEpochNanoseconds = zonedDateTimeEpochNanoseconds + totalNanoseconds;
                jsInt128T limit = (jsInt128T)INSTANT_MAX_SECS * 1000000000LL;
                if (targetEpochNanoseconds < -limit || targetEpochNanoseconds > limit) {
                    context->FreeValue(relativeTo_val);
                    return context->ThrowRangeError("epoch nanoseconds outside valid limits");
                }
            }
        }

        if (unitEnum == TI_UNIT_DAY) {
            total = durationTotalDivide(totalNanoseconds, 86400000000000ULL);
        } else if (unitEnum == TI_UNIT_HOUR) {
            total = durationTotalDivide(totalNanoseconds, 3600000000000ULL);
        } else if (unitEnum == TI_UNIT_MINUTE) {
            total = durationTotalDivide(totalNanoseconds, 60000000000ULL);
        } else if (unitEnum == TI_UNIT_SECOND) {
            total = durationTotalDivide(totalNanoseconds, 1000000000ULL);
        } else if (unitEnum == TI_UNIT_MILLISECOND) {
            total = durationTotalDivide(totalNanoseconds, 1000000ULL);
        } else if (unitEnum == TI_UNIT_MICROSECOND) {
            total = durationTotalDivide(totalNanoseconds, 1000ULL);
        } else if (unitEnum == TI_UNIT_NANOSECOND) {
            total = (double)totalNanoseconds;
        } else {
            /* Not a fixed-length time unit, fall through to calendar unit checks */
            goto calendarUnits;
        }

    context->FreeValue(relativeTo_val);
    return context->NewFloat64(total);

calendarUnits:
    if (has_relativeTo && useIso) {
        int64_t relativeTimeNanoseconds = (int64_t)relativeHour * 3600000000000LL
                            + (int64_t)relativeMinute * 60000000000LL
                            + (int64_t)relativeSecond * 1000000000LL
                            + (int64_t)relativeMilliseconds * 1000000LL
                            + (int64_t)relativeMicroseconds * 1000LL
                            + (int64_t)relativeNanoseconds;
        int64_t targetTimeNanoseconds = (int64_t)th * 3600000000000LL
                               + (int64_t)tmin * 60000000000LL
                               + (int64_t)ts * 1000000000LL
                               + (int64_t)tms * 1000000LL
                               + (int64_t)tus * 1000LL
                               + (int64_t)tns;
        total = tiIsoTotalInUnit(relativeYear, relativeMonth, relativeDay, ty, tm, td, unitEnum, relativeTimeNanoseconds, targetTimeNanoseconds);
        context->FreeValue(relativeTo_val);
        return context->NewFloat64(total);
    }

    goto failRange;

failRange:
    context->FreeValue(relativeTo_val);
    return context->ThrowRangeError("unit out of range");
fail:
    context->FreeValue(relativeTo_val);
    return JS_EXCEPTION;
}

static void durationBalanceSubseconds(JSDurationData *d)
{
    jsInt128T totalNanoseconds;
    /* Balance nanoseconds -> microseconds -> milliseconds -> seconds only */
    totalNanoseconds = d->nanoseconds.int128Value;
    d->nanoseconds.int128Value = totalNanoseconds % 1000;
    d->microseconds.int128Value += totalNanoseconds / 1000;
    
    totalNanoseconds = d->microseconds.int128Value;
    d->microseconds.int128Value = totalNanoseconds % 1000;
    d->milliseconds += (int64_t)(totalNanoseconds / 1000);
    
    totalNanoseconds = d->milliseconds;
    d->milliseconds = (int64_t)(totalNanoseconds % 1000);
    d->seconds += (int64_t)(totalNanoseconds / 1000);
}

/* Temporal.Duration.prototype.toString */
static int durationSign(const JSDurationData *d)
{
    if (d->years < 0) return -1;
    if (d->years > 0) return 1;
    if (d->months < 0) return -1;
    if (d->months > 0) return 1;
    if (d->weeks < 0) return -1;
    if (d->weeks > 0) return 1;
    if (d->days < 0) return -1;
    if (d->days > 0) return 1;
    if (d->hours < 0) return -1;
    if (d->hours > 0) return 1;
    if (d->minutes < 0) return -1;
    if (d->minutes > 0) return 1;
    if (d->seconds < 0) return -1;
    if (d->seconds > 0) return 1;
    if (d->milliseconds < 0) return -1;
    if (d->milliseconds > 0) return 1;
    if (d->microseconds.int128Value < 0) return -1;
    if (d->microseconds.int128Value > 0) return 1;
    if (d->nanoseconds.int128Value < 0) return -1;
    if (d->nanoseconds.int128Value > 0) return 1;
    return 0;
}

static jsInt128T roundInt128ToIncrement(jsInt128T x, jsInt128T increment, TIRoundingMode mode)
{
    jsInt128T q, r, qEuclid, rEuclid, result;

    if (increment == 1)
        return x;

    q = x / increment;
    r = x % increment;

    if (r < 0) {
        qEuclid = q - 1;
        rEuclid = r + increment;
    } else {
        qEuclid = q;
        rEuclid = r;
    }

    if (rEuclid == 0)
        return x;

    switch (mode) {
    case ROUND_CEIL:
        result = (qEuclid + 1) * increment;
        break;
    case ROUND_FLOOR:
        result = qEuclid * increment;
        break;
    case ROUND_TRUNC:
        result = (x >= 0 ? qEuclid : (qEuclid + 1)) * increment;
        break;
    case ROUND_EXPAND:
        result = (x >= 0 ? (qEuclid + 1) : qEuclid) * increment;
        break;
    case ROUND_HALF_EVEN:
        if (rEuclid * 2 < increment)
            result = qEuclid * increment;
        else if (rEuclid * 2 > increment)
            result = (qEuclid + 1) * increment;
        else
            result = ((qEuclid % 2) == 0) ? qEuclid * increment : (qEuclid + 1) * increment;
        break;
    case ROUND_HALF_CEIL:
        result = (rEuclid * 2 < increment) ? qEuclid * increment : (qEuclid + 1) * increment;
        break;
    case ROUND_HALF_FLOOR:
        result = (rEuclid * 2 <= increment) ? qEuclid * increment : (qEuclid + 1) * increment;
        break;
    case ROUND_HALF_EXPAND:
        result = (rEuclid * 2 < increment) ? qEuclid * increment : (qEuclid + 1) * increment;
        break;
    case ROUND_HALF_TRUNC:
        if (rEuclid * 2 < increment)
            result = qEuclid * increment;
        else if (rEuclid * 2 > increment)
            result = (qEuclid + 1) * increment;
        else
            result = (x >= 0 ? qEuclid : (qEuclid + 1)) * increment;
        break;
    default:
        result = x;
        break;
    }
    return result;
}

static JSValue js_duration_toString(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSDurationData *s;
    JSDurationData d;
    DynBuf dynamicBuffer;
    JSValue options = JS_UNDEFINED;
    int precision = -1; /* -1 = auto, 0-9 = digits */
    TIRoundingMode roundingMode = ROUND_TRUNC;
    int has_smallestUnit = 0;
    TIUnit smallestUnit = TI_UNIT_INVALID;
    int64_t incrementNanoseconds = 1;
    int needsRounding = 0;
    jsInt128T totalNanoseconds, roundedNanoseconds;

    s = (JSDurationData*)context->GetOpaque2(thisValue, jsDurationClassId);
    if (!s)
        return JS_EXCEPTION;

    /* Step 3: GetOptionsObject */
    if (argumentCount >= 1 && !JS_IsUndefined(argumentValues[0])) {
        if (!JS_IsObject(argumentValues[0]))
            return context->ThrowTypeError("options must be an object");
        options = context->DupValue(argumentValues[0]);
    }

    /* Read fractionalSecondDigits */
    if (!JS_IsUndefined(options)) {
        if (tiGetFractionalSecondDigitsOption(context, options, &precision) < 0) {
            context->FreeValue(options);
            return JS_EXCEPTION;
        }
    }

    /* Read roundingMode */
    if (!JS_IsUndefined(options)) {
        if (tiGetRoundingModeOptionDefault(context, options, &roundingMode, ROUND_TRUNC) < 0) {
            context->FreeValue(options);
            return JS_EXCEPTION;
        }
    }

    /* Read smallestUnit */
    if (!JS_IsUndefined(options)) {
        TIUnit unit;
        if (tiParseUnitOption(context, options, CSTR("smallestUnit"), &unit, TI_UNIT_OPT_ALLOW_UNDEFINED, TI_UNIT_INVALID) < 0) {
            context->FreeValue(options);
            return JS_EXCEPTION;
        }
        if (unit != TI_UNIT_INVALID) {
            smallestUnit = unit;
            has_smallestUnit = 1;
        }
    }

    context->FreeValue(options);

    /* Validate smallestUnit */
    if (has_smallestUnit) {
        if (smallestUnit == TI_UNIT_INVALID) {
            return context->ThrowRangeError("invalid smallestUnit");
        }
        /* Duration toString: hour and minute are invalid */
        if (smallestUnit == TI_UNIT_HOUR || smallestUnit == TI_UNIT_MINUTE) {
            return context->ThrowRangeError("invalid smallestUnit");
        }
        /* Must be a time unit (second, ms, us, ns) */
        if (smallestUnit < TI_UNIT_SECOND || smallestUnit > TI_UNIT_NANOSECOND) {
            return context->ThrowRangeError("invalid smallestUnit");
        }
        /* smallestUnit overrides fractionalSecondDigits */
        switch (smallestUnit) {
        case TI_UNIT_SECOND: precision = 0; break;
        case TI_UNIT_MILLISECOND: precision = 3; break;
        case TI_UNIT_MICROSECOND: precision = 6; break;
        case TI_UNIT_NANOSECOND: precision = 9; break;
        default: break;
        }
    }

    /* Compute increment in nanoseconds */
    if (precision == -1) {
        incrementNanoseconds = 1;
    } else {
        static const int64_t incrementTable[10] = {
            1000000000LL, 100000000LL, 10000000LL, 1000000LL,
            100000LL, 10000LL, 1000LL, 100LL, 10LL, 1LL
        };
        incrementNanoseconds = incrementTable[precision];
    }

    /* Determine if rounding is needed */
    if (incrementNanoseconds == 1) {
        needsRounding = 0;
    } else {
        needsRounding = 1;
    }

    d = *s;
    durationRoundFieldsToFloat64(&d);
    durationBalanceSubseconds(&d);

    if (needsRounding) {
        /* Convert time components to total nanoseconds */
        {
            int64_t totalSeconds = d.hours * 3600LL + d.minutes * 60LL + d.seconds;
            totalNanoseconds = (jsInt128T)totalSeconds * 1000000000LL;
            totalNanoseconds += (jsInt128T)d.milliseconds * 1000000LL;
            totalNanoseconds += d.microseconds.int128Value * 1000LL;
            totalNanoseconds += d.nanoseconds.int128Value;
        }

        /* Round to increment */
        roundedNanoseconds = roundInt128ToIncrement(totalNanoseconds, incrementNanoseconds, roundingMode);

        /* Check maxTimeDuration */
        {
            const jsInt128T MAX_TIME_DURATION = (((jsInt128T)9007199254740992LL) * 1000000000LL) - 1;
            if (roundedNanoseconds < 0) {
                if (-roundedNanoseconds > MAX_TIME_DURATION)
                    return context->ThrowRangeError("rounded duration out of range");
            } else {
                if (roundedNanoseconds > MAX_TIME_DURATION)
                    return context->ThrowRangeError("rounded duration out of range");
            }
        }

        /* Determine roundedLargestUnit */
        TIUnit largestUnit = durationGetLargestUnit(&d);
        TIUnit roundedLargestUnit;
        if (largestUnit == TI_UNIT_YEAR || largestUnit == TI_UNIT_MONTH ||
            largestUnit == TI_UNIT_WEEK || largestUnit == TI_UNIT_DAY) {
            roundedLargestUnit = largestUnit;
        } else if (largestUnit == TI_UNIT_HOUR) {
            roundedLargestUnit = TI_UNIT_HOUR;
        } else if (largestUnit == TI_UNIT_MINUTE) {
            roundedLargestUnit = TI_UNIT_MINUTE;
        } else {
            roundedLargestUnit = TI_UNIT_SECOND;
        }

        /* Zero out time components and set nanoseconds to rounded value */
        d.hours = 0;
        d.minutes = 0;
        d.seconds = 0;
        d.milliseconds = 0;
        d.microseconds.int128Value = 0;
        d.nanoseconds.int128Value = roundedNanoseconds;

        /* Balance time components up to roundedLargestUnit */
        tiBalanceTimeDuration(&d, roundedLargestUnit);

        /* Check if result is out of range */
        if (durationIsOutOfRange(&d))
            return context->ThrowRangeError("rounded duration out of range");
    }

    /* Format using TemporalDurationToString */
    dynamicBufferInit2(&dynamicBuffer, context, (DynBufReallocFunc *)jsReallocate);
    if (dynamicBufferError(&dynamicBuffer))
        return JS_EXCEPTION;

    {
        int sign = durationSign(&d);
        int hasTime = 0;
        char timeBuffer[256];
        int timeLength = 0;

        /* Compute time part first */
        if (d.hours != 0) {
            hasTime = 1;
            timeLength += snprintf(timeBuffer + timeLength, sizeof(timeBuffer) - (size_t)timeLength,
                                 "%" PRIi64 "H", d.hours < 0 ? -d.hours : d.hours);
        }
        if (d.minutes != 0) {
            hasTime = 1;
            timeLength += snprintf(timeBuffer + timeLength, sizeof(timeBuffer) - (size_t)timeLength,
                                 "%" PRIi64 "M", d.minutes < 0 ? -d.minutes : d.minutes);
        }

        /* Determine zeroMinutesAndHigher */
        int zeroMinutesAndHigher = 0;
        TIUnit defaultLargestUnit = durationGetLargestUnit(&d);
        if (defaultLargestUnit == TI_UNIT_SECOND || defaultLargestUnit == TI_UNIT_MILLISECOND ||
            defaultLargestUnit == TI_UNIT_MICROSECOND || defaultLargestUnit == TI_UNIT_NANOSECOND) {
            zeroMinutesAndHigher = 1;
        }

        /* secondsDuration = time components from seconds down */
        jsInt128T secondsDuration = (jsInt128T)d.seconds * 1000000000LL +
                                   (jsInt128T)d.milliseconds * 1000000LL +
                                   d.microseconds.int128Value * 1000LL +
                                   d.nanoseconds.int128Value;

        if (secondsDuration != 0 || zeroMinutesAndHigher || precision != -1) {
            hasTime = 1;
            jsInt128T sec128 = secondsDuration / 1000000000LL;
            if (sec128 < 0) sec128 = -sec128;
            int64_t sec = (int64_t)sec128;

            jsInt128T subsec128 = secondsDuration % 1000000000LL;
            if (subsec128 < 0) subsec128 = -subsec128;
            int64_t subsecNanoseconds = (int64_t)subsec128;

            timeLength += snprintf(timeBuffer + timeLength, sizeof(timeBuffer) - (size_t)timeLength,
                                 "%" PRIi64, sec);

            /* FormatFractionalSeconds */
            if (precision == -1) {
                /* auto */
                if (subsecNanoseconds != 0) {
                    char frac[16];
                    snprintf(frac, sizeof(frac), "%09" PRIi64, subsecNanoseconds);
                    int fracLength = 9;
                    while (fracLength > 0 && frac[fracLength - 1] == '0')
                        fracLength--;
                    frac[fracLength] = '\0';
                    timeLength += snprintf(timeBuffer + timeLength, sizeof(timeBuffer) - (size_t)timeLength,
                                         ".%s", frac);
                }
            } else if (precision > 0) {
                char frac[16];
                snprintf(frac, sizeof(frac), "%09" PRIi64, subsecNanoseconds);
                frac[precision] = '\0';
                timeLength += snprintf(timeBuffer + timeLength, sizeof(timeBuffer) - (size_t)timeLength,
                                     ".%s", frac);
            }
            timeLength += snprintf(timeBuffer + timeLength, sizeof(timeBuffer) - (size_t)timeLength, "S");
        }

        /* Output sign and date part */
        if (sign < 0)
            dynamicBufferPutstr(&dynamicBuffer, "-");
        dynamicBufferPutstr(&dynamicBuffer, "P");

        if (d.years != 0)
            dynamicBufferPrintf(&dynamicBuffer, "%" PRIi64 "Y", d.years < 0 ? -d.years : d.years);
        if (d.months != 0)
            dynamicBufferPrintf(&dynamicBuffer, "%" PRIi64 "M", d.months < 0 ? -d.months : d.months);
        if (d.weeks != 0)
            dynamicBufferPrintf(&dynamicBuffer, "%" PRIi64 "W", d.weeks < 0 ? -d.weeks : d.weeks);
        if (d.days != 0)
            dynamicBufferPrintf(&dynamicBuffer, "%" PRIi64 "D", d.days < 0 ? -d.days : d.days);

        if (hasTime) {
            dynamicBufferPutstr(&dynamicBuffer, "T");
            dynamicBufferPutstr(&dynamicBuffer, timeBuffer);
        }
    }

    dynamicBufferPutc(&dynamicBuffer, '\0');
    if (dynamicBufferError(&dynamicBuffer)) {
        dynamicBufferFree(&dynamicBuffer);
        return context->ThrowOutOfMemory();
    }
    {
        JSValue returnValue = context->NewString(CString::FromNul((const char *)dynamicBuffer.buffer, dynamicBuffer.size));
        dynamicBufferFree(&dynamicBuffer);
        return returnValue;
    }
}
static JSValue js_duration_toJSON(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    return js_duration_toString(context, thisValue, 0, NULL);
}

static JSValue js_duration_toLocaleString(JSContext *context, JSValueConst thisValue,
                                           int argumentCount, JSValueConst *argumentValues)
{
    JSDurationData *s;
    JSValue dfConstructor, dfObject, result;
    JSValue arguments[2];
    int i;

    s = (JSDurationData*)context->GetOpaque2(thisValue, jsDurationClassId);
    if (!s)
        return JS_EXCEPTION;

    dfConstructor = context->GetContextValue(JS_INTL_CTOR_DURATIONFORMAT);

    for (i = 0; i < argumentCount && i < 2; i++)
        arguments[i] = argumentValues[i];
    for (; i < 2; i++)
        arguments[i] = JS_UNDEFINED;

    dfObject = context->CallConstructor(dfConstructor, argumentCount, arguments);
    context->FreeValue(dfConstructor);
    if (JS_IsException(dfObject))
        return JS_EXCEPTION;

    {
        JSValue formatFunction = context->GetPropertyStr(dfObject, CSTR("format"));
        if (JS_IsException(formatFunction)) {
            context->FreeValue(formatFunction);
            context->FreeValue(dfObject);
            return JS_EXCEPTION;
        }
        JSValue dur = context->DupValue(thisValue);
        result = context->Call(formatFunction, dfObject, 1, &dur);
        context->FreeValue(formatFunction);
        context->FreeValue(dur);
    }
    context->FreeValue(dfObject);
    return result;
}

static int64_t durationUnitToNanoseconds(TIUnit unit)
{
    switch (unit) {
    case TI_UNIT_DAY: return 86400000000000LL;
    case TI_UNIT_HOUR: return 3600000000000LL;
    case TI_UNIT_MINUTE: return 60000000000LL;
    case TI_UNIT_SECOND: return 1000000000LL;
    case TI_UNIT_MILLISECOND: return 1000000LL;
    case TI_UNIT_MICROSECOND: return 1000LL;
    case TI_UNIT_NANOSECOND: return 1LL;
    default: return 0;
    }
}

static JSValue jsDurationRound(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSDurationData *s;
    JSValue options, relativeTo_val = JS_UNDEFINED;
    const char *smallestUnit = NULL;
    TIRoundingMode mode = ROUND_HALF_EXPAND;
    int64_t roundingIncrement = 1;
    TIUnit unit = TI_UNIT_INVALID;
    jsInt128T totalNanoseconds, roundedNanoseconds, unitNanoseconds, incrementNanoseconds, dayTimeNanoseconds;
    int64_t timeNanoseconds;
    JSDurationData result = {0};
    int has_relativeTo = 0;
    TIUnit largestUnit = TI_UNIT_INVALID;

    s = (JSDurationData*)context->GetOpaque2(thisValue, jsDurationClassId);
    if (!s)
        return JS_EXCEPTION;

    if (JS_IsUndefined(argumentValues[0]))
        return context->ThrowTypeError("roundTo is required");

    if (JS_IsString(argumentValues[0])) {
        /* If argument is a string, use it as smallestUnit */
        size_t suLength;
        smallestUnit = context->ToCStringLen(&suLength, argumentValues[0]);
        if (!smallestUnit)
            return JS_EXCEPTION;
        options = context->NewObjectProto(JS_NULL);
        if (JS_IsException(options)) {
            context->FreeCString(smallestUnit);
            return JS_EXCEPTION;
        }
        {
            JSValue suString = context->NewStringLen(smallestUnit, suLength);
            context->FreeCString(smallestUnit);
            if (JS_IsException(suString)) {
                context->FreeValue(options);
                return JS_EXCEPTION;
            }
            if (context->SetPropertyStr(options, CSTR("smallestUnit"), suString) < 0) {
                context->FreeValue(options);
                return JS_EXCEPTION;
            }
        }
    } else if (JS_IsObject(argumentValues[0])) {
        options = context->ToObject(argumentValues[0]);
        if (JS_IsException(options))
            return JS_EXCEPTION;
    } else {
        return context->ThrowTypeError("roundTo must be a string or object");
    }

    {
        int hasSmallestUnit = 0, hasLargestUnit = 0;
        if (tiParseUnitOption(context, options, CSTR("largestUnit"), &largestUnit, TI_UNIT_OPT_ALLOW_UNDEFINED | TI_UNIT_OPT_ALLOW_AUTO, TI_UNIT_INVALID) < 0) {
            context->FreeValue(options);
            context->FreeValue(relativeTo_val);
            return JS_EXCEPTION;
        }
        hasLargestUnit = (largestUnit != TI_UNIT_INVALID);

        /* Read and validate relativeTo */
        {
            JSValue runtime = context->GetPropertyStr(options, CSTR("relativeTo"));
            if (JS_IsException(runtime)) {
                context->FreeValue(options);
                context->FreeValue(relativeTo_val);
                return JS_EXCEPTION;
            }
            if (!JS_IsUndefined(runtime)) {
                has_relativeTo = 1;
                if (JS_IsString(runtime)) {
                    const char *rt_str = context->ToCString(runtime);
                    if (!rt_str) {
                        context->FreeValue(runtime);
                        context->FreeValue(options);
                        context->FreeValue(relativeTo_val);
                        return JS_EXCEPTION;
                    }
                    if (tiIsMinusZeroYear(rt_str)) {
                        context->FreeCString(rt_str);
                        context->FreeValue(runtime);
                        context->FreeValue(options);
                        context->FreeValue(relativeTo_val);
                        return context->ThrowRangeError("minus zero year is not allowed");
                    }
                    context->FreeValue(runtime);
                    runtime = tiToTemporalRelativeToString(context, rt_str);
                    context->FreeCString(rt_str);
                    if (JS_IsException(runtime)) {
                        context->FreeValue(options);
                        context->FreeValue(relativeTo_val);
                        return JS_EXCEPTION;
                    }
                    relativeTo_val = runtime;
                } else if (JS_IsObject(runtime)) {
                    JSPlainDateTimeData *pdt = (JSPlainDateTimeData*)JS_GetOpaque(runtime, jsPlaindatetimeClassId);
                    if (pdt && (pdt->calendar == CAL_ISO8601 || pdt->calendar == CAL_GREGORY)) {
                        JSValue plainDate = jsCreatePlaindate(context, pdt->year, pdt->month, pdt->day);
                        context->FreeValue(runtime);
                        runtime = plainDate;
                        if (JS_IsException(runtime)) {
                            context->FreeValue(options);
                            context->FreeValue(relativeTo_val);
                            return JS_EXCEPTION;
                        }
                    }
                    if (!JS_GetOpaque(runtime, jsZoneddatetimeClassId) &&
                        !JS_GetOpaque(runtime, jsPlaindateClassId) &&
                        !JS_GetOpaque(runtime, jsPlaindatetimeClassId)) {
                        JSValue converted = tiConvertRelativeToPropertyBag(context, runtime);
                        context->FreeValue(runtime);
                        runtime = converted;
                        if (JS_IsException(runtime)) {
                            context->FreeValue(options);
                            context->FreeValue(relativeTo_val);
                            return JS_EXCEPTION;
                        }
                    }
                    relativeTo_val = runtime;
                } else {
                    context->FreeValue(runtime);
                    context->FreeValue(options);
                    context->FreeValue(relativeTo_val);
                    return context->ThrowTypeError("invalid relativeTo");
                }
            } else {
                context->FreeValue(runtime);
            }
        }

        if (tiGetRoundingIncrementOption(context, options, &roundingIncrement) < 0) {
            context->FreeValue(options);
            context->FreeValue(relativeTo_val);
            return JS_EXCEPTION;
        }

        /* Read roundingMode */
        if (tiGetRoundingModeOption(context, options, &mode) < 0) {
            context->FreeValue(options);
            context->FreeValue(relativeTo_val);
            return JS_EXCEPTION;
        }

        if (tiParseUnitOption(context, options, CSTR("smallestUnit"), &unit, TI_UNIT_OPT_ALLOW_UNDEFINED, TI_UNIT_INVALID) < 0) {
            context->FreeValue(options);
            context->FreeValue(relativeTo_val);
            return JS_EXCEPTION;
        }
        if (unit != TI_UNIT_INVALID)
            hasSmallestUnit = 1;

        if (!hasSmallestUnit && !hasLargestUnit) {
            context->FreeValue(options);
            context->FreeValue(relativeTo_val);
            return context->ThrowRangeError("smallestUnit or largestUnit is required");
        }
        if (!hasSmallestUnit) {
            unit = TI_UNIT_NANOSECOND;
        }
    }

    context->FreeValue(options);

    /* Compute existing largest unit and default largestUnit if not provided */
    {
        TIUnit existingLargestUnit = durationGetLargestUnit(s);
        if (largestUnit == TI_UNIT_INVALID || largestUnit == TI_UNIT_AUTO) {
            largestUnit = (existingLargestUnit < unit) ? existingLargestUnit : unit;
        }
        if (!has_relativeTo) {
            if (existingLargestUnit <= TI_UNIT_WEEK || largestUnit <= TI_UNIT_WEEK) {
                context->FreeValue(relativeTo_val);
                return context->ThrowRangeError("a starting point is required for durations with calendar units");
            }
        }
    }
    /* Validate largestUnit >= smallestUnit (smallestUnit must not be larger than largestUnit) */
    if (unit < largestUnit) {
        context->FreeValue(relativeTo_val);
        return context->ThrowRangeError("smallestUnit must not be larger than largestUnit");
    }
    /* Validate roundingIncrement */
    {
        int64_t maximum = 0;
        if (unit == TI_UNIT_HOUR) {
            maximum = 24;
        } else if (unit == TI_UNIT_MINUTE || unit == TI_UNIT_SECOND) {
            maximum = 60;
        } else if (unit == TI_UNIT_MILLISECOND || unit == TI_UNIT_MICROSECOND || unit == TI_UNIT_NANOSECOND) {
            maximum = 1000;
        }
        if (maximum > 0 && (roundingIncrement >= maximum || maximum % roundingIncrement != 0)) {
            context->FreeValue(relativeTo_val);
            return context->ThrowRangeError("invalid roundingIncrement");
        }
        /* Calendar units with roundingIncrement > 1 require largestUnit == smallestUnit */
        if (roundingIncrement > 1 && unit <= TI_UNIT_DAY && unit != largestUnit) {
            context->FreeValue(relativeTo_val);
            return context->ThrowRangeError("invalid roundingIncrement");
        }
    }

    {
        int useIsoRounding = 0;
        int has_timeZone = 0;
        int hasCalendarUnits = durationHasCalendarUnits(s) || s->days != 0;
        int isCalendarUnit = (largestUnit >= TI_UNIT_YEAR && largestUnit <= TI_UNIT_DAY);
        int relativeYear = 0, relativeMonth = 0, relativeDay = 0;
        int relativeHour = 0, relativeMinute = 0, relativeSecond = 0;
        int relativeMilliseconds = 0, relativeMicroseconds = 0, relativeNanoseconds = 0;

        if (JS_IsObject(relativeTo_val)) {
            JSPlainDateData *pd = (JSPlainDateData*)JS_GetOpaque(relativeTo_val, jsPlaindateClassId);
            if (pd && (pd->calendar == CAL_ISO8601 || pd->calendar == CAL_GREGORY)) {
                relativeYear = pd->year;
                relativeMonth = pd->month;
                relativeDay = pd->day;
                useIsoRounding = 1;
            } else {
                JSPlainDateTimeData *pdt = (JSPlainDateTimeData*)JS_GetOpaque(relativeTo_val, jsPlaindatetimeClassId);
                if (pdt && (pdt->calendar == CAL_ISO8601 || pdt->calendar == CAL_GREGORY)) {
                    relativeYear = pdt->year;
                    relativeMonth = pdt->month;
                    relativeDay = pdt->day;
                    relativeHour = pdt->hour;
                    relativeMinute = pdt->minute;
                    relativeSecond = pdt->second;
                    relativeMilliseconds = pdt->millisecond;
                    relativeMicroseconds = pdt->microsecond;
                    relativeNanoseconds = pdt->nanosecond;
                    useIsoRounding = 1;
                } else {
                    JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(relativeTo_val, jsZoneddatetimeClassId);
                    if (zdt && (zdt->calendar == CAL_ISO8601 || zdt->calendar == CAL_GREGORY)) {
                        int64_t offset_sec = 0;
                        int timeZoneId = tiTimeZoneFindId(zdt->timeZone);
                        if (timeZoneId >= 0) {
                            offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, zdt->ts.secs);
                        } else {
                            int64_t offsetNanoseconds = 0;
                            int returnValue = tiParseTemporalTimezoneString(zdt->timeZone, &offsetNanoseconds);
                            if (returnValue >= 0)
                                offset_sec = offsetNanoseconds / 1000000000LL;
                        }
                        int64_t localSecond = zdt->ts.secs + offset_sec;
                        int localNanosecond = (int)zdt->ts.nsecs;
                        if (localNanosecond >= 1000000000) {
                            localSecond += 1;
                            localNanosecond -= 1000000000;
                        } else if (localNanosecond < 0) {
                            localSecond -= 1;
                            localNanosecond += 1000000000;
                        }
                        {
                            int64_t year64;
                            tiEpochSecondToDate(localSecond, &year64, &relativeMonth, &relativeDay, &relativeHour, &relativeMinute, &relativeSecond);
                            relativeYear = (int)year64;
                        }
                        relativeMilliseconds = localNanosecond / 1000000;
                        relativeMicroseconds = (localNanosecond / 1000) % 1000;
                        relativeNanoseconds = localNanosecond % 1000;
                        useIsoRounding = 1;
                        has_timeZone = 1;
                    }
                }
            }
        }

        if (useIsoRounding) {
            /* Zero duration with ISO relativeTo: return zero immediately.
               This matches the spec's early return in
               DifferencePlainDateTimeWithRounding/DifferencePlainDateTimeWithTotal.
               For ZonedDateTime, NudgeToZonedTime always runs and may throw
               when the next day boundary is out of range. */
            if (s->years == 0 && s->months == 0 && s->weeks == 0 && s->days == 0 &&
                s->hours == 0 && s->minutes == 0 && s->seconds == 0 &&
                s->milliseconds == 0 && s->microseconds.int128Value == 0 && s->nanoseconds.int128Value == 0) {
                /* Only check day boundary for ZonedDateTime when RoundRelativeDuration
                   would be called (largestUnit is date and smallestUnit is not the
                   default nanosecond/1 early-return case). */
                if (has_timeZone && isCalendarUnit && (unit != TI_UNIT_NANOSECOND || roundingIncrement != 1)) {
                    JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(relativeTo_val, jsZoneddatetimeClassId);
                    if (zdt && !tiZoneddatetimeDayBoundaryInRange(zdt, 1)) {
                        context->FreeValue(relativeTo_val);
                        return context->ThrowRangeError("relativeTo outside valid instant range");
                    }
                }
                context->FreeValue(relativeTo_val);
                return jsCreateDuration(context, s);
            }

            /* ZonedDateTime-specific path for ISO-like calendars */
            if (has_timeZone) {
                JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(relativeTo_val, jsZoneddatetimeClassId);
                if (zdt) {
                    JSTimeSpec origin = zdt->ts;
                    JSTimeSpec target;
                    JSDurationData addDirect = *s;
                    if (tiZoneddatetimeAddDurationIso(zdt->timeZone, zdt->calendar, origin, &addDirect, 1, &target) < 0) {
                        context->FreeValue(relativeTo_val);
                        return context->ThrowRangeError("round result outside valid range");
                    }

                    TIUnit effectiveLargest = largestUnit;
                    if (effectiveLargest == TI_UNIT_INVALID) {
                        if (s->years != 0) effectiveLargest = TI_UNIT_YEAR;
                        else if (s->months != 0) effectiveLargest = TI_UNIT_MONTH;
                        else if (s->weeks != 0) effectiveLargest = TI_UNIT_WEEK;
                        else if (s->days != 0) effectiveLargest = TI_UNIT_DAY;
                        else if (s->hours != 0) effectiveLargest = TI_UNIT_HOUR;
                        else if (s->minutes != 0) effectiveLargest = TI_UNIT_MINUTE;
                        else if (s->seconds != 0) effectiveLargest = TI_UNIT_SECOND;
                        else if (s->milliseconds != 0) effectiveLargest = TI_UNIT_MILLISECOND;
                        else if (s->microseconds.int128Value != 0) effectiveLargest = TI_UNIT_MICROSECOND;
                        else effectiveLargest = TI_UNIT_NANOSECOND;
                    }

                    /* No rounding requested: return exact difference */
                    if (unit == TI_UNIT_NANOSECOND && roundingIncrement == 1) {
                        if (effectiveLargest >= TI_UNIT_YEAR && effectiveLargest <= TI_UNIT_DAY) {
                            JSDurationData diff;
                            if (tiZoneddatetimeDifferenceIso(zdt->timeZone, zdt->calendar, origin, target, effectiveLargest, &diff) < 0) {
                                context->FreeValue(relativeTo_val);
                                return context->ThrowRangeError("round result outside valid range");
                            }
                            context->FreeValue(relativeTo_val);
                            return jsCreateDuration(context, &diff);
                        } else {
                            jsInt128T plainDateTimeTotalNanoseconds = tiTimespecToNanoseconds(&target)
                                              - (tiTimespecToNanoseconds(&origin));
                            JSDurationData plainDateTimeDiff;
                            durationFormatTimeNanoseconds(plainDateTimeTotalNanoseconds, effectiveLargest, &plainDateTimeDiff);
                            context->FreeValue(relativeTo_val);
                            return jsCreateDuration(context, &plainDateTimeDiff);
                        }
                    }

                    if (effectiveLargest >= TI_UNIT_YEAR && effectiveLargest <= TI_UNIT_DAY) {
                        /* Date largestUnit */
                        JSDurationData diff;
                        if (tiZoneddatetimeDifferenceIso(zdt->timeZone, zdt->calendar, origin, target, effectiveLargest, &diff) < 0) {
                            context->FreeValue(relativeTo_val);
                            return context->ThrowRangeError("round result outside valid range");
                        }
                        if (unit >= TI_UNIT_YEAR && unit <= TI_UNIT_DAY) {
                            /* Calendar unit rounding using NudgeToCalendarUnit */
                            double total;
                            if (durationTotalNudge(zdt->timeZone, zdt->calendar, origin, target, &diff, unit, &total) < 0) {
                                context->FreeValue(relativeTo_val);
                                return context->ThrowRangeError("round result outside valid range");
                            }
                            double q = total / (double)roundingIncrement;
                            double roundedQ;
                            switch (mode) {
                            case ROUND_CEIL: roundedQ = ceil(q); break;
                            case ROUND_FLOOR: roundedQ = floor(q); break;
                            case ROUND_EXPAND: roundedQ = (q >= 0) ? ceil(q) : floor(q); break;
                            case ROUND_TRUNC: roundedQ = (q >= 0) ? floor(q) : ceil(q); break;
                            case ROUND_HALF_CEIL: roundedQ = floor(q + 0.5); break;
                            case ROUND_HALF_FLOOR: roundedQ = ceil(q - 0.5); break;
                            case ROUND_HALF_TRUNC: roundedQ = (q >= 0) ? ceil(q - 0.5) : floor(q + 0.5); break;
                            case ROUND_HALF_EXPAND: default: roundedQ = (q >= 0) ? floor(q + 0.5) : ceil(q - 0.5); break;
                            }
                            int roundedUnits = (int)(roundedQ * (double)roundingIncrement);
                            JSDurationData newDirect = diff;
                            switch (unit) {
                            case TI_UNIT_YEAR:
                                newDirect.years = roundedUnits;
                                newDirect.months = 0;
                                newDirect.weeks = 0;
                                newDirect.days = 0;
                                break;
                            case TI_UNIT_MONTH:
                                newDirect.months = roundedUnits;
                                newDirect.weeks = 0;
                                newDirect.days = 0;
                                break;
                            case TI_UNIT_WEEK:
                                newDirect.weeks = roundedUnits;
                                newDirect.days = 0;
                                break;
                            case TI_UNIT_DAY:
                                newDirect.days = roundedUnits;
                                break;
                            default:
                                break;
                            }
                            newDirect.hours = 0;
                            newDirect.minutes = 0;
                            newDirect.seconds = 0;
                            newDirect.milliseconds = 0;
                            newDirect.microseconds.int128Value = 0;
                            newDirect.nanoseconds.int128Value = 0;
                            context->FreeValue(relativeTo_val);
                            return jsCreateDuration(context, &newDirect);
                        } else {
                            /* Time unit rounding using NudgeToZonedTime */
                            JSDurationData zonedDateTimeTimeDiff;
                            if (tiZoneddatetimeDifferenceIso(zdt->timeZone, zdt->calendar, origin, target, effectiveLargest, &zonedDateTimeTimeDiff) < 0) {
                                context->FreeValue(relativeTo_val);
                                return context->ThrowRangeError("round result outside valid range");
                            }
                            {
                                int64_t totalSeconds = zonedDateTimeTimeDiff.hours * 3600LL + zonedDateTimeTimeDiff.minutes * 60LL + zonedDateTimeTimeDiff.seconds;
                                timeNanoseconds = totalSeconds * 1000000000LL
                                        + diff.milliseconds * 1000000LL
                                        + (int64_t)diff.microseconds.int128Value * 1000LL
                                        + (int64_t)diff.nanoseconds.int128Value;
                            }
                            if (timeNanoseconds == 0) {
                                context->FreeValue(relativeTo_val);
                                return jsCreateDuration(context, &diff);
                            }
                            int sign = durationSign(&diff);
                            if (sign == 0) sign = 1;
                            /* Get origin local time */
                            int timeZoneId = tiTimeZoneFindId(zdt->timeZone);
                            int64_t originLocalSecond;
                            if (timeZoneId >= 0) {
                                int offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, origin.secs);
                                originLocalSecond = origin.secs + offset_sec;
                            } else {
                                int64_t offsetNanoseconds = 0;
                                tiParseTemporalTimezoneString(zdt->timeZone, &offsetNanoseconds);
                                originLocalSecond = origin.secs + offsetNanoseconds / 1000000000LL;
                            }
                            int64_t originY64;
                            int originM, originDirect, originH, originMinimum, originSecond;
                            tiEpochSecondToDate(originLocalSecond, &originY64, &originM, &originDirect, &originH, &originMinimum, &originSecond);
                            /* startDate = originLocalDate + diff.date */
                            int startY, startM, startDirect;
                            tiIsoCalendarDateAdd((int)originY64, originM, originDirect,
                                                     diff.years, diff.months, diff.weeks, diff.days,
                                                     &startY, &startM, &startDirect);
                            int64_t startDays = plainDateTimeToOrdinalDays(startY, startM, startDirect);
                            int64_t endDays = startDays + sign;
                            int64_t startLocalSecond = (startDays - 719162) * 86400LL
                                                    + originH * 3600LL + originMinimum * 60LL + originSecond;
                            int64_t endLocalSecond = (endDays - 719162) * 86400LL
                                                  + originH * 3600LL + originMinimum * 60LL + originSecond;
                            int64_t startEpochSecond, endEpochSecond;
                            if (timeZoneId >= 0) {
                                int offset_sec;
                                tiTimeZoneLocalToUtc(timeZoneId, startLocalSecond, 2, &startEpochSecond, &offset_sec);
                                tiTimeZoneLocalToUtc(timeZoneId, endLocalSecond, 2, &endEpochSecond, &offset_sec);
                            } else {
                                int64_t offsetNanoseconds = 0;
                                tiParseTemporalTimezoneString(zdt->timeZone, &offsetNanoseconds);
                                int64_t offset_sec = offsetNanoseconds / 1000000000LL;
                                startEpochSecond = startLocalSecond - offset_sec;
                                endEpochSecond = endLocalSecond - offset_sec;
                            }
                            int64_t daySpan = (endEpochSecond - startEpochSecond) * 1000000000LL;
                            jsInt128T roundUnitNanoseconds = durationUnitToNanoseconds(unit);
                            jsInt128T roundIncrementNanoseconds = roundUnitNanoseconds * roundingIncrement;
                            jsInt128T roundedTimeNanoseconds = tiRoundToIncrement128(timeNanoseconds, roundIncrementNanoseconds, mode);
                            jsInt128T beyondDaySpan = roundedTimeNanoseconds - daySpan;
                            int beyondSign = (beyondDaySpan < 0) ? -1 : (beyondDaySpan > 0) ? 1 : 0;
                            int didRoundBeyondDay = (beyondSign != -sign);
                            JSDurationData roundResult = diff;
                            if (didRoundBeyondDay) {
                                jsInt128T remainderNanoseconds = tiRoundToIncrement128(beyondDaySpan, roundIncrementNanoseconds, mode);
                                roundResult.days += sign;
                                int rsign = (remainderNanoseconds < 0) ? -1 : 1;
                                int64_t absNanoseconds = (int64_t)(remainderNanoseconds >= 0 ? remainderNanoseconds : -remainderNanoseconds);
                                int64_t totalSeconds = absNanoseconds / 1000000000LL;
                                int64_t ns = absNanoseconds % 1000000000LL;
                                int64_t totalMinutes = totalSeconds / 60;
                                int64_t seconds = totalSeconds % 60;
                                int64_t totalHours = totalMinutes / 60;
                                int64_t minutes = totalMinutes % 60;
                                int64_t hours = totalHours;
                                roundResult.hours = rsign * hours;
                                roundResult.minutes = rsign * minutes;
                                roundResult.seconds = rsign * seconds;
                                roundResult.milliseconds = rsign * (ns / 1000000LL);
                                ns %= 1000000LL;
                                roundResult.microseconds.int128Value = rsign * (ns / 1000LL);
                                roundResult.nanoseconds.int128Value = rsign * (ns % 1000LL);
                            } else {
                                int rsign = (roundedTimeNanoseconds < 0) ? -1 : 1;
                                int64_t absNanoseconds = (int64_t)(roundedTimeNanoseconds >= 0 ? roundedTimeNanoseconds : -roundedTimeNanoseconds);
                                int64_t totalSeconds = absNanoseconds / 1000000000LL;
                                int64_t ns = absNanoseconds % 1000000000LL;
                                int64_t totalMinutes = totalSeconds / 60;
                                int64_t seconds = totalSeconds % 60;
                                int64_t totalHours = totalMinutes / 60;
                                int64_t minutes = totalMinutes % 60;
                                int64_t hours = totalHours;
                                roundResult.hours = rsign * hours;
                                roundResult.minutes = rsign * minutes;
                                roundResult.seconds = rsign * seconds;
                                roundResult.milliseconds = rsign * (ns / 1000000LL);
                                ns %= 1000000LL;
                                roundResult.microseconds.int128Value = rsign * (ns / 1000LL);
                                roundResult.nanoseconds.int128Value = rsign * (ns % 1000LL);
                            }
                            context->FreeValue(relativeTo_val);
                            return jsCreateDuration(context, &roundResult);
                        }
                    } else {
                        /* Time largestUnit: use DifferenceInstant-style rounding */
                        jsInt128T instructionTotalNanoseconds = tiTimespecToNanoseconds(&target)
                                          - (tiTimespecToNanoseconds(&origin));
                        jsInt128T instructionUnitNanoseconds = durationUnitToNanoseconds(unit);
                        jsInt128T instructionIncrementNanoseconds = instructionUnitNanoseconds * roundingIncrement;
                        jsInt128T instructionRoundedNanoseconds = tiRoundToIncrement128(instructionTotalNanoseconds, instructionIncrementNanoseconds, mode);
                        JSDurationData instructionDiff;
                        durationFormatTimeNanoseconds(instructionRoundedNanoseconds, effectiveLargest, &instructionDiff);
                        context->FreeValue(relativeTo_val);
                        return jsCreateDuration(context, &instructionDiff);
                    }
                }
            }

            if (hasCalendarUnits || isCalendarUnit) {
                /* Calendar unit rounding with ISO relativeTo.
                   Compute diff = (relativeTo + duration) - relativeTo,
                   then round diff using RoundRelativeDuration. */
                int ty, tm, td, th, tmin, ts, tms, tus, tns;
                jsInt128T microsecondsValue = s->microseconds.int128Value;
                jsInt128T nanosecondsValue = s->nanoseconds.int128Value;
                if (tiIsoDatetimeAddDuration(
                    relativeYear, relativeMonth, relativeDay, relativeHour, relativeMinute, relativeSecond, relativeMilliseconds, relativeMicroseconds, relativeNanoseconds,
                    s->years, s->months, s->weeks, s->days,
                    s->hours, s->minutes, s->seconds, s->milliseconds, microsecondsValue, nanosecondsValue,
                    &ty, &tm, &td, &th, &tmin, &ts, &tms, &tus, &tns) < 0) {
                    context->FreeValue(relativeTo_val);
                    return context->ThrowRangeError("rounded date outside valid ISO range");
                }
                if (!tiIsDateWithinIsoLimits(ty, tm, td)) {
                    context->FreeValue(relativeTo_val);
                    return context->ThrowRangeError("rounded date outside valid ISO range");
                }
                if (!has_timeZone) {
                    if (!plainDateTimeIsWithinLimits(relativeYear, relativeMonth, relativeDay, relativeHour, relativeMinute, relativeSecond, relativeMilliseconds, relativeMicroseconds, relativeNanoseconds) ||
                        !plainDateTimeIsWithinLimits(ty, tm, td, th, tmin, ts, tms, tus, tns)) {
                        context->FreeValue(relativeTo_val);
                        return context->ThrowRangeError("relativeTo outside valid ISO range");
                    }
                }

                JSDurationData diff;
                memset(&diff, 0, sizeof(diff));
                if (tiIsoDatetimeDifference(
                        relativeYear, relativeMonth, relativeDay, relativeHour, relativeMinute, relativeSecond, relativeMilliseconds, relativeMicroseconds, relativeNanoseconds,
                        ty, tm, td, th, tmin, ts, tms, tus, tns,
                        largestUnit,
                        &diff) < 0) {
                    context->FreeValue(relativeTo_val);
                    return JS_EXCEPTION;
                }

                JSDurationData out;
                memset(&out, 0, sizeof(out));
                if (tiRoundRelativeDurationIso(context,
                                                    relativeYear, relativeMonth, relativeDay,
                                                    relativeHour, relativeMinute, relativeSecond, relativeMilliseconds, relativeMicroseconds, relativeNanoseconds,
                                                    &diff, largestUnit, unit,
                                                    roundingIncrement, mode,
                                                    has_timeZone, &out) < 0) {
                    context->FreeValue(relativeTo_val);
                    return JS_EXCEPTION;
                }
                memset(&result, 0, sizeof(result));
                result.years = out.years;
                result.months = out.months;
                result.weeks = out.weeks;
                result.days = out.days;
                result.hours = out.hours;
                result.minutes = out.minutes;
                result.seconds = out.seconds;
                result.milliseconds = out.milliseconds;
                result.microseconds.int128Value = out.microseconds.int128Value;
                result.nanoseconds.int128Value = out.nanoseconds.int128Value;
            } else {
                if (!has_timeZone) {
                    int ty, tm, td, th, tmin, ts, tms, tus, tns;
                    if (tiIsoDatetimeAddDuration(
                        relativeYear, relativeMonth, relativeDay, relativeHour, relativeMinute, relativeSecond, relativeMilliseconds, relativeMicroseconds, relativeNanoseconds,
                        0, 0, 0, 0,
                        s->hours, s->minutes, s->seconds, s->milliseconds,
                        s->microseconds.int128Value, s->nanoseconds.int128Value,
                        &ty, &tm, &td, &th, &tmin, &ts, &tms, &tus, &tns) < 0) {
                        context->FreeValue(relativeTo_val);
                        return context->ThrowRangeError("relativeTo outside valid ISO range");
                    }
                    if (!plainDateTimeIsWithinLimits(relativeYear, relativeMonth, relativeDay, relativeHour, relativeMinute, relativeSecond, relativeMilliseconds, relativeMicroseconds, relativeNanoseconds) ||
                        !plainDateTimeIsWithinLimits(ty, tm, td, th, tmin, ts, tms, tus, tns)) {
                        context->FreeValue(relativeTo_val);
                        return context->ThrowRangeError("relativeTo outside valid ISO range");
                    }
                } else {
                    JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(relativeTo_val, jsZoneddatetimeClassId);
                    if (zdt) {
                        jsInt128T zonedDateTimeEpochNanoseconds = tiTimespecToNanoseconds(&zdt->ts);
                        {
                            int64_t totalSeconds = s->days * 86400LL +
                                                    s->hours * 3600LL +
                                                    s->minutes * 60LL +
                                                    s->seconds;
                            jsInt128T durationNanoseconds = (jsInt128T)totalSeconds * 1000000000LL +
                                                   (jsInt128T)s->milliseconds * 1000000LL +
                                                   s->microseconds.int128Value * 1000LL +
                                                   s->nanoseconds.int128Value;
                            jsInt128T targetEpochNanoseconds = zonedDateTimeEpochNanoseconds + durationNanoseconds;
                            jsInt128T limit = (jsInt128T)INSTANT_MAX_SECS * 1000000000LL;
                            if (targetEpochNanoseconds < -limit || targetEpochNanoseconds > limit) {
                            context->FreeValue(relativeTo_val);
                                context->FreeValue(relativeTo_val);
                                return context->ThrowRangeError("relativeTo outside valid instant range");
                            }
                        }
                    }
                }
                /* Time unit rounding with ISO relativeTo.
                   Place the rounded value in the smallestUnit field only,
                   preserving the original calendar fields (years/months/weeks)
                   and extracting days only when largestUnit is a date unit. */
                {
                    int64_t totalSeconds = s->days * 86400LL +
                                            s->hours * 3600LL +
                                            s->minutes * 60LL +
                                            s->seconds;
                    dayTimeNanoseconds = (jsInt128T)totalSeconds * 1000000000LL;
                    dayTimeNanoseconds += (jsInt128T)s->milliseconds * 1000000LL;
                    dayTimeNanoseconds += s->microseconds.int128Value * 1000LL;
                    dayTimeNanoseconds += s->nanoseconds.int128Value;
                }

                jsInt128T plainUnitNanoseconds;
                switch (unit) {
                case TI_UNIT_DAY: plainUnitNanoseconds = 86400000000000LL; break;
                case TI_UNIT_HOUR: plainUnitNanoseconds = 3600000000000LL; break;
                case TI_UNIT_MINUTE: plainUnitNanoseconds = 60000000000LL; break;
                case TI_UNIT_SECOND: plainUnitNanoseconds = 1000000000LL; break;
                case TI_UNIT_MILLISECOND: plainUnitNanoseconds = 1000000LL; break;
                case TI_UNIT_MICROSECOND: plainUnitNanoseconds = 1000LL; break;
                case TI_UNIT_NANOSECOND: plainUnitNanoseconds = 1LL; break;
                default: plainUnitNanoseconds = 1LL; break;
                }

                jsInt128T plainRoundedNanoseconds = tiRoundToIncrement128(dayTimeNanoseconds, plainUnitNanoseconds * roundingIncrement, mode);

                int64_t extraDays = 0;
                jsInt128T remainderNanoseconds = plainRoundedNanoseconds;
                if (largestUnit <= TI_UNIT_DAY) {
                    extraDays = (int64_t)(plainRoundedNanoseconds / 86400000000000LL);
                    remainderNanoseconds = plainRoundedNanoseconds % 86400000000000LL;
                }

                memset(&result, 0, sizeof(result));
                result.years = s->years;
                result.months = s->months;
                result.weeks = s->weeks;
                if (largestUnit <= TI_UNIT_DAY) {
                    result.days = extraDays;
                } else {
                    result.days = s->days;
                }

                {
                    int sign = (remainderNanoseconds < 0) ? -1 : 1;
                    jsInt128T absNanoseconds = remainderNanoseconds >= 0 ? remainderNanoseconds : -remainderNanoseconds;
                    int64_t sec = (int64_t)(absNanoseconds / 1000000000LL);
                    int64_t ns = (int64_t)(absNanoseconds % 1000000000LL);
                    int64_t us = ns / 1000; ns %= 1000;
                    int64_t ms = us / 1000; us %= 1000;
                    sec += ms / 1000; ms %= 1000;
                    int64_t minimum = 0, hr = 0;

                    switch (largestUnit) {
                    case TI_UNIT_NANOSECOND:
                        ns = sec * 1000000000LL + ns;
                        sec = 0;
                        ms = 0;
                        us = 0;
                        break;
                    case TI_UNIT_MICROSECOND:
                        us = sec * 1000000LL + us;
                        sec = 0;
                        ms = 0;
                        ns = 0;
                        break;
                    case TI_UNIT_MILLISECOND:
                        ms = sec * 1000LL + ms;
                        sec = 0;
                        us = 0;
                        ns = 0;
                        break;
                    case TI_UNIT_SECOND:
                        break;
                    case TI_UNIT_MINUTE:
                        minimum = sec / 60; sec %= 60;
                        break;
                    case TI_UNIT_HOUR:
                        minimum = sec / 60; sec %= 60;
                        hr = minimum / 60; minimum %= 60;
                        break;
                    default:
                        /* day/week/month/year: normalize all the way to hours */
                        minimum = sec / 60; sec %= 60;
                        hr = minimum / 60; minimum %= 60;
                        break;
                    }

                    result.hours = hr * sign;
                    result.minutes = minimum * sign;
                    result.seconds = sec * sign;
                    result.milliseconds = ms * sign;
                    result.microseconds.int128Value = (jsInt128T)(us * sign);
                    result.nanoseconds.int128Value = (jsInt128T)(ns * sign);
                }
            }
        } else if (unit >= TI_UNIT_YEAR && unit <= TI_UNIT_WEEK) {
            (void)relativeYear; (void)relativeMonth; (void)relativeDay;
            (void)relativeHour; (void)relativeMinute; (void)relativeSecond;
            (void)relativeMilliseconds; (void)relativeMicroseconds; (void)relativeNanoseconds;
            /* For date units without ISO relativeTo, approximate using total days */
            int64_t totalDays = s->years * 365LL + s->months * 30LL + s->weeks * 7LL + s->days;
            totalDays += (int64_t)(durationToTotalNanoseconds(s) / 86400000000000LL);
            if (unit == TI_UNIT_DAY) {
                unitNanoseconds = 86400000000000LL;
                incrementNanoseconds = unitNanoseconds * roundingIncrement;
                roundedNanoseconds = tiRoundToIncrement128((jsInt128T)totalDays * 86400000000000LL, incrementNanoseconds, mode);
                totalDays = (int64_t)(roundedNanoseconds / 86400000000000LL);
                result.days = totalDays;
            } else {
                /* week/month/year: just return days for now */
                result.days = totalDays;
            }
        } else {
            totalNanoseconds = durationToTotalNanoseconds(s);
            unitNanoseconds = durationUnitToNanoseconds(unit);
            if (unitNanoseconds <= 0) {
                context->FreeValue(relativeTo_val);
                return context->ThrowRangeError("invalid unit");
            }
            incrementNanoseconds = unitNanoseconds * roundingIncrement;
            roundedNanoseconds = tiRoundToIncrement128(totalNanoseconds, incrementNanoseconds, mode);
            if (durationFromTotalNanoseconds(roundedNanoseconds, largestUnit, &result) < 0) {
                context->FreeValue(relativeTo_val);
                return context->ThrowRangeError("result out of range");
            }
        }
    }

    context->FreeValue(relativeTo_val);
    durationRoundFieldsToFloat64(&result);
    if (durationIsOutOfRange(&result))
        return context->ThrowRangeError("duration out of range");
    return jsCreateDuration(context, &result);
}

static JSValue js_duration_valueOf(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    (void)argumentCount;
    (void)argumentValues;
    return context->ThrowTypeError("cannot compare Temporal.Duration with < or >");
}

static const JSCFunctionListEntry jsDurationPrototypeFunctions[] = {
    JS_CGETSET_DEF("years", js_duration_get_years, NULL),
    JS_CGETSET_DEF("months", js_duration_get_months, NULL),
    JS_CGETSET_DEF("weeks", js_duration_get_weeks, NULL),
    JS_CGETSET_DEF("days", js_duration_get_days, NULL),
    JS_CGETSET_DEF("hours", js_duration_get_hours, NULL),
    JS_CGETSET_DEF("minutes", js_duration_get_minutes, NULL),
    JS_CGETSET_DEF("seconds", js_duration_get_seconds, NULL),
    JS_CGETSET_DEF("milliseconds", js_duration_get_milliseconds, NULL),
    JS_CGETSET_DEF("microseconds", js_duration_get_microseconds, NULL),
    JS_CGETSET_DEF("nanoseconds", js_duration_get_nanoseconds, NULL),
    JS_CGETSET_DEF("blank", js_duration_get_blank, NULL),
    JS_CFUNC_DEF("negated", 0, jsDurationNegated),
    JS_CFUNC_DEF("abs", 0, jsDurationAbs),
    JS_CGETSET_DEF("sign", js_duration_get_sign, NULL),
    JS_CFUNC_DEF("with", 1, jsDurationWith),
    JS_CFUNC_DEF("add", 1, jsDurationAdd),
    JS_CFUNC_DEF("subtract", 1, jsDurationSubtract),
    JS_CFUNC_DEF("total", 1, jsDurationTotal),
    JS_CFUNC_DEF("round", 1, jsDurationRound),
    JS_CFUNC_DEF("toString", 0, js_duration_toString),
    JS_CFUNC_DEF("toJSON", 0, js_duration_toJSON),
    JS_CFUNC_DEF("toLocaleString", 0, js_duration_toLocaleString),
    JS_CFUNC_DEF("valueOf", 0, js_duration_valueOf),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Temporal.Duration", JS_PROP_CONFIGURABLE),
};

static const JSCFunctionListEntry jsDurationStaticFunctions[] = {
    JS_CFUNC_DEF("from", 1, jsDurationFrom),
    JS_CFUNC_DEF("compare", 2, jsDurationCompare),
};

int jsAddDuration(JSContext *context, JSValue temporalObject)
{
    JSValue constructor;
    
    JS_NewClassID(&jsDurationClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsDurationClassId, &jsDurationClass);
    
    constructor = context->NewCConstructor((int)jsDurationClassId, CSTR("Duration"),
                               (JSCFunction *)jsDurationConstructor, 0,
                               JS_CFUNC_constructor, 0,
                               JS_UNDEFINED,
                               jsDurationStaticFunctions, countof(jsDurationStaticFunctions),
                               jsDurationPrototypeFunctions, countof(jsDurationPrototypeFunctions),
                               JS_NEW_CTOR_NO_GLOBAL);
    if (JS_IsException(constructor))
        return -1;
    if (context->DefinePropertyValueStr(temporalObject, CSTR("Duration"), constructor,
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
        return -1;
    return 0;
}
