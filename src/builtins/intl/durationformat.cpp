/*
 * QuickJS Intl.DurationFormat implementation
 */

#include <string.h>
#include <math.h>

#include "internal.h"
#include "util/cutils.h"
#include "../temporal/temporal_private.h"
#include "intl_private.h"

typedef enum {
    DF_STYLE_LONG = 0,
    DF_STYLE_SHORT,
    DF_STYLE_NARROW,
    DF_STYLE_DIGITAL,
    DF_STYLE_NUMERIC,
    DF_STYLE_2DIGIT,
    DF_STYLE_FRACTIONAL,
    DF_STYLE_COUNT,
} DFStyle;

typedef enum {
    DF_DISPLAY_AUTO = 0,
    DF_DISPLAY_ALWAYS,
    DF_DISPLAY_COUNT,
} DFDisplay;

typedef enum {
    DF_UNIT_YEARS = 0,
    DF_UNIT_MONTHS,
    DF_UNIT_WEEKS,
    DF_UNIT_DAYS,
    DF_UNIT_HOURS,
    DF_UNIT_MINUTES,
    DF_UNIT_SECONDS,
    DF_UNIT_MILLISECONDS,
    DF_UNIT_MICROSECONDS,
    DF_UNIT_NANOSECONDS,
    DF_UNIT_COUNT,
} DFUnit;

typedef struct {
    char *locale;
    char *localeCanonical;
    int numberingSystem;
    int has_numberingSystem_option;
    int style;
    int unitStyle[DF_UNIT_COUNT];
    int unitDisplay[DF_UNIT_COUNT];
    int has_fractionalDigits;
    int fractionalDigits_val;
} JSDurationFormatData;

static JSClassID jsDurationformatClassId;

static void jsDurationformatFinalizer(JSRuntime *runtime, JSValue value)
{
    JSDurationFormatData *s = (JSDurationFormatData*)JS_GetOpaque(value, jsDurationformatClassId);
    if (s) {
        runtime->Free(s->locale);
        runtime->Free(s->localeCanonical);
        runtime->Free(s);
    }
}

static JSClassDef jsDurationformatClass = {
    "DurationFormat",
    .finalizer = jsDurationformatFinalizer,
};

#define dnIsAlpha(c) (((c) >= 'a' && (c) <= 'z') || ((c) >= 'A' && (c) <= 'Z'))
#define dnIsDigit(c) ((c) >= '0' && (c) <= '9')

static const CString dfTopStyleNames[] = {CSTR("long"), CSTR("short"), CSTR("narrow"), CSTR("digital")};
static const CString dfStyleNames[] = {CSTR("long"), CSTR("short"), CSTR("narrow"), CSTR("digital"), CSTR("numeric"), CSTR("2-digit"), CSTR("fractional")};
static const CString dfDisplayNames[] = {CSTR("auto"), CSTR("always")};

typedef struct {
    CString unit;
    CString displaySlot;
    const CString *styles;
    int numberStyles;
    int digitalBase;
    int unitIndex;
} UnitDef;

static const CString dfYsmwdStyles[] = {CSTR("long"), CSTR("short"), CSTR("narrow")};
static const CString dfHmsStyles[] = {CSTR("long"), CSTR("short"), CSTR("narrow"), CSTR("numeric"), CSTR("2-digit")};
static const CString dfMmsStyles[] = {CSTR("long"), CSTR("short"), CSTR("narrow"), CSTR("numeric")};

static const UnitDef dfUnits[] = {
    {CSTR("years"), CSTR("yearsDisplay"), dfYsmwdStyles, 3, DF_STYLE_SHORT, DF_UNIT_YEARS},
    {CSTR("months"), CSTR("monthsDisplay"), dfYsmwdStyles, 3, DF_STYLE_SHORT, DF_UNIT_MONTHS},
    {CSTR("weeks"), CSTR("weeksDisplay"), dfYsmwdStyles, 3, DF_STYLE_SHORT, DF_UNIT_WEEKS},
    {CSTR("days"), CSTR("daysDisplay"), dfYsmwdStyles, 3, DF_STYLE_SHORT, DF_UNIT_DAYS},
    {CSTR("hours"), CSTR("hoursDisplay"), dfHmsStyles, 5, DF_STYLE_NUMERIC, DF_UNIT_HOURS},
    {CSTR("minutes"), CSTR("minutesDisplay"), dfHmsStyles, 5, DF_STYLE_NUMERIC, DF_UNIT_MINUTES},
    {CSTR("seconds"), CSTR("secondsDisplay"), dfHmsStyles, 5, DF_STYLE_NUMERIC, DF_UNIT_SECONDS},
    {CSTR("milliseconds"), CSTR("millisecondsDisplay"), dfMmsStyles, 4, DF_STYLE_NUMERIC, DF_UNIT_MILLISECONDS},
    {CSTR("microseconds"), CSTR("microsecondsDisplay"), dfMmsStyles, 4, DF_STYLE_NUMERIC, DF_UNIT_MICROSECONDS},
    {CSTR("nanoseconds"), CSTR("nanosecondsDisplay"), dfMmsStyles, 4, DF_STYLE_NUMERIC, DF_UNIT_NANOSECONDS},
};

/* Note: this function checks the Unicode Locale Identifier type nonterminal
   grammar (alphanum{3,8}) per DurationFormat spec step 7. It is intentionally
   different from intl.c's is_valid_numbering_system(), which validates against
   the known list of numbering systems and rejects unknown but syntactically
   valid identifiers. */
static int isValidNumberingSystem(const char *str)
{
    int length = (int)strlen(str);
    int i;
    if (length < 3 || length > 8)
        return 0;
    for (i = 0; i < length; i++) {
        char c = str[i];
        if (!dnIsAlpha(c) && !dnIsDigit(c))
            return 0;
    }
    return 1;
}

static int isFractionalSecondUnit(int unitIndex)
{
    return unitIndex >= DF_UNIT_MILLISECONDS;
}

static int dfStyleStringToEnum(const char *str)
{
    int i;
    for (i = 0; i < DF_STYLE_COUNT; i++) {
        if (dfStyleNames[i].EqualsNul(str))
            return i;
    }
    return -1;
}

static int dfDisplayStringToEnum(const char *str)
{
    if (!strcmp(str, "auto")) return DF_DISPLAY_AUTO;
    if (!strcmp(str, "always")) return DF_DISPLAY_ALWAYS;
    return -1;
}

