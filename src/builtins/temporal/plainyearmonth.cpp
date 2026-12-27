/*
 * QuickJS Temporal.PlainYearMonth implementation (minimal)
 */

#include <string.h>
#include <math.h>

#include "internal.h"
#include "util/cutils.h"
#include "temporal_private.h"

JSClassID jsPlainyearmonthClassId;

static void jsPlainyearmonthFinalizer(JSRuntime *runtime, JSValue value)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)JS_GetOpaque(value, jsPlainyearmonthClassId);
    if (s)
        runtime->Free(s);
}

static const JSClassDef jsPlainyearmonthClass = {
    "Temporal.PlainYearMonth",
    .finalizer = jsPlainyearmonthFinalizer,
};

static int plainYearMonthIsValidYearMonth(int year, int month)
{
    return month >= 1 && month <= 12 &&
           ((year > -271821 || (year == -271821 && month >= 4)) &&
            (year < 275760 || (year == 275760 && month <= 9)));
}

static JSValue jsCreatePlainyearmonthWithCalendar2(JSContext *context, JSValueConst new_target, int year, int month, int referenceISODay, CalendarType calendar)
{
    JSPlainYearMonthData *s;
    JSValue object;
    /* XXX: test the day too ? */
    if (!plainYearMonthIsValidYearMonth(year, month))
        return context->ThrowRangeError("invalid PlainYearMonth");
    s = (JSPlainYearMonthData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;
    s->isoYear = year;
    s->isoMonth = month;
    s->isoDay = referenceISODay;
    s->calendar = calendar;
    object = context->CreateFromConstructor(new_target, jsPlainyearmonthClassId);
    if (JS_IsException(object)) {
        jsFree(context, s);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(object, s);
    return object;
}

JSValue jsCreatePlainyearmonthWithCalendar(JSContext *context, int year, int month, int referenceISODay, CalendarType calendar)
{
    return jsCreatePlainyearmonthWithCalendar2(context, JS_UNDEFINED, year, month, referenceISODay, calendar);
}

static JSValue tiCreatePlainyearmonthFromFields(JSContext *context, TIPreparedFields *fields,
                                              int overflowConstrain)
{
    int year, month, dummyDay = 1;

    if (tiResolveDateFromFields(context, fields, overflowConstrain, &year, &month, &dummyDay, 0) < 0)
        return JS_EXCEPTION;

    /* Constrain/reject leap monthCode if year doesn't have the leap month */
    if (fields->calendar != CAL_ISO8601 && fields->calendar != CAL_GREGORY &&
        (fields->presentMask & TI_FIELD_MONTH_CODE) && fields->monthCodeHasL) {
        int resultMc, resultHasL;
        tiCalendarMonthToMonthCode(fields->calendar, year, month, &resultMc, &resultHasL);
        if (resultHasL != fields->monthCodeHasL) {
            if (!overflowConstrain)
                return context->ThrowRangeError("invalid PlainYearMonth");
            /* For Chinese/Dangi, fall back to regular month; Hebrew already resolved correctly */
            if (fields->calendar == CAL_CHINESE || fields->calendar == CAL_DANGI)
                month = fields->monthFromCode;
        }
    }

    {
        int isoY, isoM, isoDirect = 1;
        /* Convert calendar date to ISO for all non-ISO/non-Gregory calendars */
        tiCalendarDateToIso(fields->calendar, year, month, 1, &isoY, &isoM, &isoDirect);
        year = isoY;
        month = isoM;
        return jsCreatePlainyearmonthWithCalendar(context, year, month, isoDirect, fields->calendar);
    }
}

static int plainYearMonthToIntegerWithTruncation(JSContext *context, JSValueConst value, int *pres)
{
    double d;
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

/* Temporal.PlainYearMonth constructor */
static JSValue jsPlainyearmonthConstructor(JSContext *context, JSValueConst new_target,
                                              int argumentCount, JSValueConst *argumentValues)
{
    int year, month, day = 1;
    if (plainYearMonthToIntegerWithTruncation(context, argumentValues[0], &year) < 0)
        return JS_EXCEPTION;
    if (plainYearMonthToIntegerWithTruncation(context, argumentValues[1], &month) < 0)
        return JS_EXCEPTION;
    if (!plainYearMonthIsValidYearMonth(year, month))
        return context->ThrowRangeError("invalid PlainYearMonth");
    {
        CalendarType calendar = CAL_ISO8601;
        if (argumentCount > 2) {
            int calendarResult = tiValidateConstructorCalendar(context, argumentValues[2], &calendar);
            if (calendarResult < 0)
                return JS_EXCEPTION;
        }
        if (argumentCount > 3 && !JS_IsUndefined(argumentValues[3])) {
            if (plainYearMonthToIntegerWithTruncation(context, argumentValues[3], &day) < 0)
                return JS_EXCEPTION;
        }
        if (day < 1 || day > plainDateDaysInMonth(year, month))
            return context->ThrowRangeError("invalid PlainYearMonth");
        if (argumentCount <= 3 || JS_IsUndefined(argumentValues[3]))
            day = 1;
        return jsCreatePlainyearmonthWithCalendar2(context, new_target, year, month, day, calendar);
    }
}

/* Getters */
static JSValue jsPlainyearmonthGetYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainYearMonthGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(calendarY);
}

static JSValue jsPlainyearmonthGetMonth(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainYearMonthGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(calendarM);
}

static JSValue js_plainyearmonth_get_monthCode(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainYearMonthGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return tiGetMonthCode(context, s->calendar, calendarY, calendarM);
}

static JSValue js_plainyearmonth_get_calendarId(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewString(tiCalendarName(s->calendar));
}

static JSValue js_plainyearmonth_get_daysInMonth(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainYearMonthGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDaysInMonth(s->calendar, calendarY, calendarM));
}

static JSValue js_plainyearmonth_get_daysInYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainYearMonthGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDaysInYear(s->calendar, calendarY));
}

