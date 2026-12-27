/*
 * QuickJS Javascript Engine
 *
 * Date
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* Date */

static int64_t mathMod(int64_t a, int64_t b) {
    /* return positive modulo */
    int64_t m = a % b;
    return m + (m < 0) * b;
}

static int64_t floorDivide(int64_t a, int64_t b) {
    /* integer division rounding toward -Infinity */
    int64_t m = a % b;
    return (a - (m + (m < 0) * b)) / b;
}

static JSValue js_Date_parse(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues);

__exception int JSContext::ThisDateValue(double *valp, JSValueConst thisValue)
{
    JSContext *context = this;
    if (thisValue.tag() == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(thisValue);
        if (p->class_id == JS_CLASS_DATE && JS_IsNumber(p->u.objectData))
            return context->ToFloat64(valp, p->u.objectData);
    }
    context->ThrowTypeError("not a Date object");
    return -1;
}

static JSValue JS_SetThisDateValue(JSContext *context, JSValueConst thisValue, double v)
{
    if (thisValue.tag() == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(thisValue);
        if (p->class_id == JS_CLASS_DATE) {
            context->FreeValue(p->u.objectData);
            p->u.objectData = context->NewFloat64(v);
            return context->DupValue(p->u.objectData);
        }
    }
    return context->ThrowTypeError("not a Date object");
}

static int64_t daysFromYear(int64_t y) {
    return 365 * (y - 1970) + floorDivide(y - 1969, 4) -
        floorDivide(y - 1901, 100) + floorDivide(y - 1601, 400);
}

static int64_t daysInYear(int64_t y) {
    return 365 + !(y % 4) - !(y % 100) + !(y % 400);
}

/* return the year, update days */
static int64_t yearFromDays(int64_t *days) {
    int64_t y, d1, nd, d = *days;
    y = floorDivide(d * 10000, 3652425) + 1970;
    /* the initial approximation is very good, so only a few
       iterations are necessary */
    for(;;) {
        d1 = d - daysFromYear(y);
        if (d1 < 0) {
            y--;
            d1 += daysInYear(y);
        } else {
            nd = daysInYear(y);
            if (d1 < nd)
                break;
            d1 -= nd;
            y++;
        }
    }
    *days = d1;
    return y;
}