static int readDurationUnit(JSContext *context, JSValueConst options, const UnitDef *def,
                               int baseStyle, int prevStyle,
                               int twoDigitHours,
                               JSDurationFormatData *s)
{
    JSValue value = context->GetPropertyStr(options, def->unit);
    const char *styleCString = NULL;
    const char *displayCString = NULL;
    int styleEnum = -1;
    int displayEnum = -1;
    int displayDefault = DF_DISPLAY_ALWAYS;
    int i, found = 0;
    int returnValue = -1;

    if (JS_IsException(value))
        goto done;
    if (!JS_IsUndefined(value)) {
        styleCString = context->ToCStringNZ(value);
        context->FreeValue(value);
        if (!styleCString)
            goto done;
        for (i = 0; i < def->numberStyles; i++) {
            if (def->styles[i].EqualsNul(styleCString)) {
                found = 1;
                break;
            }
        }
        if (!found) {
            context->ThrowRangeError("invalid %.*s", (int)def->unit.length, def->unit.p);
            goto done;
        }
        styleEnum = dfStyleStringToEnum(styleCString);
    }
    /* Step 2-3: compute style and displayDefault if style is undefined */
    if (styleEnum < 0) {
        if (baseStyle >= 0 && baseStyle == DF_STYLE_DIGITAL) {
            styleEnum = def->digitalBase;
            if (def->unitIndex != DF_UNIT_HOURS && def->unitIndex != DF_UNIT_MINUTES && def->unitIndex != DF_UNIT_SECONDS)
                displayDefault = DF_DISPLAY_AUTO;
        } else if (prevStyle >= 0 && (prevStyle == DF_STYLE_FRACTIONAL ||
                                      prevStyle == DF_STYLE_NUMERIC ||
                                      prevStyle == DF_STYLE_2DIGIT)) {
            styleEnum = DF_STYLE_NUMERIC;
            if (def->unitIndex != DF_UNIT_MINUTES && def->unitIndex != DF_UNIT_SECONDS)
                displayDefault = DF_DISPLAY_AUTO;
        } else if (baseStyle >= 0) {
            styleEnum = baseStyle;
            displayDefault = DF_DISPLAY_AUTO;
        }
    }
    /* Step 4: If style is "numeric" and IsFractionalSecondUnitName(unit), set style to "fractional" */
    if (styleEnum == DF_STYLE_NUMERIC && isFractionalSecondUnit(def->unitIndex)) {
        styleEnum = DF_STYLE_FRACTIONAL;
        displayDefault = DF_DISPLAY_AUTO;
    }
    /* Step 5: GetOption(options, unitDisplay, "string", ["auto", "always"], displayDefault) */
    {
        JSValue dval = context->GetPropertyStr(options, def->displaySlot);
        if (JS_IsException(dval))
            goto done;
        if (!JS_IsUndefined(dval)) {
            displayCString = context->ToCStringNZ(dval);
            context->FreeValue(dval);
            if (!displayCString)
                goto done;
            displayEnum = dfDisplayStringToEnum(displayCString);
            if (displayEnum < 0) {
                context->ThrowRangeError("invalid %.*s", (int)def->displaySlot.length, def->displaySlot.p);
                goto done;
            }
        }
    }
    if (displayEnum < 0)
        displayEnum = displayDefault;
    /* Step 6: ValidateDurationUnitStyle */
    if (displayEnum == DF_DISPLAY_ALWAYS && styleEnum == DF_STYLE_FRACTIONAL) {
        context->ThrowRangeError("invalid %.*s", (int)def->displaySlot.length, def->displaySlot.p);
        goto done;
    }
    if (prevStyle >= 0 && prevStyle == DF_STYLE_FRACTIONAL && styleEnum != DF_STYLE_FRACTIONAL) {
        context->ThrowRangeError("style conflict for %.*s", (int)def->unit.length, def->unit.p);
        goto done;
    }
    if (prevStyle >= 0 && (prevStyle == DF_STYLE_NUMERIC || prevStyle == DF_STYLE_2DIGIT)) {
        if (styleEnum != DF_STYLE_FRACTIONAL && styleEnum != DF_STYLE_NUMERIC && styleEnum != DF_STYLE_2DIGIT) {
            context->ThrowRangeError("style conflict for %.*s", (int)def->unit.length, def->unit.p);
            goto done;
        }
    }
    /* Step 7: If unit is "hours" and twoDigitHours, set style to "2-digit" */
    if (def->unitIndex == DF_UNIT_HOURS && twoDigitHours)
        styleEnum = DF_STYLE_2DIGIT;
    /* Step 8: If unit is "minutes" or "seconds" and prevStyle is "numeric" or "2-digit", set style to "2-digit" */
    if ((def->unitIndex == DF_UNIT_MINUTES || def->unitIndex == DF_UNIT_SECONDS) &&
        prevStyle >= 0 && (prevStyle == DF_STYLE_NUMERIC || prevStyle == DF_STYLE_2DIGIT)) {
        styleEnum = DF_STYLE_2DIGIT;
    }
    s->unitStyle[def->unitIndex] = styleEnum;
    s->unitDisplay[def->unitIndex] = displayEnum;
    returnValue = 0;
 done:
    context->FreeCString(styleCString);
    context->FreeCString(displayCString);
    return returnValue;
}