static JSValue js_plainyearmonth_get_inLeapYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainYearMonthGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewBool(tiCalendarIsLeapYear(s->calendar, calendarY));
}

static JSValue js_plainyearmonth_get_monthsInYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainYearMonthGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarMonthsInYear(s->calendar, calendarY));
    return context->NewInt32(12);
}

static JSValue js_plainyearmonth_get_referenceISODay(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewInt32(s->isoDay);
}

static int plainYearMonthDayOfWeek(int year, int month, int day)
{
    int a = (14 - month) / 12;
    int y = year - a;
    int m = month + 12 * a - 2;
    int d = (day + y + y / 4 - y / 100 + y / 400 + (31 * m) / 12) % 7;
    return (d == 0) ? 7 : d;
}

static void plainYearMonthIsoWeek(int year, int month, int day, int *weekYear, int *weekNumber)
{
    int dow = plainYearMonthDayOfWeek(year, month, day);
    int ordinal = plainDateDayOfYear(year, month, day);
    int thursdayOrdinal = ordinal + (4 - dow);
    int y = year;
    int daysInY = plainDateIsLeapYear(y) ? 366 : 365;
    if (thursdayOrdinal <= 0) {
        y = year - 1;
        daysInY = plainDateIsLeapYear(y) ? 366 : 365;
        thursdayOrdinal += daysInY;
    } else if (thursdayOrdinal > daysInY) {
        thursdayOrdinal -= daysInY;
        y = year + 1;
    }
    *weekYear = y;
    *weekNumber = (thursdayOrdinal - 1) / 7 + 1;
}

static JSValue jsPlainyearmonthGetEra(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    int calendarY, calendarM, calendarDirect;
    TIEra era;
    if (!s)
        return JS_EXCEPTION;
    if (s->calendar == CAL_ISO8601)
        return JS_UNDEFINED;
    int dummyEraYear;
    plainYearMonthGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    tiCalendarEraAndEraYear(s->calendar, s->isoYear, s->isoMonth, s->isoDay,
                                  calendarY, &era, &dummyEraYear);
    if (era != TI_ERA_UNKNOWN)
        return context->NewString(tiEraName(era));
    return JS_UNDEFINED;
}

static JSValue js_plainyearmonth_get_eraYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    int calendarY, calendarM, calendarDirect;
    TIEra era;
    int eraYear;
    if (!s)
        return JS_EXCEPTION;
    if (s->calendar == CAL_ISO8601)
        return JS_UNDEFINED;
    plainYearMonthGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    tiCalendarEraAndEraYear(s->calendar, s->isoYear, s->isoMonth, s->isoDay,
                                  calendarY, &era, &eraYear);
    if (era != TI_ERA_UNKNOWN)
        return context->NewInt32(eraYear);
    return JS_UNDEFINED;
}

static JSValue js_plainyearmonth_get_daysInWeek(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewInt32(7);
}

static JSValue js_plainyearmonth_get_dayOfWeek(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewInt32(plainYearMonthDayOfWeek(s->isoYear, s->isoMonth, s->isoDay));
}

static JSValue js_plainyearmonth_get_dayOfYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainYearMonthGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDayOfYear(s->calendar, calendarY, calendarM, calendarDirect));
}

static JSValue js_plainyearmonth_get_weekOfYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    int weekYear, weekNumber;
    if (!s)
        return JS_EXCEPTION;
    if (s->calendar != CAL_ISO8601)
        return JS_UNDEFINED;
    plainYearMonthIsoWeek(s->isoYear, s->isoMonth, s->isoDay, &weekYear, &weekNumber);
    return context->NewInt32(weekNumber);
}

static JSValue js_plainyearmonth_get_yearOfWeek(JSContext *context, JSValueConst thisValue)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    int weekYear, weekNumber;
    if (!s)
        return JS_EXCEPTION;
    if (s->calendar != CAL_ISO8601)
        return JS_UNDEFINED;
    plainYearMonthIsoWeek(s->isoYear, s->isoMonth, s->isoDay, &weekYear, &weekNumber);
    return context->NewInt64(weekYear);
}

static JSValue jsPlainyearmonthFrom(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues);