static int const monthDays[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
static char const monthNames[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
static char const dayNames[] = "SunMonTueWedThuFriSat";

static __exception int getDateFields(JSContext *context, JSValueConst object,
                                       double fields[minimumLength(9)], int is_local, int force)
{
    double dval;
    int64_t d, days, wd, y, i, md, h, m, s, ms, tz = 0;

    if (context->ThisDateValue(&dval, object))
        return -1;

    if (isnan(dval)) {
        if (!force)
            return FALSE; /* NaN */
        d = 0;        /* initialize all fields to 0 */
    } else {
        d = dval;     /* assuming -8.64e15 <= dval <= -8.64e15 */
        if (is_local) {
            tz = -getTimezoneOffset(d, context->runtime->pal);
            d += tz * 60000;
        }
    }

    /* result is >= 0, we can use % */
    h = mathMod(d, 86400000);
    days = (d - h) / 86400000;
    ms = h % 1000;
    h = (h - ms) / 1000;
    s = h % 60;
    h = (h - s) / 60;
    m = h % 60;
    h = (h - m) / 60;
    wd = mathMod(days + 4, 7); /* week day */
    y = yearFromDays(&days);

    for(i = 0; i < 11; i++) {
        md = monthDays[i];
        if (i == 1)
            md += daysInYear(y) - 365;
        if (days < md)
            break;
        days -= md;
    }
    fields[0] = y;
    fields[1] = i;
    fields[2] = days + 1;
    fields[3] = h;
    fields[4] = m;
    fields[5] = s;
    fields[6] = ms;
    fields[7] = wd;
    fields[8] = tz;
    return TRUE;
}

static double timeClip(double t) {
    if (t >= -8.64e15 && t <= 8.64e15)
        return trunc(t) + 0.0;  /* convert -0 to +0 */
    else
        return NAN;
}

/* The spec mandates the use of 'double' and it specifies the order
   of the operations */
static double setDateFields(double fields[minimumLength(7)], int is_local, JSPal *pal) {
    double y, m, dt, ym, mn, day, h, s, milli, time, tv;
    int yi, mi, i;
    int64_t days;
    volatile double temporary;  /* enforce evaluation order */

    /* emulate 21.4.1.15 MakeDay ( year, month, date ) */
    y = fields[0];
    m = fields[1];
    dt = fields[2];
    ym = y + floor(m / 12);
    mn = fmod(m, 12);
    if (mn < 0)
        mn += 12;
    if (ym < -271821 || ym > 275760)
        return NAN;

    yi = ym;
    mi = mn;
    days = daysFromYear(yi);
    for(i = 0; i < mi; i++) {
        days += monthDays[i];
        if (i == 1)
            days += daysInYear(yi) - 365;
    }
    day = days + dt - 1;

    /* emulate 21.4.1.14 MakeTime ( hour, min, sec, ms ) */
    h = fields[3];
    m = fields[4];
    s = fields[5];
    milli = fields[6];
    /* Use a volatile intermediary variable to ensure order of evaluation
     * as specified in ECMA. This fixes a test262 error on
     * test262/test/built-ins/Date/UTC/fp-evaluation-order.js.
     * Without the volatile qualifier, the compile can generate code
     * that performs the computation in a different order or with instructions
     * that produce a different result such as FMA (float multiply and add).
     */
    time = h * 3600000;
    time += (temporary = m * 60000);
    time += (temporary = s * 1000);
    time += milli;

    /* emulate 21.4.1.16 MakeDate ( day, time ) */
    tv = (temporary = day * 86400000) + time;   /* prevent generation of FMA */
    if (!isfinite(tv))
        return NAN;

    /* adjust for local time and clip */
    if (is_local) {
        int64_t ti = tv < INT64_MIN ? INT64_MIN : tv >= 0x1p63 ? INT64_MAX : (int64_t)tv;
        tv += getTimezoneOffset(ti, pal) * 60000;
    }
    return timeClip(tv);
}

static double setDateFieldsChecked(double fields[minimumLength(7)], int is_local, JSPal *pal)
{
    int i;
    double a;
    for(i = 0; i < 7; i++) {
        a = fields[i];
        if (!isfinite(a))
            return NAN;
        fields[i] = trunc(a);
        if (i == 0 && fields[0] >= 0 && fields[0] < 100)
            fields[0] += 1900;
    }
    return setDateFields(fields, is_local, pal);
}

static JSValue getDateField(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues, int magic)
{
    // get_date_field(obj, n, is_local)
    double fields[9];
    int result, n, is_local;

    is_local = magic & 0x0F;
    n = (magic >> 4) & 0x0F;
    result = getDateFields(context, thisValue, fields, is_local, 0);
    if (result < 0)
        return JS_EXCEPTION;
    if (!result)
        return JS_NAN;

    if (magic & 0x100) {    // getYear
        fields[0] -= 1900;
    }
    return context->NewFloat64(fields[n]);
}

static JSValue setDateField(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues, int magic)
{
    // _field(obj, first_field, end_field, args, is_local)
    double fields[9];
    int result, first_field, endField, is_local, i, n, res1;
    double d, a;

    d = NAN;
    first_field = (magic >> 8) & 0x0F;
    endField = (magic >> 4) & 0x0F;
    is_local = magic & 0x0F;

    result = getDateFields(context, thisValue, fields, is_local, first_field == 0);
    if (result < 0)
        return JS_EXCEPTION;
    res1 = result;
    
    // Argument coercion is observable and must be done unconditionally.
    n = minimumInt(argumentCount, endField - first_field);
    for(i = 0; i < n; i++) {
        if (context->ToFloat64(&a, argumentValues[i]))
            return JS_EXCEPTION;
        if (!isfinite(a))
            result = FALSE;
        fields[first_field + i] = trunc(a);
    }

    if (!res1)
        return JS_NAN; /* thisTimeValue is NaN */

    if (result && argumentCount > 0)
        d = setDateFields(fields, is_local, context->runtime->pal);

    return JS_SetThisDateValue(context, thisValue, d);
}

/* fmt:
   0: toUTCString: "Tue, 02 Jan 2018 23:04:46 GMT"
   1: toString: "Wed Jan 03 2018 00:05:22 GMT+0100 (CET)"
   2: toISOString: "2018-01-02T23:02:56.927Z"
   3: toLocaleString: "1/2/2018, 11:40:40 PM"
   part: 1=date, 2=time 3=all
   XXX: should use a variant of strftime().
 */
JSValue getDateString(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues, int magic)
{
    // _string(obj, fmt, part)
    char buffer[64];
    double fields[9];
    int result, format, part, position;
    int y, mon, d, h, m, s, ms, wd, tz;

    format = (magic >> 4) & 0x0F;
    part = magic & 0x0F;

    if (format == 3) {
        const JSLocaleCallbacks *lc = context->localeCallbacks;
        if (lc && lc->date_toLocaleString)
            return lc->date_toLocaleString(context, thisValue, argumentCount, argumentValues, part);
    }

    result = getDateFields(context, thisValue, fields, format & 1, 0);
    if (result < 0)
        return JS_EXCEPTION;
    if (!result) {
        if (format == 2)
            return context->ThrowRangeError("Date value is NaN");
        else
            return jsNewString8(context, CSTR("Invalid Date"));
    }

    y = fields[0];
    mon = fields[1];
    d = fields[2];
    h = fields[3];
    m = fields[4];
    s = fields[5];
    ms = fields[6];
    wd = fields[7];
    tz = fields[8];

    position = 0;

    if (part & 1) { /* date part */
        switch(format) {
        case 0:
            position += snprintf(buffer + position, sizeof(buffer) - position,
                            "%.3s, %02d %.3s %0*d ",
                            dayNames + wd * 3, d,
                            monthNames + mon * 3, 4 + (y < 0), y);
            break;
        case 1:
            position += snprintf(buffer + position, sizeof(buffer) - position,
                            "%.3s %.3s %02d %0*d",
                            dayNames + wd * 3,
                            monthNames + mon * 3, d, 4 + (y < 0), y);
            if (part == 3) {
                buffer[position++] = ' ';
            }
            break;
        case 2:
            if (y >= 0 && y <= 9999) {
                position += snprintf(buffer + position, sizeof(buffer) - position,
                                "%04d", y);
            } else {
                position += snprintf(buffer + position, sizeof(buffer) - position,
                                "%+07d", y);
            }
            position += snprintf(buffer + position, sizeof(buffer) - position,
                            "-%02d-%02dT", mon + 1, d);
            break;
        case 3:
            position += snprintf(buffer + position, sizeof(buffer) - position,
                            "%02d/%02d/%0*d", mon + 1, d, 4 + (y < 0), y);
            if (part == 3) {
                buffer[position++] = ',';
                buffer[position++] = ' ';
            }
            break;
        }
    }
    if (part & 2) { /* time part */
        switch(format) {
        case 0:
            position += snprintf(buffer + position, sizeof(buffer) - position,
                            "%02d:%02d:%02d GMT", h, m, s);
            break;
        case 1:
            position += snprintf(buffer + position, sizeof(buffer) - position,
                            "%02d:%02d:%02d GMT", h, m, s);
            if (tz < 0) {
                buffer[position++] = '-';
                tz = -tz;
            } else {
                buffer[position++] = '+';
            }
            /* tz is >= 0, can use % */
            position += snprintf(buffer + position, sizeof(buffer) - position,
                            "%02d%02d", tz / 60, tz % 60);
            /* XXX: tack the time zone code? */
            break;
        case 2:
            position += snprintf(buffer + position, sizeof(buffer) - position,
                            "%02d:%02d:%02d.%03dZ", h, m, s, ms);
            break;
        case 3:
            position += snprintf(buffer + position, sizeof(buffer) - position,
                            "%02d:%02d:%02d %cM", (h + 11) % 12 + 1, m, s,
                            (h < 12) ? 'A' : 'P');
            break;
        }
    }
    return context->NewStringLen(buffer, position);
}

/* OS dependent: return the UTC time in ms since 1970. */
static int64_t dateNow(JSRuntime *runtime) {
    JSPalTime tv;
    jspal_get_time(runtime->pal, &tv);
    return (int64_t)tv.tv_sec * 1000 + (tv.tv_usec / 1000);
}

static JSValue jsDateConstructor(JSContext *context, JSValueConst new_target,
                                   int argumentCount, JSValueConst *argumentValues)
{
    // Date(y, mon, d, h, m, s, ms)
    JSValue rv;
    int i, n;
    double value;

    if (JS_IsUndefined(new_target)) {
        /* invoked as function */
        argumentCount = 0;
    }
    n = argumentCount;
    if (n == 0) {
        value = dateNow(context->runtime);
    } else if (n == 1) {
        JSValue v, dv;
        if (argumentValues[0].tag() == JS_TAG_OBJECT) {
            JSObject *p = JS_VALUE_GET_OBJ(argumentValues[0]);
            if (p->class_id == JS_CLASS_DATE && JS_IsNumber(p->u.objectData)) {
                if (context->ToFloat64(&value, p->u.objectData))
                    return JS_EXCEPTION;
                value = timeClip(value);
                goto hasValue;
            }
        }
        v = context->ToPrimitive(argumentValues[0], JS_HINT_NONE);
        if (JS_IsString(v)) {
            dv = js_Date_parse(context, JS_UNDEFINED, 1, (JSValueConst *)&v);
            context->FreeValue(v);
            if (JS_IsException(dv))
                return JS_EXCEPTION;
            if (JS_ToFloat64Free(context, &value, dv))
                return JS_EXCEPTION;
        } else {
            if (JS_ToFloat64Free(context, &value, v))
                return JS_EXCEPTION;
        }
        value = timeClip(value);
    } else {
        double fields[] = { 0, 0, 1, 0, 0, 0, 0 };
        if (n > 7)
            n = 7;
        for(i = 0; i < n; i++) {
            if (context->ToFloat64(&fields[i], argumentValues[i]))
                return JS_EXCEPTION;
        }
        value = setDateFieldsChecked(fields, 1, context->runtime->pal);
    }
hasValue:
#if 0
    JSValueConst arguments[3];
    arguments[0] = new_target;
    arguments[1] = context->classPrototype[JS_CLASS_DATE];
    arguments[2] = context->NewFloat64(value);
    rv = jsDateCreate(context, JS_UNDEFINED, 3, arguments);
#else
    rv = context->CreateFromConstructor(new_target, JS_CLASS_DATE);
    if (!JS_IsException(rv))
        JS_SetObjectData(context, rv, context->NewFloat64(value));
#endif
    if (!JS_IsException(rv) && JS_IsUndefined(new_target)) {
        /* invoked as a function, return (new Date()).toString(); */
        JSValue s;
        s = getDateString(context, rv, 0, NULL, 0x13);
        context->FreeValue(rv);
        rv = s;
    }
    return rv;
}

static JSValue js_Date_UTC(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues)
{
    // UTC(y, mon, d, h, m, s, ms)
    double fields[] = { 0, 0, 1, 0, 0, 0, 0 };
    int i, n;

    n = argumentCount;
    if (n == 0)
        return JS_NAN;
    if (n > 7)
        n = 7;
    for(i = 0; i < n; i++) {
        if (context->ToFloat64(&fields[i], argumentValues[i]))
            return JS_EXCEPTION;
    }
    return context->NewFloat64(setDateFieldsChecked(fields, 0, context->runtime->pal));
}

/* Date string parsing */

static BOOL stringSkipChar(const uint8_t *stackPointer, int *pp, int c) {
    if (stackPointer[*pp] == c) {
        *pp += 1;
        return TRUE;
    } else {
        return FALSE;
    }
}

/* skip spaces, update offset, return next char */
static int stringSkipSpaces(const uint8_t *stackPointer, int *pp) {
    int c;
    while ((c = stackPointer[*pp]) == ' ')
        *pp += 1;
    return c;
}

/* skip dashes dots and commas */
static int stringSkipSeparators(const uint8_t *stackPointer, int *pp) {
    int c;
    while ((c = stackPointer[*pp]) == '-' || c == '/' || c == '.' || c == ',')
        *pp += 1;
    return c;
}

/* skip a word, stop on spaces, digits and separators, update offset */
static int stringSkipUntil(const uint8_t *stackPointer, int *pp, const char *stoplist) {
    int c;
    while (!strchr(stoplist, c = stackPointer[*pp]))
        *pp += 1;
    return c;
}

/* parse a numeric field (max_digits = 0 -> no maximum) */
static BOOL stringGetDigits(const uint8_t *stackPointer, int *pp, int *pval,
                              int min_digits, int maximumDigits)
{
    int v = 0;
    int c, p = *pp, pStart;

    pStart = p;
    while ((c = stackPointer[p]) >= '0' && c <= '9') {
        /* arbitrary limit to 9 digits */
        if (v >= 100000000)
            return FALSE;
        v = v * 10 + c - '0';
        p++;
        if (p - pStart == maximumDigits)
            break;
    }
    if (p - pStart < min_digits)
        return FALSE;
    *pval = v;
    *pp = p;
    return TRUE;
}

static BOOL stringGetMilliseconds(const uint8_t *stackPointer, int *pp, int *pval) {
    /* parse optional fractional part as milliseconds and truncate. */
    /* spec does not indicate which rounding should be used */
    int mul = 100, ms = 0, c, pStart, p = *pp;

    c = stackPointer[p];
    if (c == '.' || c == ',') {
        p++;
        pStart = p;
        while ((c = stackPointer[p]) >= '0' && c <= '9') {
            ms += (c - '0') * mul;
            mul /= 10;
            p++;
            if (p - pStart == 9)
                break;
        }
        if (p > pStart) {
            /* only consume the separator if digits are present */
            *pval = ms;
            *pp = p;
        }
    }
    return TRUE;
}

static uint8_t upperAscii(uint8_t c) {
    return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
}

static BOOL stringGetTzoffset(const uint8_t *stackPointer, int *pp, int *tzp, BOOL strict) {
    int tz = 0, sgn, hh, mm, p = *pp;

    sgn = stackPointer[p++];
    if (sgn == '+' || sgn == '-') {
        int n = p;
        if (!stringGetDigits(stackPointer, &p, &hh, 1, 0))
            return FALSE;
        n = p - n;
        if (strict && n != 2 && n != 4)
            return FALSE;
        while (n > 4) {
            n -= 2;
            hh /= 100;
        }
        if (n > 2) {
            mm = hh % 100;
            hh = hh / 100;
        } else {
            mm = 0;
            if (stringSkipChar(stackPointer, &p, ':')) {
                /* optional separator */
                if (!stringGetDigits(stackPointer, &p, &mm, 2, 2))
                    return FALSE;
            } else {
                if (strict)
                    return FALSE; /* [+-]HH is not accepted in strict mode */
            }
        }
        if (hh > 23 || mm > 59)
            return FALSE;
        tz = hh * 60 + mm;
        if (sgn != '+')
            tz = -tz;
    } else
    if (sgn != 'Z') {
        return FALSE;
    }
    *pp = p;
    *tzp = tz;
    return TRUE;
}

static BOOL stringMatch(const uint8_t *stackPointer, int *pp, const char *s) {
    int p = *pp;
    while (*s != '\0') {
        if (upperAscii(stackPointer[p]) != upperAscii(*s++))
            return FALSE;
        p++;
    }
    *pp = p;
    return TRUE;
}

static int findAbbrev(const uint8_t *stackPointer, int p, const char *list, int count) {
    int n, i;

    for (n = 0; n < count; n++) {
        for (i = 0;; i++) {
            if (upperAscii(stackPointer[p + i]) != upperAscii(list[n * 3 + i]))
                break;
            if (i == 2)
                return n;
        }
    }
    return -1;
}

static BOOL stringGetMonth(const uint8_t *stackPointer, int *pp, int *pval) {
    int n;

    n = findAbbrev(stackPointer, *pp, monthNames, 12);
    if (n < 0)
        return FALSE;

    *pval = n + 1;
    *pp += 3;
    return TRUE;
}

/* parse toISOString format */
static BOOL jsDateParseIsostring(const uint8_t *stackPointer, int fields[9], BOOL *is_local) {
    int sgn, i, p = 0;

    /* initialize fields to the beginning of the Epoch */
    for (i = 0; i < 9; i++) {
        fields[i] = (i == 2);
    }
    *is_local = FALSE;

    /* year is either yyyy digits or [+-]yyyyyy */
    sgn = stackPointer[p];
    if (sgn == '-' || sgn == '+') {
        p++;
        if (!stringGetDigits(stackPointer, &p, &fields[0], 6, 6))
            return FALSE;
        if (sgn == '-') {
            if (fields[0] == 0)
                return FALSE; // reject -000000
            fields[0] = -fields[0];
        }
    } else {
        if (!stringGetDigits(stackPointer, &p, &fields[0], 4, 4))
            return FALSE;
    }
    if (stringSkipChar(stackPointer, &p, '-')) {
        if (!stringGetDigits(stackPointer, &p, &fields[1], 2, 2))  /* month */
            return FALSE;
        if (fields[1] < 1)
            return FALSE;
        fields[1] -= 1;
        if (stringSkipChar(stackPointer, &p, '-')) {
            if (!stringGetDigits(stackPointer, &p, &fields[2], 2, 2))  /* day */
                return FALSE;
            if (fields[2] < 1)
                return FALSE;
        }
    }
    if (stringSkipChar(stackPointer, &p, 'T')) {
        *is_local = TRUE;
        if (!stringGetDigits(stackPointer, &p, &fields[3], 2, 2)  /* hour */
        ||  !stringSkipChar(stackPointer, &p, ':')
        ||  !stringGetDigits(stackPointer, &p, &fields[4], 2, 2)) {  /* minute */
            fields[3] = 100;  // reject unconditionally
            return TRUE;
        }
        if (stringSkipChar(stackPointer, &p, ':')) {
            if (!stringGetDigits(stackPointer, &p, &fields[5], 2, 2))  /* second */
                return FALSE;
            stringGetMilliseconds(stackPointer, &p, &fields[6]);
        }
    }
    /* parse the time zone offset if present: [+-]HH:mm or [+-]HHmm */
    if (stackPointer[p]) {
        *is_local = FALSE;
        if (!stringGetTzoffset(stackPointer, &p, &fields[8], TRUE))
            return FALSE;
    }
    /* error if extraneous characters */
    return stackPointer[p] == '\0';
}

static struct {
    char name[6];
    int16_t offset;
} const jsTzabbr[] = {
    { "GMT",   0 },         // Greenwich Mean Time
    { "UTC",   0 },         // Coordinated Universal Time
    { "UT",    0 },         // Universal Time
    { "Z",     0 },         // Zulu Time
    { "EDT",  -4 * 60 },    // Eastern Daylight Time
    { "EST",  -5 * 60 },    // Eastern Standard Time
    { "CDT",  -5 * 60 },    // Central Daylight Time
    { "CST",  -6 * 60 },    // Central Standard Time
    { "MDT",  -6 * 60 },    // Mountain Daylight Time
    { "MST",  -7 * 60 },    // Mountain Standard Time
    { "PDT",  -7 * 60 },    // Pacific Daylight Time
    { "PST",  -8 * 60 },    // Pacific Standard Time
    { "WET",  +0 * 60 },    // Western European Time
    { "WEST", +1 * 60 },    // Western European Summer Time
    { "CET",  +1 * 60 },    // Central European Time
    { "CEST", +2 * 60 },    // Central European Summer Time
    { "EET",  +2 * 60 },    // Eastern European Time
    { "EEST", +3 * 60 },    // Eastern European Summer Time
};

static BOOL stringGetTzabbr(const uint8_t *stackPointer, int *pp, int *offset) {
    for (size_t i = 0; i < countof(jsTzabbr); i++) {
        if (stringMatch(stackPointer, pp, jsTzabbr[i].name)) {
            *offset = jsTzabbr[i].offset;
            return TRUE;
        }
    }
    return FALSE;
}

/* parse toString, toUTCString and other formats */
static BOOL jsDateParseOtherstring(const uint8_t *stackPointer,
                                      int fields[minimumLength(9)],
                                      BOOL *is_local) {
    int c, i, value, p = 0, pStart;
    int number[3];
    BOOL hasYear = FALSE;
    BOOL hasMon = FALSE;
    BOOL hasTime = FALSE;
    int numberIndex = 0;

    /* initialize fields to the beginning of 2001-01-01 */
    fields[0] = 2001;
    fields[1] = 1;
    fields[2] = 1;
    for (i = 3; i < 9; i++) {
        fields[i] = 0;
    }
    *is_local = TRUE;

    while (stringSkipSpaces(stackPointer, &p)) {
        pStart = p;
        if ((c = stackPointer[p]) == '+' || c == '-') {
            if (hasTime && stringGetTzoffset(stackPointer, &p, &fields[8], FALSE)) {
                *is_local = FALSE;
            } else {
                p++;
                if (stringGetDigits(stackPointer, &p, &value, 1, 0)) {
                    if (c == '-') {
                        if (value == 0)
                            return FALSE;
                        value = -value;
                    }
                    fields[0] = value;
                    hasYear = TRUE;
                }
            }
        } else
        if (stringGetDigits(stackPointer, &p, &value, 1, 0)) {
            if (stringSkipChar(stackPointer, &p, ':')) {
                /* time part */
                fields[3] = value;
                if (!stringGetDigits(stackPointer, &p, &fields[4], 1, 2))
                    return FALSE;
                if (stringSkipChar(stackPointer, &p, ':')) {
                    if (!stringGetDigits(stackPointer, &p, &fields[5], 1, 2))
                        return FALSE;
                    stringGetMilliseconds(stackPointer, &p, &fields[6]);
                }
                hasTime = TRUE;
                if ((stackPointer[p] == '+' || stackPointer[p] == '-') &&
                    stringGetTzoffset(stackPointer, &p, &fields[8], FALSE)) {
                    *is_local = FALSE;
                }
            } else {
                if (p - pStart > 2 && !hasYear) {
                    fields[0] = value;
                    hasYear = TRUE;
                } else
                if ((value < 1 || value > 31) && !hasYear) {
                    fields[0] = value + (value < 100) * 1900 + (value < 50) * 100;
                    hasYear = TRUE;
                } else {
                    if (numberIndex == 3)
                        return FALSE;
                    number[numberIndex++] = value;
                }
            }
        } else
        if (stringGetMonth(stackPointer, &p, &fields[1])) {
            hasMon = TRUE;
            stringSkipUntil(stackPointer, &p, "0123456789 -/(");
        } else
        if (hasTime && stringMatch(stackPointer, &p, "PM")) {
            if (fields[3] < 12)
                fields[3] += 12;
            continue;
        } else
        if (hasTime && stringMatch(stackPointer, &p, "AM")) {
            if (fields[3] == 12)
                fields[3] -= 12;
            continue;
        } else
        if (stringGetTzabbr(stackPointer, &p, &fields[8])) {
            *is_local = FALSE;
            continue;
        } else
        if (c == '(') {  /* skip parenthesized phrase */
            int level = 0;
            while ((c = stackPointer[p]) != '\0') {
                p++;
                level += (c == '(');
                level -= (c == ')');
                if (!level)
                    break;
            }
            if (level > 0)
                return FALSE;
        } else
        if (c == ')') {
            return FALSE;
        } else {
            if (hasYear + hasMon + hasTime + numberIndex)
                return FALSE;
            /* skip a word */
            stringSkipUntil(stackPointer, &p, " -/(");
        }
        stringSkipSeparators(stackPointer, &p);
    }
    if (numberIndex + hasYear + hasMon > 3)
        return FALSE;

    switch (numberIndex) {
    case 0:
        if (!hasYear)
            return FALSE;
        break;
    case 1:
        if (hasMon)
            fields[2] = number[0];
        else
            fields[1] = number[0];
        break;
    case 2:
        if (hasYear) {
            fields[1] = number[0];
            fields[2] = number[1];
        } else
        if (hasMon) {
            fields[0] = number[1] + (number[1] < 100) * 1900 + (number[1] < 50) * 100;
            fields[2] = number[0];
        } else {
            fields[1] = number[0];
            fields[2] = number[1];
        }
        break;
    case 3:
        fields[0] = number[2] + (number[2] < 100) * 1900 + (number[2] < 50) * 100;
        fields[1] = number[0];
        fields[2] = number[1];
        break;
    default:
        return FALSE;
    }
    if (fields[1] < 1 || fields[2] < 1)
        return FALSE;
    fields[1] -= 1;
    return TRUE;
}

static JSValue js_Date_parse(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    JSValue s, rv;
    int fields[9];
    double fields1[9];
    double d;
    int i, c;
    JSString *stackPointer;
    uint8_t buffer[128];
    BOOL is_local;

    rv = JS_NAN;

    s = context->ToString(argumentValues[0]);
    if (JS_IsException(s))
        return JS_EXCEPTION;

    stackPointer = JS_VALUE_GET_STRING(s);
    /* convert the string as a byte array */
    for (i = 0; i < stackPointer->length && i < (int)countof(buffer) - 1; i++) {
        c = stringGet(stackPointer, i);
        if (c > 255)
            c = (c == 0x2212) ? '-' : 'x';
        buffer[i] = c;
    }
    buffer[i] = '\0';
    if (jsDateParseIsostring(buffer, fields, &is_local)
    ||  jsDateParseOtherstring(buffer, fields, &is_local)) {
        static int const fieldMaximum[6] = { 0, 11, 31, 24, 59, 59 };
        BOOL valid = TRUE;
        /* check field maximum values */
        for (i = 1; i < 6; i++) {
            if (fields[i] > fieldMaximum[i])
                valid = FALSE;
        }
        /* special case 24:00:00.000 */
        if (fields[3] == 24 && (fields[4] | fields[5] | fields[6]))
            valid = FALSE;
        if (valid) {
            for(i = 0; i < 7; i++)
                fields1[i] = fields[i];
            d = setDateFields(fields1, is_local, context->runtime->pal) - fields[8] * 60000;
            rv = context->NewFloat64(d);
        }
    }
    context->FreeValue(s);
    return rv;
}

static JSValue js_Date_now(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues)
{
    // now()
    return context->NewInt64(dateNow(context->runtime));
}

static JSValue js_date_Symbol_toPrimitive(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues)
{
    // Symbol_toPrimitive(hint)
    JSValueConst object = thisValue;
    JSAtom hint = JS_ATOM_NULL;
    int hintNumber;

    if (!JS_IsObject(object))
        return context->ThrowTypeErrorNotAnObject();

    if (JS_IsString(argumentValues[0])) {
        hint = context->ValueToAtom(argumentValues[0]);
        if (hint == JS_ATOM_NULL)
            return JS_EXCEPTION;
        context->FreeAtom(hint);
    }
    switch (hint) {
    case JS_ATOM_number:
    case JS_ATOM_integer:
        hintNumber = JS_HINT_NUMBER;
        break;
    case JS_ATOM_string:
    case JS_ATOM_default:
        hintNumber = JS_HINT_STRING;
        break;
    default:
        return context->ThrowTypeError("invalid hint");
    }
    return context->ToPrimitive(object, hintNumber | JS_HINT_FORCE_ORDINARY);
}

static JSValue js_date_getTimezoneOffset(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    // getTimezoneOffset()
    double v;

    if (context->ThisDateValue(&v, thisValue))
        return JS_EXCEPTION;
    if (isnan(v))
        return JS_NAN;
    else
        /* assuming -8.64e15 <= v <= -8.64e15 */
        return context->NewInt64(getTimezoneOffset((int64_t)trunc(v), context->runtime->pal));
}

static JSValue js_date_getTime(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    // getTime()
    double v;

    if (context->ThisDateValue(&v, thisValue))
        return JS_EXCEPTION;
    return context->NewFloat64(v);
}

static JSValue js_date_setTime(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    // setTime(v)
    double v;

    if (context->ThisDateValue(&v, thisValue) || context->ToFloat64(&v, argumentValues[0]))
        return JS_EXCEPTION;
    return JS_SetThisDateValue(context, thisValue, timeClip(v));
}

static JSValue js_date_setYear(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    // setYear(y)
    double y;
    JSValueConst arguments[1];

    if (context->ThisDateValue(&y, thisValue) || context->ToFloat64(&y, argumentValues[0]))
        return JS_EXCEPTION;
    y = +y;
    if (isfinite(y)) {
        y = trunc(y);
        if (y >= 0 && y < 100)
            y += 1900;
    }
    arguments[0] = context->NewFloat64(y);
    return setDateField(context, thisValue, 1, arguments, 0x011);
}

static JSValue js_date_toJSON(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    // toJSON(key)
    JSValue object, tv, method, rv;
    double d;

    rv = JS_EXCEPTION;
    tv = JS_UNDEFINED;

    object = context->ToObject(thisValue);
    tv = context->ToPrimitive(object, JS_HINT_NUMBER);
    if (JS_IsException(tv))
        goto exception;
    if (JS_IsNumber(tv)) {
        if (context->ToFloat64(&d, tv) < 0)
            goto exception;
        if (!isfinite(d)) {
            rv = JS_NULL;
            goto done;
        }
    }
    method = context->GetProperty(object, JS_ATOM_toISOString);
    if (JS_IsException(method))
        goto exception;
    if (!JS_IsFunction(context, method)) {
        context->ThrowTypeError("object needs toISOString method");
        context->FreeValue(method);
        goto exception;
    }
    rv = JS_CallFree(context, method, object, 0, NULL);
exception:
done:
    context->FreeValue(object);
    context->FreeValue(tv);
    return rv;
}

static const JSCFunctionListEntry jsDateFunctions[] = {
    JS_CFUNC_DEF("now", 0, js_Date_now ),
    JS_CFUNC_DEF("parse", 1, js_Date_parse ),
    JS_CFUNC_DEF("UTC", 7, js_Date_UTC ),
};

static const JSCFunctionListEntry jsDatePrototypeFunctions[] = {
    JS_CFUNC_DEF("valueOf", 0, js_date_getTime ),
    JS_CFUNC_MAGIC_DEF("toString", 0, getDateString, 0x13 ),
    JS_CFUNC_DEF("[Symbol.toPrimitive]", 1, js_date_Symbol_toPrimitive ),
    JS_CFUNC_MAGIC_DEF("toUTCString", 0, getDateString, 0x03 ),
    JS_ALIAS_DEF("toGMTString", "toUTCString" ),
    JS_CFUNC_MAGIC_DEF("toISOString", 0, getDateString, 0x23 ),
    JS_CFUNC_MAGIC_DEF("toDateString", 0, getDateString, 0x11 ),
    JS_CFUNC_MAGIC_DEF("toTimeString", 0, getDateString, 0x12 ),
    JS_CFUNC_MAGIC_DEF("toLocaleString", 0, getDateString, 0x33 ),
    JS_CFUNC_MAGIC_DEF("toLocaleDateString", 0, getDateString, 0x31 ),
    JS_CFUNC_MAGIC_DEF("toLocaleTimeString", 0, getDateString, 0x32 ),
    JS_CFUNC_DEF("getTimezoneOffset", 0, js_date_getTimezoneOffset ),
    JS_CFUNC_DEF("getTime", 0, js_date_getTime ),
    JS_CFUNC_MAGIC_DEF("getYear", 0, getDateField, 0x101 ),
    JS_CFUNC_MAGIC_DEF("getFullYear", 0, getDateField, 0x01 ),
    JS_CFUNC_MAGIC_DEF("getUTCFullYear", 0, getDateField, 0x00 ),
    JS_CFUNC_MAGIC_DEF("getMonth", 0, getDateField, 0x11 ),
    JS_CFUNC_MAGIC_DEF("getUTCMonth", 0, getDateField, 0x10 ),
    JS_CFUNC_MAGIC_DEF("getDate", 0, getDateField, 0x21 ),
    JS_CFUNC_MAGIC_DEF("getUTCDate", 0, getDateField, 0x20 ),
    JS_CFUNC_MAGIC_DEF("getHours", 0, getDateField, 0x31 ),
    JS_CFUNC_MAGIC_DEF("getUTCHours", 0, getDateField, 0x30 ),
    JS_CFUNC_MAGIC_DEF("getMinutes", 0, getDateField, 0x41 ),
    JS_CFUNC_MAGIC_DEF("getUTCMinutes", 0, getDateField, 0x40 ),
    JS_CFUNC_MAGIC_DEF("getSeconds", 0, getDateField, 0x51 ),
    JS_CFUNC_MAGIC_DEF("getUTCSeconds", 0, getDateField, 0x50 ),
    JS_CFUNC_MAGIC_DEF("getMilliseconds", 0, getDateField, 0x61 ),
    JS_CFUNC_MAGIC_DEF("getUTCMilliseconds", 0, getDateField, 0x60 ),
    JS_CFUNC_MAGIC_DEF("getDay", 0, getDateField, 0x71 ),
    JS_CFUNC_MAGIC_DEF("getUTCDay", 0, getDateField, 0x70 ),
    JS_CFUNC_DEF("setTime", 1, js_date_setTime ),
    JS_CFUNC_MAGIC_DEF("setMilliseconds", 1, setDateField, 0x671 ),
    JS_CFUNC_MAGIC_DEF("setUTCMilliseconds", 1, setDateField, 0x670 ),
    JS_CFUNC_MAGIC_DEF("setSeconds", 2, setDateField, 0x571 ),
    JS_CFUNC_MAGIC_DEF("setUTCSeconds", 2, setDateField, 0x570 ),
    JS_CFUNC_MAGIC_DEF("setMinutes", 3, setDateField, 0x471 ),
    JS_CFUNC_MAGIC_DEF("setUTCMinutes", 3, setDateField, 0x470 ),
    JS_CFUNC_MAGIC_DEF("setHours", 4, setDateField, 0x371 ),
    JS_CFUNC_MAGIC_DEF("setUTCHours", 4, setDateField, 0x370 ),
    JS_CFUNC_MAGIC_DEF("setDate", 1, setDateField, 0x231 ),
    JS_CFUNC_MAGIC_DEF("setUTCDate", 1, setDateField, 0x230 ),
    JS_CFUNC_MAGIC_DEF("setMonth", 2, setDateField, 0x131 ),
    JS_CFUNC_MAGIC_DEF("setUTCMonth", 2, setDateField, 0x130 ),
    JS_CFUNC_DEF("setYear", 1, js_date_setYear ),
    JS_CFUNC_MAGIC_DEF("setFullYear", 3, setDateField, 0x031 ),
    JS_CFUNC_MAGIC_DEF("setUTCFullYear", 3, setDateField, 0x030 ),
    JS_CFUNC_DEF("toJSON", 1, js_date_toJSON ),
};

JSValue JSContext::NewDate(double epochMilliseconds)
{
    JSContext *context = this;
    JSValue object = context->CreateFromConstructor(JS_UNDEFINED, JS_CLASS_DATE);
    if (JS_IsException(object))
        return JS_EXCEPTION;
    JS_SetObjectData(context, object, __JS_NewFloat64(context, timeClip(epochMilliseconds)));
    return object;
}

int JSContext::AddIntrinsicDate()
{
    JSContext *context = this;
    JSValue object;

    /* Date */
    object = context->NewCConstructor(JS_CLASS_DATE, CSTR("Date"),
                                    jsDateConstructor, 7, JS_CFUNC_constructor_or_func, 0,
                                    JS_UNDEFINED,
                                    jsDateFunctions, countof(jsDateFunctions),
                                    jsDatePrototypeFunctions, countof(jsDatePrototypeFunctions),
                                    0);
    if (JS_IsException(object))
        return -1;
    context->FreeValue(object);
    return 0;
}