static JSValue jsDurationformatConstructor(JSContext *context,
                                              JSValueConst new_target,
                                              int argumentCount, JSValueConst *argumentValues)
{
    JSDurationFormatData *s;
    JSValue object = JS_UNDEFINED;
    JSValue options = JS_UNDEFINED;

    s = (JSDurationFormatData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;

    s->locale = context->Strdup(CSTR("en-US"));
    s->numberingSystem = NS_LATN;
    s->style = DF_STYLE_SHORT;

    object = context->CreateFromConstructor(new_target, jsDurationformatClassId);
    if (JS_IsException(object))
        goto fail;

    {
        char *loc = jsIntlExtractLocale(context, argumentCount, argumentValues);
        if (!loc)
            goto fail;
        jsFree(context, s->locale);
        s->locale = loc;
    }

    /* Save canonical locale with extensions for resolvedOptions, and extract
       numberingSystem from the Unicode extension. */
    {
        char *canonical = NULL;
        if (js_canonicalizeLocaleList_first(context, argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED, &canonical) < 0)
            goto fail;
        s->localeCanonical = canonical;
        if (canonical) {
            char *nanosecondsString = jsIntlLocaleGetNumberingSystem(context, canonical);
            if (nanosecondsString) {
                int ns = jsIntlStringToNumberingSystem(nanosecondsString);
                if (ns != NS_UNKNOWN)
                    s->numberingSystem = ns;
                jsFree(context, nanosecondsString);
            }
        }
    }

    options = jsIntlGetOptionsObject(context, argumentCount > 1 ? argumentValues[1] : JS_UNDEFINED);
    if (JS_IsException(options))
        goto fail;

    /* localeMatcher */
    {
        int index = jsIntlGetStringOption(context, options, CSTR("localeMatcher"),
                                             intl_localeMatcher_names,
                                             countof(intl_localeMatcher_names),
                                             INTL_LOCALEMATCHER_BESTFIT);
        if (index < 0)
            goto failOptions;
    }
    /* numberingSystem */
    {
        JSValue v = context->GetPropertyStr(options, CSTR("numberingSystem"));
        const char *str;
        if (JS_IsException(v))
            goto failOptions;
        if (!JS_IsUndefined(v)) {
            str = context->ToCStringNZ(v);
            context->FreeValue(v);
            if (!str)
                goto failOptions;
            if (!isValidNumberingSystem(str)) {
                context->FreeCString(str);
                context->ThrowRangeError("invalid numberingSystem");
                goto failOptions;
            }
            {
                int ns = jsIntlStringToNumberingSystem(str);
                if (ns != NS_UNKNOWN) {
                    s->has_numberingSystem_option = 1;
                    s->numberingSystem = ns;
                }
            }
            context->FreeCString(str);
        }
    }
    /* style */
    {
        int index = jsIntlGetStringOption(context, options, CSTR("style"),
                                             dfTopStyleNames,
                                             countof(dfTopStyleNames),
                                             1 /* "short" */);
        if (index < 0)
            goto failOptions;
        s->style = index;
    }
    /* unit options */
    {
        int prevStyle = -1;
        int i;
        for (i = 0; i < (int)countof(dfUnits); i++) {
            const UnitDef *def = &dfUnits[i];
            if (readDurationUnit(context, options, def, s->style, prevStyle, FALSE, s) < 0)
                goto failOptions;
            prevStyle = s->unitStyle[def->unitIndex];
        }
    }
    /* fractionalDigits */
    {
        int value;
        int returnValue = jsIntlGetNumberOption(context, options, CSTR("fractionalDigits"),
                                             &value, 0, 9);
        if (returnValue < 0)
            goto failOptions;
        if (returnValue > 0) {
            s->has_fractionalDigits = 1;
            s->fractionalDigits_val = value;
        }
    }

    /* Rebuild locale with preserved Unicode extensions */
    if (s->localeCanonical) {
        int preserveNu = 0;

        if (jsIntlLocaleHasKey(s->localeCanonical, "nu")) {
            char *extensionValue = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "nu");
            if (extensionValue) {
                int extensionNanoseconds = jsIntlStringToNumberingSystem(extensionValue);
                if (!s->has_numberingSystem_option || extensionNanoseconds == s->numberingSystem)
                    preserveNu = 1;
                jsFree(context, extensionValue);
            }
        }

        if (preserveNu) {
            DynBuf db;
            jsIntlDynamicBufferInitialize(context, &db);
            dynamicBufferPutstr(&db, s->locale);
            dynamicBufferPut(&db, (uint8_t *)"-u", 2);
            {
                char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "nu");
                if (v) {
                    dynamicBufferPut(&db, (uint8_t *)"-nu-", 4);
                    dynamicBufferPutstr(&db, v);
                    jsFree(context, v);
                }
            }
            dynamicBufferPut(&db, (uint8_t *)"", 1);
            if (dynamicBufferError(&db)) {
                dynamicBufferFree(&db);
                return JS_EXCEPTION;
            }
            jsFree(context, s->locale);
            s->locale = context->Strdup(CString::FromNul((char *)db.buffer, CSTRING_MAX_LEN));
            dynamicBufferFree(&db);
        }
    }

    context->FreeValue(options);
    JS_SetOpaque(object, s);
    return object;
 failOptions:
    context->FreeValue(options);
 fail:
    jsFree(context, s->locale);
    jsFree(context, s->localeCanonical);
    jsFree(context, s);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static void dfTimespecFromMilliseconds(int64_t ms, JSTimeSpec *ts)
{
    ts->secs = ms / 1000;
    ts->nsecs = (uint32_t)(ms % 1000) * 1000000;
}

static void dfTimespecFromMicroseconds(int64_t us, JSTimeSpec *ts)
{
    ts->secs = us / 1000000;
    ts->nsecs = (uint32_t)(us % 1000000) * 1000;
}

static void dfTimespecFromNanoseconds(int64_t ns, JSTimeSpec *ts)
{
    ts->secs = ns / 1000000000;
    ts->nsecs = (uint32_t)(ns % 1000000000);
}

static void dfTimespecAdd(JSTimeSpec *ts, const JSTimeSpec *other)
{
    ts->secs += other->secs;
    ts->nsecs += other->nsecs;
    if (ts->nsecs >= 1000000000) {
        ts->secs += ts->nsecs / 1000000000;
        ts->nsecs %= 1000000000;
    }
}

static void dfTimespecMultiply(JSTimeSpec *ts, uint32_t n)
{
    uint64_t nsecsProd = (uint64_t)ts->nsecs * n;
    ts->secs = ts->secs * (int64_t)n + (int64_t)(nsecsProd / 1000000000);
    ts->nsecs = (uint32_t)(nsecsProd % 1000000000);
}

/* Decompose a finite non-negative double into a * 2^e where a is integer.
   d == 0.0 gives a = 0, e = 0.  For integers, e <= 30 for our inputs. */
static void dfDoubleToAExp(double d, uint64_t *pa, int *pe)
{
    uint64_t u, mant;
    int exp;
    if (d == 0.0) {
        *pa = 0;
        *pe = 0;
        return;
    }
    memcpy(&u, &d, sizeof(u));
    mant = u & ((1ULL << 52) - 1);
    exp = (int)((u >> 52) & 0x7FF);
    if (exp == 0) {
        *pa = mant;
        *pe = -1022 - 52;
    } else {
        *pa = mant | (1ULL << 52);
        *pe = exp - 1023 - 52;
    }
}

static void dfTimespecFromDoubleMilliseconds(double d, JSTimeSpec *ts)
{
    dfTimespecFromMilliseconds((int64_t)d, ts);
}

static void dfTimespecFromDoubleMicroseconds(double d, JSTimeSpec *ts)
{
    if (d <= (double)INT64_MAX) {
        dfTimespecFromMicroseconds((int64_t)d, ts);
    } else {
        uint64_t a;
        int e;
        dfDoubleToAExp(d, &a, &e);
        dfTimespecFromMicroseconds((int64_t)a, ts);
        dfTimespecMultiply(ts, (uint32_t)1 << e);
    }
}

static void dfTimespecFromDoubleNanoseconds(double d, JSTimeSpec *ts)
{
    if (d <= (double)INT64_MAX) {
        dfTimespecFromNanoseconds((int64_t)d, ts);
    } else {
        uint64_t a;
        int e;
        dfDoubleToAExp(d, &a, &e);
        dfTimespecFromNanoseconds((int64_t)a, ts);
        dfTimespecMultiply(ts, (uint32_t)1 << e);
    }
}