/* Temporal.PlainYearMonth.prototype.equals */
static JSValue jsPlainyearmonthEquals(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    (void)argumentCount;
    JSPlainYearMonthData *s, *other;
    JSValue otherValue;
    s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    if (!s)
        return JS_EXCEPTION;
    otherValue = jsPlainyearmonthFrom(context, JS_UNDEFINED, 1, argumentValues);
    if (JS_IsException(otherValue))
        return JS_EXCEPTION;
    other = (JSPlainYearMonthData*)JS_GetOpaque(otherValue, jsPlainyearmonthClassId);
    if (!other) {
        context->FreeValue(otherValue);
        return context->NewBool(0);
    }
    int eq = s->isoYear == other->isoYear && s->isoMonth == other->isoMonth && s->isoDay == other->isoDay &&
             s->calendar == other->calendar;
    context->FreeValue(otherValue);
    return context->NewBool(eq);
}

/* Temporal.PlainYearMonth.compare */
static JSValue jsPlainyearmonthCompare(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)thisValue;
    JSPlainYearMonthData *s1, *s2;
    JSValue v1, v2;
    int cmp;
    v1 = jsPlainyearmonthFrom(context, JS_UNDEFINED, 1, argumentValues);
    if (JS_IsException(v1))
        return JS_EXCEPTION;
    v2 = jsPlainyearmonthFrom(context, JS_UNDEFINED, 1, argumentValues + 1);
    if (JS_IsException(v2)) {
        context->FreeValue(v1);
        return JS_EXCEPTION;
    }
    s1 = (JSPlainYearMonthData*)JS_GetOpaque(v1, jsPlainyearmonthClassId);
    s2 = (JSPlainYearMonthData*)JS_GetOpaque(v2, jsPlainyearmonthClassId);
    if (!s1 || !s2) {
        context->FreeValue(v1);
        context->FreeValue(v2);
        return context->ThrowTypeError("compare arguments must be PlainYearMonth objects");
    }
    if (s1->isoYear != s2->isoYear)
        cmp = s1->isoYear < s2->isoYear ? -1 : 1;
    else if (s1->isoMonth != s2->isoMonth)
        cmp = s1->isoMonth < s2->isoMonth ? -1 : 1;
    else if (s1->isoDay != s2->isoDay)
        cmp = s1->isoDay < s2->isoDay ? -1 : 1;
    else
        cmp = 0;
    context->FreeValue(v1);
    context->FreeValue(v2);
    return context->NewInt32(cmp);
}

/* Format PlainYearMonth as ISO string */
static JSValue js_plainyearmonth_toString(JSContext *context, JSValueConst thisValue,
                                           int argumentCount, JSValueConst *argumentValues)
{
    JSPlainYearMonthData *s;
    char buffer[64];
    int calendarName = 0; /* 0=auto/never, 1=always, 2=critical */
    if (argumentCount >= 1 && tiValidateOptionsObject(context, argumentValues[0]) < 0)
        return JS_EXCEPTION;
    s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    if (!s)
        return JS_EXCEPTION;
    if (argumentCount > 0 && !JS_IsUndefined(argumentValues[0]) && !JS_IsNull(argumentValues[0])) {
        if (tiGetCalendarNameOption(context, argumentValues[0], &calendarName) < 0)
            return JS_EXCEPTION;
    }
    if (s->isoYear < 0)
        snprintf(buffer, sizeof(buffer), "-%06d-%02d", -s->isoYear, s->isoMonth);
    else if (s->isoYear >= 10000)
        snprintf(buffer, sizeof(buffer), "+%06d-%02d", s->isoYear, s->isoMonth);
    else
        snprintf(buffer, sizeof(buffer), "%04d-%02d", s->isoYear, s->isoMonth);
    if (calendarName == 1 || calendarName == 2 || s->calendar != CAL_ISO8601) {
        char daybuf[16];
        snprintf(daybuf, sizeof(daybuf), "-%02d", s->isoDay);
        pstrcat(buffer, sizeof(buffer), daybuf);
    }
    tiAppendCalendarAnnotation(buffer, sizeof(buffer), s->calendar, calendarName);
    return context->NewString(CString::FromArray(buffer));
}

static JSValue js_plainyearmonth_toJSON(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    return js_plainyearmonth_toString(context, thisValue, 0, NULL);
}

static JSValue js_plainyearmonth_toLocaleString(JSContext *context, JSValueConst thisValue,
                                                 int argumentCount, JSValueConst *argumentValues)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    if (!s)
        return JS_EXCEPTION;
    return ti_temporal_toLocaleString(context, thisValue, argumentCount, argumentValues, 1, js_plainyearmonth_toString);
}

static JSValue js_plainyearmonth_valueOf(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    (void)thisValue;
    return context->ThrowTypeError("cannot compare Temporal.PlainYearMonth with < or >");
}