static int isValidDurationRecord(JSContext *context, const JSDurationData *d)
{
    double values[DF_UNIT_COUNT] = {0};
    int i;
    int hasNegative = 0;
    int hasPositive = 0;

    values[0] = (double)d->years;
    values[1] = (double)d->months;
    values[2] = (double)d->weeks;
    values[3] = (double)d->days;
    values[4] = (double)d->hours;
    values[5] = (double)d->minutes;
    values[6] = (double)d->seconds;
    values[7] = (double)d->milliseconds;
    values[8] = (double)d->microseconds.int128Value;
    values[9] = (double)d->nanoseconds.int128Value;

    for (i = 0; i < DF_UNIT_COUNT; i++) {
        if (values[i] < 0)
            hasNegative = 1;
        else if (values[i] > 0)
            hasPositive = 1;
        values[i] = fabs(values[i]);
    }
    if (hasNegative && hasPositive) {
        context->ThrowRangeError("duration properties must not have mixed signs");
        return -1;
    }

    if (values[0] >= 4294967296.0 ||
        values[1] >= 4294967296.0 ||
        values[2] >= 4294967296.0) {
        context->ThrowRangeError("duration out of range");
        return -1;
    }

    if (values[3] != 0.0 && values[3] >= 104249991375.0) {
        context->ThrowRangeError("duration out of range");
        return -1;
    }
    if (values[4] != 0.0 && values[4] >= 2501999792984.0) {
        context->ThrowRangeError("duration out of range");
        return -1;
    }
    if (values[5] != 0.0 && values[5] >= 150119987579017.0) {
        context->ThrowRangeError("duration out of range");
        return -1;
    }
    if (values[6] != 0.0 && values[6] >= 9007199254740992.0) {
        context->ThrowRangeError("duration out of range");
        return -1;
    }
    if (values[7] != 0.0 && values[7] >= 9007199254740992000.0) {
        context->ThrowRangeError("duration out of range");
        return -1;
    }
    if (values[8] != 0.0 && values[8] >= 9007199254740992000000.0) {
        context->ThrowRangeError("duration out of range");
        return -1;
    }
    if (values[9] != 0.0 && values[9] >= 9007199254740992000000000.0) {
        context->ThrowRangeError("duration out of range");
        return -1;
    }

    {
        JSTimeSpec total = {0, 0};
        JSTimeSpec ts;

        ts.secs = (int64_t)values[3] * 86400; ts.nsecs = 0;
        dfTimespecAdd(&total, &ts);
        ts.secs = (int64_t)values[4] * 3600; ts.nsecs = 0;
        dfTimespecAdd(&total, &ts);
        ts.secs = (int64_t)values[5] * 60; ts.nsecs = 0;
        dfTimespecAdd(&total, &ts);
        ts.secs = (int64_t)values[6]; ts.nsecs = 0;
        dfTimespecAdd(&total, &ts);
        dfTimespecFromDoubleMilliseconds(values[7], &ts);
        dfTimespecAdd(&total, &ts);
        dfTimespecFromDoubleMicroseconds(values[8], &ts);
        dfTimespecAdd(&total, &ts);
        dfTimespecFromDoubleNanoseconds(values[9], &ts);
        dfTimespecAdd(&total, &ts);

        if (total.secs >= 9007199254740992LL) {
            context->ThrowRangeError("duration out of range");
            return -1;
        }
    }

    return 1;
}

/* --------------------------------------------------------------------- */
/* DurationFormat formatting helpers                                     */
/* --------------------------------------------------------------------- */

/* Compute a fractional decimal string for combined sub-second units.
   start_idx: 6=seconds, 7=milliseconds, 8=microseconds.
   exponent: 9 for seconds, 6 for milliseconds, 3 for microseconds.
   Returns a newly allocated string via DynBuf. */
static char *dfDurationToFractional(JSContext *context, double *values,
                                        int start_idx, int exponent)
{
    JSTimeSpec total = {0, 0};
    JSTimeSpec ts;
    int64_t q;
    uint32_t r;
    DynBuf db;
    int is_neg = 0;
    int i;

    for (i = 3; i < 10; i++) {
        if (values[i] != 0.0) {
            if (values[i] < 0)
                is_neg = 1;
            break;
        }
    }

    if (exponent >= 9) {
        ts.secs = (int64_t)fabs(values[6]); ts.nsecs = 0;
        dfTimespecAdd(&total, &ts);
    }
    if (exponent >= 6) {
        dfTimespecFromDoubleMilliseconds(fabs(values[7]), &ts);
        dfTimespecAdd(&total, &ts);
    }
    if (exponent >= 3) {
        dfTimespecFromDoubleMicroseconds(fabs(values[8]), &ts);
        dfTimespecAdd(&total, &ts);
    }
    dfTimespecFromDoubleNanoseconds(fabs(values[9]), &ts);
    dfTimespecAdd(&total, &ts);

    if (exponent == 9) {
        q = total.secs;
        r = total.nsecs;
    } else if (exponent == 6) {
        q = total.secs * 1000 + total.nsecs / 1000000;
        r = total.nsecs % 1000000;
    } else { /* exponent == 3 */
        q = total.secs * 1000000 + total.nsecs / 1000;
        r = total.nsecs % 1000;
    }

    jsIntlDynamicBufferInitialize(context, &db);

    {
        char qBuffer[32];
        size_t length = i64toa(qBuffer, is_neg ? -q : q);
        qBuffer[length] = '\0';
        dynamicBufferPutstr(&db, qBuffer);
    }

    dynamicBufferPutc(&db, '.');

    {
        char rev[32];
        int rlen = 0;
        uint32_t tr = r;
        while (tr > 0) {
            rev[rlen++] = (char)('0' + (int)(tr % 10));
            tr /= 10;
        }
        for (i = 0; i < exponent - rlen; i++)
            dynamicBufferPutc(&db, '0');
        for (i = rlen - 1; i >= 0; i--)
            dynamicBufferPutc(&db, (uint8_t)rev[i]);
    }

    dynamicBufferPutc(&db, '\0');
    if (dynamicBufferError(&db)) {
        dynamicBufferFree(&db);
        return NULL;
    }
    return (char *)db.buffer;
}

/* Create a NumberFormat JS object with locale/options and call format(value). */
static JSValue dfNumberFormatFormat(JSContext *context, const char *locale,
                             JSValueConst options, JSValueConst value)
{
    JSValue constructor, argumentValues[2], nf, method, returnValue;

    constructor = context->GetContextValue(JS_INTL_CTOR_NUMBERFORMAT);
    if (JS_IsUndefined(constructor))
        return context->ThrowTypeError("NumberFormat not available");

    argumentValues[0] = context->NewString(CString::FromNul(locale, CSTRING_MAX_LEN));
    if (JS_IsException(argumentValues[0])) {
        context->FreeValue(constructor);
        return argumentValues[0];
    }
    argumentValues[1] = context->DupValue(options);

    nf = context->CallConstructor(constructor, 2, argumentValues);
    context->FreeValue(constructor);
    context->FreeValue(argumentValues[0]);
    context->FreeValue(argumentValues[1]);
    if (JS_IsException(nf))
        return nf;

    method = context->GetPropertyStr(nf, CSTR("format"));
    if (JS_IsException(method)) {
        context->FreeValue(nf);
        return method;
    }

    returnValue = context->Call(method, nf, 1, &value);
    context->FreeValue(method);
    context->FreeValue(nf);
    return returnValue;
}