/* Temporal.PlainYearMonth.prototype.with */
static JSValue jsPlainyearmonthWith(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSPlainYearMonthData *s;
    int calendarYear, calendarMonth;
    int originalCalendarYear, originalCalendarMonth, originalCalendarDay;
    int hasYearProperty = 0;
    int hasMonthCode = 0;
    int monthCodeValue = 0;
    int hasMonthCodeL = 0;
    int hasMonthProperty = 0;
    int overflowConstrain = 1;
    TIPreparedFields fields;
    s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    if (!s)
        return JS_EXCEPTION;
    plainYearMonthGetCalendarDate(s, &originalCalendarYear, &originalCalendarMonth, &originalCalendarDay);
    calendarYear = originalCalendarYear;
    calendarMonth = originalCalendarMonth;
    if (tiIsPartialTemporalObject(context, argumentValues[0]) < 0)
        return JS_EXCEPTION;
    if (tiPrepareCalendarFields(context, argumentValues[0],
                                    TI_FIELD_MONTH | TI_FIELD_MONTH_CODE |
                                    TI_FIELD_YEAR,
                                    0, 1, &fields, s->calendar) < 0)
        return JS_EXCEPTION;
    /* Merge fields with existing object in calendar space */
    if (fields.presentMask & TI_FIELD_MONTH) {
        hasMonthProperty = 1;
        calendarMonth = fields.month;
    }
    if (fields.presentMask & TI_FIELD_MONTH_CODE) {
        hasMonthCode = 1;
        monthCodeValue = fields.monthFromCode;
        hasMonthCodeL = fields.monthCodeHasL;
    }
    if (fields.presentMask & TI_FIELD_YEAR) {
        hasYearProperty = 1;
        calendarYear = (int)fields.year;
    }
    /* Validate options type */
    if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
        return JS_EXCEPTION;
    if (argumentCount >= 2 && !JS_IsUndefined(argumentValues[1])) {
        if (tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
            return JS_EXCEPTION;
    }
    /* era/eraYear processing */
    if (fields.presentMask & (TI_FIELD_ERA | TI_FIELD_ERA_YEAR)) {
        if (!tiCalendarRequiresEra(s->calendar))
            return context->ThrowTypeError("era and eraYear are invalid for this calendar");
        if (!(fields.presentMask & TI_FIELD_ERA) || !(fields.presentMask & TI_FIELD_ERA_YEAR))
            return context->ThrowTypeError("era and eraYear must both be present");
        {
            int eraCalendarYear;
            if (fields.era == TI_ERA_UNKNOWN || tiCalendarEraToCalendarYear(s->calendar, fields.era, (int)fields.eraYear, &eraCalendarYear) < 0)
                return context->ThrowRangeError("invalid era");
            if (hasYearProperty && calendarYear != eraCalendarYear)
                return context->ThrowRangeError("year and era/eraYear must agree");
            calendarYear = eraCalendarYear;
        }
    }
    /* monthCode processing */
    if (hasMonthCode) {
        if (!tiCalendarValidateMonthCode(s->calendar, monthCodeValue, hasMonthCodeL))
            return context->ThrowRangeError("monthCode is not valid for this calendar");
    }
    if (hasMonthCode && hasMonthProperty) {
        int resolvedMonth = tiCalendarMonthCodeToMonth(s->calendar, calendarYear, monthCodeValue, hasMonthCodeL);
        if (resolvedMonth >= 0 && resolvedMonth != calendarMonth)
            return context->ThrowRangeError("month and monthCode must agree");
    }
    if (hasMonthCode) {
        int resolvedMonth = tiCalendarMonthCodeToMonth(s->calendar, calendarYear, monthCodeValue, hasMonthCodeL);
        if (resolvedMonth < 0)
            return context->ThrowRangeError("monthCode is not valid for this calendar");
        calendarMonth = resolvedMonth;
    }
    /* If year changed but month not specified, recompute original monthCode */
    if (!hasMonthCode && !hasMonthProperty && calendarYear != originalCalendarYear) {
        int originalMc, originalHasL;
        int resultMc, resultHasL;
        tiCalendarMonthToMonthCode(s->calendar, originalCalendarYear, originalCalendarMonth, &originalMc, &originalHasL);
        int resolvedMonth = tiCalendarMonthCodeToMonth(s->calendar, calendarYear, originalMc, originalHasL);
        if (resolvedMonth < 0) {
            if (!overflowConstrain)
                return context->ThrowRangeError("invalid PlainYearMonth");
            resolvedMonth = tiCalendarMonthCodeToMonth(s->calendar, calendarYear, originalMc, 0);
        }
        calendarMonth = resolvedMonth;
        tiCalendarMonthToMonthCode(s->calendar, calendarYear, calendarMonth, &resultMc, &resultHasL);
        if (!overflowConstrain && (resultMc != originalMc || resultHasL != originalHasL))
            return context->ThrowRangeError("invalid PlainYearMonth");
    }
    /* Validate month */
    {
        int maximumMonth = tiCalendarMonthsInYear(s->calendar, calendarYear);
        if (calendarMonth < 1 || calendarMonth > maximumMonth) {
            if (!overflowConstrain)
                return context->ThrowRangeError("invalid PlainYearMonth");
            if (calendarMonth > maximumMonth)
                calendarMonth = maximumMonth;
            else if (calendarMonth < 1)
                calendarMonth = 1;
        }
    }
    {
        int isoY, isoM, isoDirect;
        tiCalendarDateToIso(s->calendar, calendarYear, calendarMonth, 1, &isoY, &isoM, &isoDirect);
        return jsCreatePlainyearmonthWithCalendar(context, isoY, isoM, isoDirect, s->calendar);
    }
}

static void plainYearMonthBalanceMonth(int *year, int *month, CalendarType cal)
{
    int maximumMonth;
    while (1) {
        maximumMonth = tiCalendarMonthsInYear(cal, *year);
        if (*month <= maximumMonth && *month >= 1)
            break;
        if (*month > maximumMonth) {
            *month -= maximumMonth;
            (*year)++;
        } else {
            (*year)--;
            maximumMonth = tiCalendarMonthsInYear(cal, *year);
            *month += maximumMonth;
        }
    }
}

static int plainYearMonthDurationHasLowerUnits(const JSDurationData *d)
{
    return d->weeks != 0 || d->days != 0 || d->hours != 0 || d->minutes != 0 ||
           d->seconds != 0 || d->milliseconds != 0 || d->microseconds.int128Value != 0 || d->nanoseconds.int128Value != 0;
}

static JSValue jsPlainyearmonthAddSubtract(JSContext *context, JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues, int isAdd)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    JSDurationData d = {0};
    int calendarYear, calendarMonth, calendarDay;
    int overflowConstrain = 1;
    int sign = isAdd ? 1 : -1;
    if (!s)
        return JS_EXCEPTION;
    if (jsToTemporalDuration(context, argumentValues[0], &d))
        return JS_EXCEPTION;
    if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
        return JS_EXCEPTION;
    if (argumentCount >= 2 && !JS_IsUndefined(argumentValues[1])) {
        if (tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
            return JS_EXCEPTION;
    }
    if (durationHasMixedSigns(&d))
        return context->ThrowRangeError("mixed-sign duration not allowed");
    if (durationIsOutOfRange(&d))
        return context->ThrowRangeError("duration out of range");
    if (plainYearMonthDurationHasLowerUnits(&d))
        return context->ThrowRangeError("duration contains units smaller than months");
    /* Convert ISO to calendar space for arithmetic */
    plainYearMonthGetCalendarDate(s, &calendarYear, &calendarMonth, &calendarDay);
    /* Check that base date is within ISO limits */
    if (!tiIsDateWithinIsoLimits(s->isoYear, s->isoMonth, s->isoDay))
        return context->ThrowRangeError("invalid PlainYearMonth");
    {
        int originalMc = 0, originalHasL = 0;
        tiCalendarMonthToMonthCode(s->calendar, calendarYear, calendarMonth, &originalMc, &originalHasL);
        calendarYear += sign * (int)d.years;
        calendarMonth = tiCalendarMonthCodeToMonth(s->calendar, calendarYear, originalMc, originalHasL);
        if (calendarMonth < 0) {
            if (!overflowConstrain)
                return context->ThrowRangeError("invalid PlainYearMonth");
            calendarMonth = tiCalendarMonthCodeToMonth(s->calendar, calendarYear, originalMc, 0);
        } else if (!overflowConstrain) {
            int resultMc, resultHasL;
            tiCalendarMonthToMonthCode(s->calendar, calendarYear, calendarMonth, &resultMc, &resultHasL);
            if (resultMc != originalMc || resultHasL != originalHasL)
                return context->ThrowRangeError("invalid PlainYearMonth");
        }
    }
    calendarMonth += sign * (int)d.months;
    plainYearMonthBalanceMonth(&calendarYear, &calendarMonth, s->calendar);
    {
        int dim = tiCalendarDaysInMonth(s->calendar, calendarYear, calendarMonth);
        if (calendarDay > dim) {
            if (!overflowConstrain)
                return context->ThrowRangeError("invalid PlainYearMonth");
            calendarDay = dim;
        }
    }
    {
        int isoY, isoM, isoDirect;
        tiCalendarDateToIso(s->calendar, calendarYear, calendarMonth, calendarDay, &isoY, &isoM, &isoDirect);
        return jsCreatePlainyearmonthWithCalendar(context, isoY, isoM, isoDirect, s->calendar);
    }
}

static JSValue jsPlainyearmonthDifference(JSContext *context, JSValueConst thisValue,
                                               int argumentCount, JSValueConst *argumentValues, int isUntil)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    JSValue otherValue;
    JSPlainYearMonthData *other;
    int64_t totalMonths;
    JSDurationData d = {0};
    TIUnit largestUnit = TI_UNIT_INVALID;
    TIUnit smallestUnit = TI_UNIT_INVALID;
    int64_t roundingIncrement = 1;
    TIRoundingMode roundingMode = ROUND_TRUNC;
    if (!s)
        return JS_EXCEPTION;
    otherValue = jsPlainyearmonthFrom(context, JS_UNDEFINED, 1, argumentValues);
    if (JS_IsException(otherValue))
        return JS_EXCEPTION;
    other = (JSPlainYearMonthData*)JS_GetOpaque(otherValue, jsPlainyearmonthClassId);
    if (!other) {
        context->FreeValue(otherValue);
        return context->ThrowTypeError("invalid PlainYearMonth");
    }
    if (s->calendar != other->calendar) {
        context->FreeValue(otherValue);
        return context->ThrowRangeError("calendars must be the same");
    }
    int otherIsoYear = other->isoYear;
    int otherIsoMonth = other->isoMonth;
    int otherIsoDay = other->isoDay;
    context->FreeValue(otherValue);
    {
        int sCalendarY, sCalendarM, sCalendarDirect;
        int oCalendarY, oCalendarM, oCalendarDirect;
        plainYearMonthGetCalendarDate(s, &sCalendarY, &sCalendarM, &sCalendarDirect);
        tiIsoToCalendarDate(s->calendar, otherIsoYear, otherIsoMonth, otherIsoDay, &oCalendarY, &oCalendarM, &oCalendarDirect);
        totalMonths = (int64_t)((jsInt128T)(oCalendarY - sCalendarY) * 12 + (oCalendarM - sCalendarM));
        if (totalMonths != 0) {
            int64_t days1 = plainDateTimeToOrdinalDays(s->isoYear, s->isoMonth, 1);
            int64_t days2 = plainDateTimeToOrdinalDays(otherIsoYear, otherIsoMonth, 1);
            int64_t epochDays1 = days1 - 719162;
            int64_t epochDays2 = days2 - 719162;
            if (epochDays1 < -100000001LL || epochDays1 > 100000001LL ||
                epochDays2 < -100000001LL || epochDays2 > 100000001LL)
                return context->ThrowRangeError("outside representable range");
        }
    }
    if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
        return JS_EXCEPTION;
    if (argumentCount >= 2 && !JS_IsUndefined(argumentValues[1])) {
        if (tiParseUnitOption(context, argumentValues[1], CSTR("largestUnit"), &largestUnit, TI_UNIT_OPT_ALLOW_UNDEFINED | TI_UNIT_OPT_ALLOW_AUTO, TI_UNIT_INVALID) < 0)
            return JS_EXCEPTION;
        if (tiGetRoundingIncrementOption(context, argumentValues[1], &roundingIncrement) < 0)
            return JS_EXCEPTION;
        if (tiGetRoundingModeOptionDefault(context, argumentValues[1], &roundingMode, ROUND_TRUNC) < 0)
            return JS_EXCEPTION;
        if (tiParseUnitOption(context, argumentValues[1], CSTR("smallestUnit"), &smallestUnit, TI_UNIT_OPT_ALLOW_UNDEFINED, TI_UNIT_INVALID) < 0)
            return JS_EXCEPTION;
        /* Validate unit restrictions */
        if (largestUnit != TI_UNIT_INVALID && largestUnit != TI_UNIT_AUTO &&
            largestUnit != TI_UNIT_YEAR && largestUnit != TI_UNIT_MONTH) {
            return context->ThrowRangeError("invalid largestUnit");
        }
        if (smallestUnit != TI_UNIT_INVALID && smallestUnit != TI_UNIT_YEAR &&
            smallestUnit != TI_UNIT_MONTH) {
            return context->ThrowRangeError("invalid smallestUnit");
        }
    }
    if (largestUnit == TI_UNIT_INVALID || largestUnit == TI_UNIT_AUTO)
        largestUnit = TI_UNIT_YEAR;
    if (smallestUnit == TI_UNIT_INVALID)
        smallestUnit = TI_UNIT_MONTH;
    if (smallestUnit < largestUnit) {
        return context->ThrowRangeError("invalid unit combination");
    }
    {
        int sCalendarY, sCalendarM, sCalendarDirect;
        int oCalendarY, oCalendarM, oCalendarDirect;
        int sMc, sHasL, oMc, oHasL;
        plainYearMonthGetCalendarDate(s, &sCalendarY, &sCalendarM, &sCalendarDirect);
        tiIsoToCalendarDate(s->calendar, otherIsoYear, otherIsoMonth, otherIsoDay, &oCalendarY, &oCalendarM, &oCalendarDirect);
        tiCalendarMonthToMonthCode(s->calendar, sCalendarY, sCalendarM, &sMc, &sHasL);
        tiCalendarMonthToMonthCode(s->calendar, oCalendarY, oCalendarM, &oMc, &oHasL);
        if ((largestUnit == TI_UNIT_YEAR || largestUnit == TI_UNIT_MONTH) &&
            (s->calendar == CAL_CHINESE || s->calendar == CAL_DANGI || s->calendar == CAL_HEBREW)) {
            tiCalendarDateUntilWithMonthcode(s->calendar,
                sCalendarY, sCalendarM, 1, sMc, 1, sHasL,
                oCalendarY, oCalendarM, 1, oMc, 1, oHasL,
                largestUnit,
                &d.years, &d.months, NULL, NULL);
        } else if (s->calendar != CAL_ISO8601 && s->calendar != CAL_GREGORY) {
            tiCalendarDateUntil(s->calendar,
                sCalendarY, sCalendarM, 1,
                oCalendarY, oCalendarM, 1,
                largestUnit,
                &d.years, &d.months, NULL, NULL);
        } else {
            tiIsoCalendarDateUntil(s->isoYear, s->isoMonth, 1,
                                        otherIsoYear, otherIsoMonth, 1,
                                        largestUnit,
                                        &d.years, &d.months, NULL, NULL);
        }
        if (smallestUnit != TI_UNIT_MONTH || roundingIncrement != 1) {
            TIRoundingMode rm = isUntil ? roundingMode : tiNegateRoundingMode(roundingMode);
            if (tiRoundIsoDateDuration(context,
                                            s->isoYear, s->isoMonth, 1,
                                            otherIsoYear, otherIsoMonth, 1,
                                            0, 0,
                                            d.years, d.months, 0, 0,
                                            largestUnit, smallestUnit,
                                            roundingIncrement, rm,
                                            1,
                                            FALSE,
                                            &d.years, &d.months, &d.weeks, &d.days) < 0)
                return JS_EXCEPTION;
        }
    }
    if (!isUntil) {
        d.years = -d.years;
        d.months = -d.months;
    }
    return jsCreateDuration(context, &d);
}