/* Create a NumberFormat JS object and call formatToParts(value), then add
   'unit' property to each part. */
static JSValue df_nf_formatToParts(JSContext *context, const char *locale,
                                    JSValueConst options, JSValueConst value,
                                    CString unitName)
{
    JSValue constructor, argumentValues[2], nf, method, returnValue, array;
    int32_t length;
    int i;

    constructor = context->GetContextValue(JS_INTL_CTOR_NUMBERFORMAT);
    if (JS_IsUndefined(constructor))
        return context->ThrowTypeError("NumberFormat not available");

    argumentValues[0] = context->NewString(CString::FromNul(locale, CSTRING_MAX_LEN));
    if (JS_IsException(argumentValues[0])) {
        context->FreeValue(constructor);
        return argumentValues[0];
    }
    argumentValues[1] = context->DupValue(options);

    nf = context->CallConstructor(constructor, 2, argumentValues);
    context->FreeValue(constructor);
    context->FreeValue(argumentValues[0]);
    context->FreeValue(argumentValues[1]);
    if (JS_IsException(nf))
        return nf;

    method = context->GetPropertyStr(nf, CSTR("formatToParts"));
    if (JS_IsException(method)) {
        context->FreeValue(nf);
        return method;
    }
    if (!JS_IsFunction(context, method)) {
        context->FreeValue(method);
        context->FreeValue(nf);
        return context->ThrowTypeError("not a function");
    }

    returnValue = context->Call(method, nf, 1, &value);
    context->FreeValue(method);
    context->FreeValue(nf);
    if (JS_IsException(returnValue))
        return returnValue;

    array = returnValue;
    {
        JSValue lv = context->GetPropertyStr(array, CSTR("length"));
        if (!JS_IsException(lv)) {
            if (!context->ToInt32(&length, lv)) {
                for (i = 0; i < length; i++) {
                    JSValue part = context->GetPropertyUint32(array, (uint32_t)i);
                    if (!JS_IsException(part)) {
                        context->SetPropertyStr(part, CSTR("unit"),
                                          context->NewString(unitName));
                        context->FreeValue(part);
                    }
                }
            }
            context->FreeValue(lv);
        }
    }
    return array;
}

/* Create a ListFormat JS object and call format(list). */
static JSValue dfLfFormat(JSContext *context, const char *locale,
                             CString type, CString style,
                             JSValueConst list)
{
    JSValue constructor, argumentValues[2], lf, method, returnValue, options;

    constructor = context->GetContextValue(JS_INTL_CTOR_LISTFORMAT);
    if (JS_IsUndefined(constructor))
        return context->ThrowTypeError("ListFormat not available");

    argumentValues[0] = context->NewString(CString::FromNul(locale, CSTRING_MAX_LEN));
    if (JS_IsException(argumentValues[0])) {
        context->FreeValue(constructor);
        return argumentValues[0];
    }

    options = context->NewObject();
    if (JS_IsException(options)) {
        context->FreeValue(constructor);
        context->FreeValue(argumentValues[0]);
        return options;
    }
    context->SetPropertyStr(options, CSTR("type"), context->NewString(type));
    context->SetPropertyStr(options, CSTR("style"), context->NewString(style));
    argumentValues[1] = options;

    lf = context->CallConstructor(constructor, 2, argumentValues);
    context->FreeValue(constructor);
    context->FreeValue(argumentValues[0]);
    context->FreeValue(argumentValues[1]);
    if (JS_IsException(lf))
        return lf;

    method = context->GetPropertyStr(lf, CSTR("format"));
    if (JS_IsException(method)) {
        context->FreeValue(lf);
        return method;
    }
    if (!JS_IsFunction(context, method)) {
        context->FreeValue(method);
        context->FreeValue(lf);
        return context->ThrowTypeError("not a function");
    }

    returnValue = context->Call(method, lf, 1, &list);
    context->FreeValue(method);
    context->FreeValue(lf);
    return returnValue;
}

/* Create a ListFormat JS object and call formatToParts(list). */
static JSValue df_lf_formatToParts(JSContext *context, const char *locale,
                                    CString type, CString style,
                                    JSValueConst list)
{
    JSValue constructor, argumentValues[2], lf, method, returnValue, options;

    constructor = context->GetContextValue(JS_INTL_CTOR_LISTFORMAT);
    if (JS_IsUndefined(constructor))
        return context->ThrowTypeError("ListFormat not available");

    argumentValues[0] = context->NewString(CString::FromNul(locale, CSTRING_MAX_LEN));
    if (JS_IsException(argumentValues[0])) {
        context->FreeValue(constructor);
        return argumentValues[0];
    }

    options = context->NewObject();
    if (JS_IsException(options)) {
        context->FreeValue(constructor);
        context->FreeValue(argumentValues[0]);
        return options;
    }
    context->SetPropertyStr(options, CSTR("type"), context->NewString(type));
    context->SetPropertyStr(options, CSTR("style"), context->NewString(style));
    argumentValues[1] = options;

    lf = context->CallConstructor(constructor, 2, argumentValues);
    context->FreeValue(constructor);
    context->FreeValue(argumentValues[0]);
    context->FreeValue(argumentValues[1]);
    if (JS_IsException(lf))
        return lf;

    method = context->GetPropertyStr(lf, CSTR("formatToParts"));
    if (JS_IsException(method)) {
        context->FreeValue(lf);
        return method;
    }

    returnValue = context->Call(method, lf, 1, &list);
    context->FreeValue(method);
    context->FreeValue(lf);
    return returnValue;
}

/* Shared logic to build formatted groups. Returns the number of groups (>0) or
   -1 on exception. *out_strings and *out_parts are populated with JS arrays. */
static int dfBuildGroups(JSContext *context, JSDurationFormatData *s,
                            const JSDurationData *duration,
                            JSValue *outStrings, JSValue *outParts)
{
    const CString unitNames[] = {CSTR("year"), CSTR("month"), CSTR("week"), CSTR("day"), CSTR("hour"),
                                CSTR("minute"), CSTR("second"), CSTR("millisecond"),
                                CSTR("microsecond"), CSTR("nanosecond")};
    double values[DF_UNIT_COUNT] = {0};
    int is_negative = 0;
    int displayNegativeSign = 1;
    int needSeparator = 0;
    JSValue strings = JS_UNDEFINED;
    JSValue parts = JS_UNDEFINED;
    DynBuf currentString;
    JSValue currentParts = JS_UNDEFINED;
    int groupIndex = 0;
    int i;

    strings = context->NewArray();
    if (JS_IsException(strings))
        goto fail;
    parts = context->NewArray();
    if (JS_IsException(parts))
        goto fail;

    values[0] = (double)duration->years;
    values[1] = (double)duration->months;
    values[2] = (double)duration->weeks;
    values[3] = (double)duration->days;
    values[4] = (double)duration->hours;
    values[5] = (double)duration->minutes;
    values[6] = (double)duration->seconds;
    values[7] = (double)duration->milliseconds;
    values[8] = (double)duration->microseconds.int128Value;
    values[9] = (double)duration->nanoseconds.int128Value;

    for (i = 0; i < DF_UNIT_COUNT; i++) {
        if (values[i] < 0)
            is_negative = 1;
    }

    jsIntlDynamicBufferInitialize(context, &currentString);
    currentParts = context->NewArray();
    if (JS_IsException(currentParts))
        goto fail;

    for (i = 0; i < DF_UNIT_COUNT; i++) {
        int style = s->unitStyle[i];
        int display = s->unitDisplay[i];
        int shouldDisplay = 0;
        int displayRequired = 0;
        int combine = 0;
        int exponent = 0;
        JSValue nfOpts = JS_UNDEFINED;
        JSValue value = JS_UNDEFINED;
        JSValue formatted = JS_UNDEFINED;
        JSValue formattedParts = JS_UNDEFINED;
        char *fracString = NULL;
        int isNumberStyle = 0;

        if (style < 0 || display < 0)
            continue;

        if (i == DF_UNIT_SECONDS && s->unitStyle[DF_UNIT_MILLISECONDS] == DF_STYLE_FRACTIONAL) {
            combine = 1; exponent = 9;
        } else if (i == DF_UNIT_MILLISECONDS && s->unitStyle[DF_UNIT_MICROSECONDS] == DF_STYLE_FRACTIONAL) {
            combine = 1; exponent = 6;
        } else if (i == DF_UNIT_MICROSECONDS && s->unitStyle[DF_UNIT_NANOSECONDS] == DF_STYLE_FRACTIONAL) {
            combine = 1; exponent = 3;
        }

        if (i == DF_UNIT_MINUTES && needSeparator) {
            if ((s->unitDisplay[DF_UNIT_SECONDS] == DF_DISPLAY_ALWAYS) ||
                values[DF_UNIT_SECONDS] != 0.0 || values[DF_UNIT_MILLISECONDS] != 0.0 ||
                values[DF_UNIT_MICROSECONDS] != 0.0 || values[DF_UNIT_NANOSECONDS] != 0.0) {
                displayRequired = 1;
            }
        }

        if (values[i] != 0.0 || display == DF_DISPLAY_ALWAYS || displayRequired)
            shouldDisplay = 1;
        else if (combine) {
            if (i == DF_UNIT_SECONDS && (values[DF_UNIT_MILLISECONDS] != 0.0 || values[DF_UNIT_MICROSECONDS] != 0.0 || values[DF_UNIT_NANOSECONDS] != 0.0))
                shouldDisplay = 1;
            else if (i == DF_UNIT_MILLISECONDS && (values[DF_UNIT_MICROSECONDS] != 0.0 || values[DF_UNIT_NANOSECONDS] != 0.0))
                shouldDisplay = 1;
            else if (i == DF_UNIT_MICROSECONDS && values[DF_UNIT_NANOSECONDS] != 0.0)
                shouldDisplay = 1;
        }

        if (!shouldDisplay)
            continue;

        /* Finalize previous group if starting a new one */
        if (!needSeparator) {
            if (currentString.size > 0) {
                dynamicBufferPutc(&currentString, '\0');
                if (dynamicBufferError(&currentString))
                    goto loopFail;
                {
                    JSValue str = context->NewString(CString::FromNul((const char *)currentString.buffer, currentString.size));
                    if (JS_IsException(str))
                        goto loopFail;
                    context->DefinePropertyValueUint32(strings, (uint32_t)groupIndex,
                                                  str, JS_PROP_C_W_E);
                }
                context->DefinePropertyValueUint32(parts, (uint32_t)groupIndex,
                                              currentParts, JS_PROP_C_W_E);
                currentParts = context->NewArray();
                if (JS_IsException(currentParts))
                    goto loopFail;
                groupIndex++;
                currentString.size = 0;
            }
        } else {
            dynamicBufferPutstr(&currentString, ":");
            {
                JSValue sep = context->NewObject();
                if (JS_IsException(sep))
                    goto loopFail;
                context->SetPropertyStr(sep, CSTR("type"),
                                  context->NewString(CSTR("literal")));
                context->SetPropertyStr(sep, CSTR("value"),
                                  context->NewString(CSTR(":")));
                {
                    int32_t plen = 0;
                    JSValue lv = context->GetPropertyStr(currentParts, CSTR("length"));
                    if (!JS_IsException(lv)) {
                        context->ToInt32(&plen, lv);
                        context->FreeValue(lv);
                    }
                    context->DefinePropertyValueUint32(currentParts, (uint32_t)plen, sep,
                                                  JS_PROP_C_W_E);
                }
            }
        }

        nfOpts = context->NewObject();
        if (JS_IsException(nfOpts))
            goto loopFail;

        context->SetPropertyStr(nfOpts, CSTR("numberingSystem"),
                          context->NewString(jsIntlNumberingSystemToString(s->numberingSystem)));

        if (displayNegativeSign) {
            displayNegativeSign = 0;
            if (values[i] == 0.0) {
                if (is_negative)
                    value = __JS_NewFloat64(context, -0.0);
                else
                    value = __JS_NewFloat64(context, 0.0);
            } else {
                value = __JS_NewFloat64(context, values[i]);
            }
        } else {
            context->SetPropertyStr(nfOpts, CSTR("signDisplay"),
                              context->NewString(CSTR("never")));
            value = __JS_NewFloat64(context, values[i]);
        }
        if (JS_IsException(value))
            goto loopFail;

        if (combine) {
            context->FreeValue(value);
            fracString = dfDurationToFractional(context, values, i, exponent);
            if (!fracString)
                goto loopFail;
            value = context->NewString(CString::FromNul(fracString, CSTRING_MAX_LEN));
            jsFree(context, fracString);
            if (JS_IsException(value))
                goto loopFail;
            if (!s->has_fractionalDigits) {
                context->SetPropertyStr(nfOpts, CSTR("maximumFractionDigits"),
                                  context->NewInt32(9));
                context->SetPropertyStr(nfOpts, CSTR("minimumFractionDigits"),
                                  context->NewInt32(0));
            } else {
                context->SetPropertyStr(nfOpts, CSTR("maximumFractionDigits"),
                                  context->NewInt32(s->fractionalDigits_val));
                context->SetPropertyStr(nfOpts, CSTR("minimumFractionDigits"),
                                  context->NewInt32(s->fractionalDigits_val));
            }
            context->SetPropertyStr(nfOpts, CSTR("roundingMode"),
                              context->NewString(CSTR("trunc")));
        }

        if (style == DF_STYLE_2DIGIT) {
            context->SetPropertyStr(nfOpts, CSTR("minimumIntegerDigits"),
                              context->NewInt32(2));
        }

        if (style != DF_STYLE_NUMERIC && style != DF_STYLE_2DIGIT &&
            style != DF_STYLE_FRACTIONAL) {
            context->SetPropertyStr(nfOpts, CSTR("style"),
                              context->NewString(CSTR("unit")));
            context->SetPropertyStr(nfOpts, CSTR("unit"),
                              context->NewString(unitNames[i]));
            context->SetPropertyStr(nfOpts, CSTR("unitDisplay"),
                              context->NewString(dfStyleNames[style]));
        } else {
            context->SetPropertyStr(nfOpts, CSTR("useGrouping"),
                              context->NewBool(0));
        }

        formatted = dfNumberFormatFormat(context, s->locale, nfOpts, value);
        if (JS_IsException(formatted))
            goto loopFail;

        formattedParts = df_nf_formatToParts(context, s->locale, nfOpts, value,
                                               unitNames[i]);
        if (JS_IsException(formattedParts))
            goto loopFail;

        {
            const char *fstr = context->ToCString(formatted);
            if (!fstr)
                goto loopFail;
            dynamicBufferPutstr(&currentString, fstr);
            context->FreeCString(fstr);
        }

        {
            int32_t fpLength = 0;
            int j;
            JSValue lv = context->GetPropertyStr(formattedParts, CSTR("length"));
            if (!JS_IsException(lv)) {
                context->ToInt32(&fpLength, lv);
                context->FreeValue(lv);
            }
            for (j = 0; j < fpLength; j++) {
                JSValue part = context->GetPropertyUint32(formattedParts, (uint32_t)j);
                int32_t codePointLength = 0;
                JSValue lv2 = context->GetPropertyStr(currentParts, CSTR("length"));
                if (!JS_IsException(lv2)) {
                    context->ToInt32(&codePointLength, lv2);
                    context->FreeValue(lv2);
                }
                context->DefinePropertyValueUint32(currentParts, (uint32_t)codePointLength, part,
                                              JS_PROP_C_W_E);
            }
        }

        isNumberStyle = (style == DF_STYLE_NUMERIC || style == DF_STYLE_2DIGIT);
        if (!needSeparator) {
            if (isNumberStyle)
                needSeparator = 1;
        }

        context->FreeValue(nfOpts);
        context->FreeValue(value);
        context->FreeValue(formatted);
        context->FreeValue(formattedParts);

        if (combine)
            break;
        continue;

    loopFail:
        context->FreeValue(nfOpts);
        context->FreeValue(value);
        context->FreeValue(formatted);
        context->FreeValue(formattedParts);
        goto fail;
    }

    if (currentString.size > 0) {
        dynamicBufferPutc(&currentString, '\0');
        if (dynamicBufferError(&currentString))
            goto fail;
        {
            JSValue str = context->NewString(CString::FromNul((const char *)currentString.buffer, currentString.size));
            if (JS_IsException(str))
                goto fail;
            context->DefinePropertyValueUint32(strings, (uint32_t)groupIndex,
                                          str, JS_PROP_C_W_E);
        }
        context->DefinePropertyValueUint32(parts, (uint32_t)groupIndex,
                                      currentParts, JS_PROP_C_W_E);
        groupIndex++;
    } else {
        context->FreeValue(currentParts);
    }

    dynamicBufferFree(&currentString);
    *outStrings = strings;
    *outParts = parts;
    return groupIndex;

fail:
    dynamicBufferFree(&currentString);
    context->FreeValue(strings);
    context->FreeValue(parts);
    context->FreeValue(currentParts);
    *outStrings = JS_UNDEFINED;
    *outParts = JS_UNDEFINED;
    return -1;
}