static JSValue js_plainyearmonth_toPlainDate(JSContext *context, JSValueConst thisValue,
                                               int argumentCount, JSValueConst *argumentValues)
{
    JSPlainYearMonthData *s = (JSPlainYearMonthData*)context->GetOpaque2(thisValue, jsPlainyearmonthClassId);
    int day;
    int overflowConstrain = 1;
    if (!s)
        return JS_EXCEPTION;
    if (!JS_IsObject(argumentValues[0]))
        return context->ThrowTypeError("toPlainDate argument must be an object");
    /* Read options if provided */
    if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
        return JS_EXCEPTION;
    if (argumentCount >= 2 && !JS_IsUndefined(argumentValues[1])) {
        if (tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
            return JS_EXCEPTION;
    }
    {
        JSValue v = context->GetPropertyStr(argumentValues[0], CSTR("day"));
        if (JS_IsUndefined(v)) {
            return context->ThrowTypeError("missing required property day");
        }
        {
            double d;
            if (context->ToFloat64(&d, v) < 0) {
                context->FreeValue(v);
                return JS_EXCEPTION;
            }
            context->FreeValue(v);
            if (!isfinite(d))
                return context->ThrowRangeError("invalid day");
            day = (int)d;
        }
    }
    {
        int calendarY, calendarM, calendarDirect;
        int isoY, isoM, isoDirect;
        plainYearMonthGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
        {
            int dim = tiCalendarDaysInMonth(s->calendar, calendarY, calendarM);
            if (day < 1 || day > dim) {
                if (!overflowConstrain)
                    return context->ThrowRangeError("invalid PlainDate");
                if (day > dim)
                    day = dim;
                else if (day < 1)
                    day = 1;
            }
        }
        tiCalendarDateToIso(s->calendar, calendarY, calendarM, day, &isoY, &isoM, &isoDirect);
        return jsCreatePlaindateWithCalendar(context, isoY, isoM, isoDirect, s->calendar);
    }
}

/* Temporal.PlainYearMonth.from */
static JSValue jsPlainyearmonthFrom(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    JSValue value;
    int overflowConstrain = 1; /* default is constrain */
    value = argumentValues[0];
    if (JS_IsObject(value)) {
        JSPlainYearMonthData *s = (JSPlainYearMonthData*)JS_GetOpaque(value, jsPlainyearmonthClassId);
        if (s) {
            if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                return JS_EXCEPTION;
            return jsCreatePlainyearmonthWithCalendar(context, s->isoYear, s->isoMonth, s->isoDay, s->calendar);
        }
        {
            TIPreparedFields fields;
            uint32_t fieldMask = TI_FIELD_YEAR | TI_FIELD_MONTH | TI_FIELD_MONTH_CODE;
            CalendarType cal = CAL_ISO8601;
            if (tiResolveCalendarFromObject(context, value, &cal) < 0)
                return JS_EXCEPTION;
            if (tiPrepareCalendarFields(context, value, fieldMask, 0, 0, &fields, cal) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                return JS_EXCEPTION;
            return tiCreatePlainyearmonthFromFields(context, &fields, overflowConstrain);
        }
    }
    if (JS_IsString(value)) {
        const char *str = context->ToCString(value);
        TISODateTimeParseResult r;
        if (!str)
            return JS_EXCEPTION;
        if (tiParseIsoDatetimeString(context, str, &r, TI_PARSE_DEFAULT) < 0) {
            context->FreeCString(str);
            return context->ThrowRangeError("invalid PlainYearMonth string");
        }
        context->FreeCString(str);
        if (!r.hasDate && !r.hasYearmonth)
            return context->ThrowRangeError("invalid PlainYearMonth string");
        if (r.hasUtc)
            return context->ThrowRangeError("invalid PlainYearMonth string");
        if (r.hasTimeZoneOffset && !r.hasTime)
            return context->ThrowRangeError("invalid PlainYearMonth string");
        {
            CalendarType cal = r.hasCalendar ? r.calendar : CAL_ISO8601;
            if (cal == CAL_UNKNOWN)
                return context->ThrowRangeError("invalid calendar ID");
            if (!plainYearMonthIsValidYearMonth(r.year, r.month))
                return context->ThrowRangeError("invalid PlainYearMonth");
            /* YYYY-MM format is only valid with iso8601 calendar */
            if (!r.hasDate && cal != CAL_ISO8601)
                return context->ThrowRangeError("invalid PlainYearMonth string");
            /* Validate options AFTER string parsing */
            if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                return JS_EXCEPTION;
            if (cal == CAL_ISO8601 || cal == CAL_GREGORY) {
                return jsCreatePlainyearmonthWithCalendar(context, r.year, r.month, 1, cal);
            } else {
                /* For non-ISO calendars, perform ISO->calendar->ISO with day=1
                   to determine referenceISODay */
                int calendarY, calendarM, calendarDirect, isoY, isoM, isoDirect;
                tiIsoToCalendarDate(cal, r.year, r.month, r.hasDate ? r.day : 1, &calendarY, &calendarM, &calendarDirect);
                /* Override day to 1 for year-month */
                calendarDirect = 1;
                if (tiCalendarDateToIso(cal, calendarY, calendarM, calendarDirect, &isoY, &isoM, &isoDirect) < 0)
                    return context->ThrowRangeError("invalid PlainYearMonth");
                return jsCreatePlainyearmonthWithCalendar(context, isoY, isoM, isoDirect, cal);
            }
        }
    }
    return context->ThrowTypeError("unsupported argument type for Temporal.PlainYearMonth.from");
}

static const JSCFunctionListEntry jsPlainyearmonthPrototypeFunctions[] = {
    JS_CGETSET_DEF("year", jsPlainyearmonthGetYear, NULL),
    JS_CGETSET_DEF("month", jsPlainyearmonthGetMonth, NULL),
    JS_CGETSET_DEF("monthCode", js_plainyearmonth_get_monthCode, NULL),
    JS_CGETSET_DEF("calendarId", js_plainyearmonth_get_calendarId, NULL),
    JS_CGETSET_DEF("daysInMonth", js_plainyearmonth_get_daysInMonth, NULL),
    JS_CGETSET_DEF("daysInYear", js_plainyearmonth_get_daysInYear, NULL),
    JS_CGETSET_DEF("inLeapYear", js_plainyearmonth_get_inLeapYear, NULL),
    JS_CGETSET_DEF("monthsInYear", js_plainyearmonth_get_monthsInYear, NULL),
    JS_CGETSET_DEF("referenceISODay", js_plainyearmonth_get_referenceISODay, NULL),
    JS_CGETSET_DEF("era", jsPlainyearmonthGetEra, NULL),
    JS_CGETSET_DEF("eraYear", js_plainyearmonth_get_eraYear, NULL),
    JS_CGETSET_DEF("daysInWeek", js_plainyearmonth_get_daysInWeek, NULL),
    JS_CGETSET_DEF("dayOfWeek", js_plainyearmonth_get_dayOfWeek, NULL),
    JS_CGETSET_DEF("dayOfYear", js_plainyearmonth_get_dayOfYear, NULL),
    JS_CGETSET_DEF("weekOfYear", js_plainyearmonth_get_weekOfYear, NULL),
    JS_CGETSET_DEF("yearOfWeek", js_plainyearmonth_get_yearOfWeek, NULL),
    JS_CFUNC_MAGIC_DEF("add", 1, jsPlainyearmonthAddSubtract, 1),
    JS_CFUNC_MAGIC_DEF("subtract", 1, jsPlainyearmonthAddSubtract, 0),
    JS_CFUNC_MAGIC_DEF("until", 1, jsPlainyearmonthDifference, 1),
    JS_CFUNC_MAGIC_DEF("since", 1, jsPlainyearmonthDifference, 0),
    JS_CFUNC_DEF("equals", 1, jsPlainyearmonthEquals),
    JS_CFUNC_DEF("toString", 0, js_plainyearmonth_toString),
    JS_CFUNC_DEF("toJSON", 0, js_plainyearmonth_toJSON),
    JS_CFUNC_DEF("toLocaleString", 0, js_plainyearmonth_toLocaleString),
    JS_CFUNC_DEF("toPlainDate", 1, js_plainyearmonth_toPlainDate),
    JS_CFUNC_DEF("with", 1, jsPlainyearmonthWith),
    JS_CFUNC_DEF("valueOf", 0, js_plainyearmonth_valueOf),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Temporal.PlainYearMonth", JS_PROP_CONFIGURABLE),
};

static const JSCFunctionListEntry jsPlainyearmonthStaticFunctions[] = {
    JS_CFUNC_DEF("from", 1, jsPlainyearmonthFrom),
    JS_CFUNC_DEF("compare", 2, jsPlainyearmonthCompare),
};

int jsAddPlainyearmonth(JSContext *context, JSValue temporalObject)
{
    JSValue constructor;
    
    JS_NewClassID(&jsPlainyearmonthClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsPlainyearmonthClassId, &jsPlainyearmonthClass);
    
    constructor = context->NewCConstructor((int)jsPlainyearmonthClassId, CSTR("PlainYearMonth"),
                               (JSCFunction *)jsPlainyearmonthConstructor, 2,
                               JS_CFUNC_constructor, 0,
                               JS_UNDEFINED,
                               jsPlainyearmonthStaticFunctions, countof(jsPlainyearmonthStaticFunctions),
                               jsPlainyearmonthPrototypeFunctions, countof(jsPlainyearmonthPrototypeFunctions),
                               JS_NEW_CTOR_NO_GLOBAL);
    if (JS_IsException(constructor))
        return -1;
    if (context->DefinePropertyValueStr(temporalObject, CSTR("PlainYearMonth"), constructor,
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
        return -1;
    return 0;
}