static JSValue jsDurationformatFormat(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    JSDurationFormatData *s = (JSDurationFormatData*)context->GetOpaque2(thisValue, jsDurationformatClassId);
    JSDurationData d = {0};
    JSValue strings = JS_UNDEFINED;
    JSValue parts = JS_UNDEFINED;
    JSValue list = JS_UNDEFINED;
    JSValue returnValue = JS_UNDEFINED;
    int groupCount;
    int i;
    CString listStyleString;

    if (!s)
        return JS_EXCEPTION;

    if (JS_IsUndefined(argumentValues[0]) || JS_IsNull(argumentValues[0]) ||
        JS_IsBool(argumentValues[0]) || JS_IsSymbol(argumentValues[0]) || JS_IsNumber(argumentValues[0]) ||
        context->IsBigInt(argumentValues[0]))
        return context->ThrowTypeError("format requires a duration argument");

    if (jsToTemporalDuration(context, argumentValues[0], &d) < 0)
        return JS_EXCEPTION;

    if (isValidDurationRecord(context, &d) < 0)
        return JS_EXCEPTION;

    groupCount = dfBuildGroups(context, s, &d, &strings, &parts);
    if (groupCount < 0)
        return JS_EXCEPTION;

    list = context->NewArray();
    if (JS_IsException(list))
        goto fail;

    for (i = 0; i < groupCount; i++) {
        JSValue str = context->GetPropertyUint32(strings, (uint32_t)i);
        if (JS_IsException(str))
            goto fail;
        context->DefinePropertyValueUint32(list, (uint32_t)i, str, JS_PROP_C_W_E);
    }

    listStyleString = dfStyleNames[s->style == DF_STYLE_DIGITAL ? DF_STYLE_SHORT : s->style];

    returnValue = dfLfFormat(context, s->locale, CSTR("unit"), listStyleString, list);
    context->FreeValue(list);
    context->FreeValue(strings);
    context->FreeValue(parts);
    return returnValue;

fail:
    context->FreeValue(list);
    context->FreeValue(strings);
    context->FreeValue(parts);
    return JS_EXCEPTION;
}

static JSValue js_durationformat_formatToParts(JSContext *context, JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues)
{
    JSDurationFormatData *s = (JSDurationFormatData*)context->GetOpaque2(thisValue, jsDurationformatClassId);
    JSDurationData d = {0};
    JSValue strings = JS_UNDEFINED;
    JSValue parts = JS_UNDEFINED;
    JSValue list = JS_UNDEFINED;
    JSValue lfParts = JS_UNDEFINED;
    JSValue result = JS_UNDEFINED;
    int groupCount;
    int i;
    int32_t lfLength;
    CString listStyleString;

    if (!s)
        return JS_EXCEPTION;

    if (JS_IsUndefined(argumentValues[0]) || JS_IsNull(argumentValues[0]) ||
        JS_IsBool(argumentValues[0]) || JS_IsSymbol(argumentValues[0]) || JS_IsNumber(argumentValues[0]) ||
        context->IsBigInt(argumentValues[0]))
        return context->ThrowTypeError("formatToParts requires a duration argument");

    if (jsToTemporalDuration(context, argumentValues[0], &d) < 0)
        return JS_EXCEPTION;

    if (isValidDurationRecord(context, &d) < 0)
        return JS_EXCEPTION;

    groupCount = dfBuildGroups(context, s, &d, &strings, &parts);
    if (groupCount < 0)
        return JS_EXCEPTION;

    list = context->NewArray();
    if (JS_IsException(list))
        goto fail;

    for (i = 0; i < groupCount; i++) {
        JSValue str = context->GetPropertyUint32(strings, (uint32_t)i);
        if (JS_IsException(str))
            goto fail;
        context->DefinePropertyValueUint32(list, (uint32_t)i, str, JS_PROP_C_W_E);
    }

    listStyleString = dfStyleNames[s->style == DF_STYLE_DIGITAL ? DF_STYLE_SHORT : s->style];

    lfParts = df_lf_formatToParts(context, s->locale, CSTR("unit"), listStyleString, list);
    if (JS_IsException(lfParts))
        goto fail;

    result = context->NewArray();
    if (JS_IsException(result))
        goto fail;

    {
        JSValue lv = context->GetPropertyStr(lfParts, CSTR("length"));
        lfLength = 0;
        if (!JS_IsException(lv)) {
            context->ToInt32(&lfLength, lv);
            context->FreeValue(lv);
        }
    }

    {
        int groupOffset = 0;
        for (i = 0; i < lfLength; i++) {
            JSValue item = context->GetPropertyUint32(lfParts, (uint32_t)i);
            if (JS_IsException(item))
                goto fail;
            {
                JSValue typeValue = context->GetPropertyStr(item, CSTR("type"));
                if (!JS_IsException(typeValue)) {
                    const char *typeString = context->ToCString(typeValue);
                    if (typeString) {
                        if (!strcmp(typeString, "element")) {
                            JSValue group = context->GetPropertyUint32(parts, (uint32_t)groupOffset);
                            groupOffset++;
                            if (!JS_IsException(group)) {
                                int32_t gLength = 0;
                                int j;
                                JSValue glv = context->GetPropertyStr(group, CSTR("length"));
                                if (!JS_IsException(glv)) {
                                    context->ToInt32(&gLength, glv);
                                    context->FreeValue(glv);
                                }
                                for (j = 0; j < gLength; j++) {
                                    JSValue p = context->GetPropertyUint32(group, (uint32_t)j);
                                    int32_t rlen = 0;
                                    JSValue rlv = context->GetPropertyStr(result, CSTR("length"));
                                    if (!JS_IsException(rlv)) {
                                        context->ToInt32(&rlen, rlv);
                                        context->FreeValue(rlv);
                                    }
                                    context->DefinePropertyValueUint32(result, (uint32_t)rlen,
                                                                  p, JS_PROP_C_W_E);
                                }
                                context->FreeValue(group);
                            }
                        } else {
                            JSValue rlv = context->GetPropertyStr(result, CSTR("length"));
                            int32_t rlen = 0;
                            if (!JS_IsException(rlv)) {
                                context->ToInt32(&rlen, rlv);
                                context->FreeValue(rlv);
                            }
                            context->DefinePropertyValueUint32(result, (uint32_t)rlen,
                                                          context->DupValue(item),
                                                          JS_PROP_C_W_E);
                        }
                        context->FreeCString(typeString);
                    }
                    context->FreeValue(typeValue);
                }
            }
            context->FreeValue(item);
        }
    }

    context->FreeValue(list);
    context->FreeValue(strings);
    context->FreeValue(parts);
    context->FreeValue(lfParts);
    return result;

fail:
    context->FreeValue(list);
    context->FreeValue(strings);
    context->FreeValue(parts);
    context->FreeValue(lfParts);
    context->FreeValue(result);
    return JS_EXCEPTION;
}

static JSValue js_durationformat_resolvedOptions(JSContext *context, JSValueConst thisValue,
                                                  int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    JSDurationFormatData *s = (JSDurationFormatData*)context->GetOpaque2(thisValue, jsDurationformatClassId);
    if (!s)
        return JS_EXCEPTION;

    object = context->NewObject();
    if (JS_IsException(object))
        return JS_EXCEPTION;

    context->DefinePropertyValueStr(object, CSTR("locale"),
                               context->NewString(CString::FromNul(s->locale, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("numberingSystem"),
                               context->NewString(jsIntlNumberingSystemToString(s->numberingSystem)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("style"),
                               context->NewString(dfStyleNames[s->style]), JS_PROP_C_W_E);
    {
        int i;
        for (i = 0; i < (int)countof(dfUnits); i++) {
            const UnitDef *def = &dfUnits[i];
            int styleValue = s->unitStyle[def->unitIndex];
            int displayValue = s->unitDisplay[def->unitIndex];
            if (styleValue >= 0) {
                CString out_style = dfStyleNames[styleValue];
                if (styleValue == DF_STYLE_FRACTIONAL)
                    out_style = CSTR("numeric");
                context->DefinePropertyValueStr(object, def->unit,
                                           context->NewString(out_style), JS_PROP_C_W_E);
            }
            if (displayValue >= 0)
                context->DefinePropertyValueStr(object, def->displaySlot,
                                           context->NewString(dfDisplayNames[displayValue]), JS_PROP_C_W_E);
        }
    }
    if (s->has_fractionalDigits)
        context->DefinePropertyValueStr(object, CSTR("fractionalDigits"),
                                   context->NewInt32(s->fractionalDigits_val), JS_PROP_C_W_E);
    return object;
}

static JSValue js_durationformat_supportedLocalesOf(JSContext *context, JSValueConst thisValue,
                                                   int argumentCount, JSValueConst *argumentValues)
{
    return js_intl_supportedLocalesOf(context, thisValue, argumentCount, argumentValues);
}

static const JSCFunctionListEntry jsDurationformatPrototypeFunctions[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Intl.DurationFormat", JS_PROP_CONFIGURABLE),
    JS_CFUNC_DEF("format", 1, jsDurationformatFormat),
    JS_CFUNC_DEF("formatToParts", 1, js_durationformat_formatToParts),
    JS_CFUNC_DEF("resolvedOptions", 0, js_durationformat_resolvedOptions),
};

static const JSCFunctionListEntry jsDurationformatStaticFunctions[] = {
    JS_CFUNC_DEF("supportedLocalesOf", 1, js_durationformat_supportedLocalesOf),
};

int jsAddDurationformat(JSContext *context, JSValue intlObject)
{
    JS_NewClassID(&jsDurationformatClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsDurationformatClassId, &jsDurationformatClass);

    if (JS_IsException(jsIntlNewConstructor(context, intlObject,
                                                JS_INTL_CTOR_DURATIONFORMAT,
                                                jsDurationformatClassId, CSTR("DurationFormat"),
                                                (JSCFunction *)jsDurationformatConstructor, 0,
                                                JS_CFUNC_constructor, 0,
                                                jsDurationformatStaticFunctions, countof(jsDurationformatStaticFunctions),
                                                jsDurationformatPrototypeFunctions, countof(jsDurationformatPrototypeFunctions))))
        return -1;

    return 0;
}
