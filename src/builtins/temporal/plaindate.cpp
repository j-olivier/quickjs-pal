/*
 * QuickJS Temporal.PlainDate implementation (minimal)
 */

#include <string.h>
#include <math.h>

#include "internal.h"
#include "util/cutils.h"
#include "temporal_private.h"

JSClassID jsPlaindateClassId;

static void jsPlaindateFinalizer(JSRuntime *runtime, JSValue value)
{
    JSPlainDateData *s = (JSPlainDateData*)JS_GetOpaque(value, jsPlaindateClassId);
    if (s)
        runtime->Free(s);
}

static const JSClassDef jsPlaindateClass = {
    "Temporal.PlainDate",
    .finalizer = jsPlaindateFinalizer,
};

static JSValue jsCreatePlaindateWithCalendar2(JSContext *context, JSValueConst new_target, int year, int month, int day, CalendarType calendar)
{
    if (!tiIsDateWithinIsoLimits(year, month, day))
        return context->ThrowRangeError("PlainDate out of range");
    {
        JSPlainDateData *s;
        JSValue object;
        s = (JSPlainDateData*)jsMallocz(context, sizeof(*s));
        if (!s)
            return JS_EXCEPTION;
        s->year = year;
        s->month = month;
        s->day = day;
        s->calendar = calendar;
        object = context->CreateFromConstructor(new_target, jsPlaindateClassId);
        if (JS_IsException(object)) {
            jsFree(context, s);
            return JS_EXCEPTION;
        }
        JS_SetOpaque(object, s);
        return object;
    }
}

JSValue jsCreatePlaindateWithCalendar(JSContext *context, int year, int month, int day, CalendarType calendar)
{
    return jsCreatePlaindateWithCalendar2(context, JS_UNDEFINED, year, month, day, calendar);
}

JSValue jsCreatePlaindate(JSContext *context, int year, int month, int day)
{
    return jsCreatePlaindateWithCalendar(context, year, month, day, CAL_ISO8601);
}

JSValue tiCreatePlaindateFromFields(JSContext *context, TIPreparedFields *fields,
                                         int overflowConstrain)
{
    int year, month, day, isoY, isoM, isoDirect;

    if (tiResolveDateFromFields(context, fields, overflowConstrain, &year, &month, &day, 1) < 0)
        return JS_EXCEPTION;
    tiCalendarDateToIso(fields->calendar, year, month, day, &isoY, &isoM, &isoDirect);
    return jsCreatePlaindateWithCalendar(context, isoY, isoM, isoDirect, fields->calendar);
}

int plainDateIsLeapYear(int year)
{
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

int plainDateDaysInMonth(int year, int month)
{
    static const int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (month < 1 || month > 12)
        return 30; /* fail safe */
    if (month == 2 && plainDateIsLeapYear(year))
        return 29;
    return days[month - 1];
}

int plainDateIsValidDate(int year, int month, int day)
{
    if (month < 1 || month > 12)
        return 0;
    if (day < 1 || day > plainDateDaysInMonth(year, month))
        return 0;
    return 1;
}

/* Convert stored ISO date to calendar date for the object's calendar */
static void plainDateGetCalendarDate(JSPlainDateData *s, int *calendarYear, int *calendarMonth, int *calendarDay)
{
    tiIsoToCalendarDate(s->calendar, s->year, s->month, s->day, calendarYear, calendarMonth, calendarDay);
}

static int plainDateIsValidDateForCalendar(int year, int month, int day, CalendarType cal)
{
    int maximumMonth = tiCalendarMonthsInYear(cal, year);
    if (month < 1 || month > maximumMonth)
        return 0;
    {
        int dim = tiCalendarDaysInMonth(cal, year, month);
        if (day < 1 || day > dim)
            return 0;
    }
    return 1;
}

static int plainDateToIntegerWithTruncation(JSContext *context, JSValueConst value, int *pres)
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

/* Temporal.PlainDate constructor */
static JSValue jsPlaindateConstructor(JSContext *context, JSValueConst new_target,
                                         int argumentCount, JSValueConst *argumentValues)
{
    int year, month, day;
    CalendarType calendar = CAL_ISO8601;
    if (plainDateToIntegerWithTruncation(context, argumentValues[0], &year) < 0)
        return JS_EXCEPTION;
    if (plainDateToIntegerWithTruncation(context, argumentValues[1], &month) < 0)
        return JS_EXCEPTION;
    if (plainDateToIntegerWithTruncation(context, argumentValues[2], &day) < 0)
        return JS_EXCEPTION;
    if (!plainDateIsValidDate(year, month, day))
        return context->ThrowRangeError("invalid PlainDate");
    calendar = CAL_ISO8601;
    if (argumentCount > 3) {
        if (tiValidateConstructorCalendar(context, argumentValues[3], &calendar) < 0)
            return JS_EXCEPTION;
    }
    return jsCreatePlaindateWithCalendar2(context, new_target, year, month, day, calendar);
}

/* Getters */
/* Getters */
enum {
    PLAINDATE_YEAR = 0,
    PLAINDATE_MONTH,
    PLAINDATE_DAY,
};

static JSValue jsPlaindateGetField(JSContext *context, JSValueConst thisValue, int magic)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    int calendarYear, calendarMonth, calendarDay;
    if (!s)
        return JS_EXCEPTION;
    plainDateGetCalendarDate(s, &calendarYear, &calendarMonth, &calendarDay);
    switch (magic) {
    case PLAINDATE_YEAR: return context->NewInt32(calendarYear);
    case PLAINDATE_MONTH: return context->NewInt32(calendarMonth);
    case PLAINDATE_DAY: return context->NewInt32(calendarDay);
    default: return JS_UNDEFINED;
    }
}

static JSValue js_plaindate_get_monthCode(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    int calendarYear, calendarMonth, calendarDay;
    if (!s)
        return JS_EXCEPTION;
    plainDateGetCalendarDate(s, &calendarYear, &calendarMonth, &calendarDay);
    return tiGetMonthCode(context, s->calendar, calendarYear, calendarMonth);
}

static JSValue js_plaindate_get_calendarId(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewString(tiCalendarName(s->calendar));
}

static JSValue jsPlaindateGetEra(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    int eraYear;
    TIEra era;
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainDateGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    tiCalendarEraAndEraYear(s->calendar, s->year, s->month, s->day, calendarY, &era, &eraYear);
    if (era != TI_ERA_UNKNOWN)
        return context->NewString(tiEraName(era));
    return JS_UNDEFINED;
}

static JSValue js_plaindate_get_eraYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    int eraYear;
    TIEra era;
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainDateGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    tiCalendarEraAndEraYear(s->calendar, s->year, s->month, s->day, calendarY, &era, &eraYear);
    if (era != TI_ERA_UNKNOWN)
        return context->NewInt32(eraYear);
    return JS_UNDEFINED;
}

static int plainDateDayOfWeek(int year, int month, int day)
{
    int a = (14 - month) / 12;
    int y = year - a;
    int m = month + 12 * a - 2;
    int d = (day + y + floorDiv32(y, 4) - floorDiv32(y, 100) + floorDiv32(y, 400) + (31 * m) / 12) % 7;
    if (d <= 0)
        d += 7;
    return d;
}

int plainDateDayOfYear(int year, int month, int day)
{
    int doy = day;
    int i;
    for (i = 1; i < month; i++)
        doy += tiIsoMonthDays[i];
    if (month > 2 && plainDateIsLeapYear(year))
        doy++;
    return doy;
}

static void plainDateIsoWeek(int year, int month, int day, int *weekYear, int *weekNumber)
{
    int dow = plainDateDayOfWeek(year, month, day);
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

static JSValue js_plaindate_get_inLeapYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainDateGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewBool(tiCalendarIsLeapYear(s->calendar, calendarY));
}

static JSValue js_plaindate_get_daysInMonth(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainDateGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDaysInMonth(s->calendar, calendarY, calendarM));
}

static JSValue js_plaindate_get_daysInYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainDateGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDaysInYear(s->calendar, calendarY));
}

static JSValue js_plaindate_get_daysInWeek(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewInt32(7);
}

static JSValue js_plaindate_get_monthsInYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainDateGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarMonthsInYear(s->calendar, calendarY));
}

static JSValue js_plaindate_get_dayOfYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainDateGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDayOfYear(s->calendar, calendarY, calendarM, calendarDirect));
}

static JSValue js_plaindate_get_dayOfWeek(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewInt32(plainDateDayOfWeek(s->year, s->month, s->day));
}

static JSValue js_plaindate_get_weekOfYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    int weekYear, weekNumber;
    if (!s)
        return JS_EXCEPTION;
    if (s->calendar != CAL_ISO8601)
        return JS_UNDEFINED;
    plainDateIsoWeek(s->year, s->month, s->day, &weekYear, &weekNumber);
    return context->NewInt32(weekNumber);
}

static JSValue js_plaindate_get_yearOfWeek(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    int weekYear, weekNumber;
    if (!s)
        return JS_EXCEPTION;
    if (s->calendar != CAL_ISO8601)
        return JS_UNDEFINED;
    plainDateIsoWeek(s->year, s->month, s->day, &weekYear, &weekNumber);
    return context->NewInt64(weekYear);
}

static JSValue jsPlaindateFrom(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues);

/* Temporal.PlainDate.prototype.equals */
static JSValue jsPlaindateEquals(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    (void)argumentCount;
    JSPlainDateData *s, *other;
    JSValue otherValue;
    s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    if (!s)
        return JS_EXCEPTION;
    if (JS_IsNumber(argumentValues[0]) || JS_IsUndefined(argumentValues[0]) || JS_IsNull(argumentValues[0]) ||
        JS_IsBool(argumentValues[0]) || context->IsBigInt(argumentValues[0]))
        return context->ThrowTypeError("invalid PlainDate");
    otherValue = jsPlaindateFrom(context, JS_UNDEFINED, 1, argumentValues);
    if (JS_IsException(otherValue))
        return JS_EXCEPTION;
    other = (JSPlainDateData*)JS_GetOpaque(otherValue, jsPlaindateClassId);
    if (!other) {
        context->FreeValue(otherValue);
        return context->NewBool(0);
    }
    {
        int result = s->year == other->year && s->month == other->month && s->day == other->day &&
                  s->calendar == other->calendar;
        context->FreeValue(otherValue);
        return context->NewBool(result);
    }
}

/* Temporal.PlainDate.compare */
static JSValue jsPlaindateCompare(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)thisValue;
    JSPlainDateData *s1, *s2;
    JSValue v1, v2;
    int cmp;
    v1 = jsPlaindateFrom(context, JS_UNDEFINED, 1, argumentValues);
    if (JS_IsException(v1))
        return JS_EXCEPTION;
    v2 = jsPlaindateFrom(context, JS_UNDEFINED, 1, argumentValues + 1);
    if (JS_IsException(v2)) {
        context->FreeValue(v1);
        return JS_EXCEPTION;
    }
    s1 = (JSPlainDateData*)JS_GetOpaque(v1, jsPlaindateClassId);
    s2 = (JSPlainDateData*)JS_GetOpaque(v2, jsPlaindateClassId);
    if (!s1 || !s2) {
        context->FreeValue(v1);
        context->FreeValue(v2);
        return context->ThrowTypeError("compare arguments must be PlainDate objects");
    }
    if (s1->year != s2->year)
        cmp = s1->year < s2->year ? -1 : 1;
    else if (s1->month != s2->month)
        cmp = s1->month < s2->month ? -1 : 1;
    else if (s1->day != s2->day)
        cmp = s1->day < s2->day ? -1 : 1;
    else
        cmp = 0;
    context->FreeValue(v1);
    context->FreeValue(v2);
    return context->NewInt32(cmp);
}

/* Format PlainDate as ISO string */
static JSValue js_plaindate_toString(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSPlainDateData *s;
    char buffer[64];
    int calendarName = 0; /* 0=auto, 1=always, 2=critical, 3=never */
    if (argumentCount >= 1 && tiValidateOptionsObject(context, argumentValues[0]) < 0)
        return JS_EXCEPTION;
    s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    if (!s)
        return JS_EXCEPTION;
    if (argumentCount >= 1 && JS_IsObject(argumentValues[0])) {
        if (tiGetCalendarNameOption(context, argumentValues[0], &calendarName) < 0)
            return JS_EXCEPTION;
    }
    {
        int fy = s->year, fm = s->month, functionDefinition = s->day;
        if (fy < 0)
            snprintf(buffer, sizeof(buffer), "-%06d-%02d-%02d", -fy, fm, functionDefinition);
        else if (fy >= 10000)
            snprintf(buffer, sizeof(buffer), "+%06d-%02d-%02d", fy, fm, functionDefinition);
        else
            snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", fy, fm, functionDefinition);
    }
    tiAppendCalendarAnnotation(buffer, sizeof(buffer), s->calendar, calendarName);
    return context->NewString(CString::FromArray(buffer));
}

static JSValue js_plaindate_toJSON(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    return js_plaindate_toString(context, thisValue, 0, NULL);
}

static JSValue js_plaindate_toLocaleString(JSContext *context, JSValueConst thisValue,
                                            int argumentCount, JSValueConst *argumentValues)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    if (!s)
        return JS_EXCEPTION;
    return ti_temporal_toLocaleString(context, thisValue, argumentCount, argumentValues, 1, js_plaindate_toString);
}

static JSValue js_plaindate_valueOf(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    (void)thisValue;
    return context->ThrowTypeError("cannot compare Temporal.PlainDate with < or >");
}

/* Temporal.PlainDate.prototype.with */
static JSValue jsPlaindateWith(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    JSPlainDateData *s;
    int year, month, day;
    int originalCalendarYear, originalCalendarMonth, originalCalendarDay;
    JSValue value;
    int overflowConstrain = 1; /* default is constrain */
    int monthCodeIsoError = 0;
    int monthConflictError = 0;
    int hasMonth = 0;
    int hasYearProperty = 0;
    int withMonthCode = 0;
    int withHasMonthCode = 0;
    int withHasL = 0;
    TIPreparedFields fields;
    s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    if (!s)
        return JS_EXCEPTION;
    tiIsoToCalendarDate(s->calendar, s->year, s->month, s->day, &originalCalendarYear, &originalCalendarMonth, &originalCalendarDay);
    year = originalCalendarYear;
    month = originalCalendarMonth;
    day = originalCalendarDay;
    value = argumentValues[0];
    if (tiIsPartialTemporalObject(context, value) < 0)
        return JS_EXCEPTION;
    if (tiPrepareCalendarFields(context, value,
                                    TI_FIELD_DAY | TI_FIELD_MONTH | TI_FIELD_MONTH_CODE |
                                    TI_FIELD_YEAR,
                                    0, 1, &fields, s->calendar) < 0)
        return JS_EXCEPTION;
    /* Merge fields with existing object */
    if (fields.presentMask & TI_FIELD_DAY) {
        day = fields.day;
    }
    if (fields.presentMask & TI_FIELD_MONTH) {
        hasMonth = 1;
        month = fields.month;
    }
    if (fields.presentMask & TI_FIELD_YEAR) {
        hasYearProperty = 1;
        year = (int)fields.year;
        if (s->calendar == CAL_ISO8601 && (year < -271821 || year > 275760))
            return context->ThrowRangeError("year out of range");
    }
    /* era/eraYear processing */
    if (fields.presentMask & (TI_FIELD_ERA | TI_FIELD_ERA_YEAR)) {
        if (!tiCalendarRequiresEra(s->calendar))
            return context->ThrowTypeError("era and eraYear are invalid for this calendar");
        if (!(fields.presentMask & TI_FIELD_ERA) || !(fields.presentMask & TI_FIELD_ERA_YEAR))
            return context->ThrowTypeError("era and eraYear must both be present");
        {
            int calendarYearFromEra;
            if (fields.era == TI_ERA_UNKNOWN || tiCalendarEraToCalendarYear(s->calendar, fields.era, (int)fields.eraYear, &calendarYearFromEra) < 0)
                return context->ThrowRangeError("invalid era");
            if (hasYearProperty) {
                if (year != calendarYearFromEra)
                    return context->ThrowRangeError("year and era/eraYear must agree");
            }
            year = calendarYearFromEra;
        }
    }
    /* monthCode processing */
    if (fields.presentMask & TI_FIELD_MONTH_CODE) {
        withHasMonthCode = 1;
        withMonthCode = fields.monthFromCode;
        withHasL = fields.monthCodeHasL;
        if (s->calendar == CAL_ISO8601 || s->calendar == CAL_GREGORY) {
            if (withMonthCode < 1 || withMonthCode > 12 || withHasL)
                monthCodeIsoError = 1;
            else if (hasMonth && month != withMonthCode)
                monthConflictError = 1;
            else
                month = withMonthCode;
        } else {
            int resolvedMonth = tiCalendarMonthCodeToMonth(s->calendar, year, withMonthCode, withHasL);
            if (resolvedMonth < 0)
                return context->ThrowRangeError("monthCode is not valid for this calendar");
            if (hasMonth && month != resolvedMonth)
                monthConflictError = 1;
            else
                month = resolvedMonth;
        }
    }
    /* Validate options object type */
    if (argumentCount >= 2 && !JS_IsUndefined(argumentValues[1])) {
        if (tiValidateOptionsObject(context, argumentValues[1]) < 0)
            return JS_EXCEPTION;
        if (tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
            return JS_EXCEPTION;
    }
    if (monthCodeIsoError)
        return context->ThrowRangeError("monthCode is not valid for ISO 8601 calendar");
    if (monthConflictError)
        return context->ThrowRangeError("month and monthCode conflict");
    /* If monthCode was preserved from source but year changed, re-resolve */
    if (!withHasMonthCode && !hasMonth && year != originalCalendarYear) {
        int originalMc, originalHasL;
        int resultMc, resultHasL;
        tiCalendarMonthToMonthCode(s->calendar, originalCalendarYear, originalCalendarMonth, &originalMc, &originalHasL);
        {
            int resolvedMonth = tiCalendarMonthCodeToMonth(s->calendar, year, originalMc, originalHasL);
            if (resolvedMonth < 0) {
                if (!overflowConstrain)
                    return context->ThrowRangeError("invalid PlainDate");
                resolvedMonth = tiCalendarMonthCodeToMonth(s->calendar, year, originalMc, 0);
            }
            month = resolvedMonth;
        }
        tiCalendarMonthToMonthCode(s->calendar, year, month, &resultMc, &resultHasL);
        if (!overflowConstrain && (resultMc != originalMc || resultHasL != originalHasL))
            return context->ThrowRangeError("invalid PlainDate");
    }
    if (!plainDateIsValidDateForCalendar(year, month, day, s->calendar)) {
        if (!overflowConstrain)
            return context->ThrowRangeError("invalid PlainDate");
        /* Constrain month and day */
        {
            int maximumMonth = tiCalendarMonthsInYear(s->calendar, year);
            if (month < 1)
                month = 1;
            else if (month > maximumMonth)
                month = maximumMonth;
        }
        {
            int dim = tiCalendarDaysInMonth(s->calendar, year, month);
            if (day > dim)
                day = dim;
            else if (day < 1)
                day = 1;
        }
    }
    {
        int isoY, isoM, isoDirect;
        tiCalendarDateToIso(s->calendar, year, month, day, &isoY, &isoM, &isoDirect);
        year = isoY; month = isoM; day = isoDirect;
    }
    {
        JSValue object = jsCreatePlaindateWithCalendar(context, year, month, day, s->calendar);
        return object;
    }
}

static int plainDateBalanceMonth(int *year, int *month, CalendarType cal)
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
    return 0;
}

static int plainDateBalanceDate(int *year, int *month, int *day, CalendarType cal)
{
    int dim;
    plainDateBalanceMonth(year, month, cal);
    while (*day > (dim = tiCalendarDaysInMonth(cal, *year, *month))) {
        *day -= dim;
        (*month)++;
        if (*month > tiCalendarMonthsInYear(cal, *year)) {
            *month = 1;
            (*year)++;
        }
    }
    while (*day < 1) {
        (*month)--;
        if (*month < 1) {
            (*year)--;
            *month = tiCalendarMonthsInYear(cal, *year);
        }
        dim = tiCalendarDaysInMonth(cal, *year, *month);
        *day += dim;
    }
    return 0;
}

static JSValue jsPlaindateAddSubtract(JSContext *context, JSValueConst thisValue,
                                           int argumentCount, JSValueConst *argumentValues, int isAdd)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    JSDurationData d = {0};
    int year, month, day;
    int overflowConstrain = 1;
    jsInt128T totalNanoseconds;
    int64_t dayDelta;
    int sign = isAdd ? 1 : -1;
    if (!s)
        return JS_EXCEPTION;
    if (jsToTemporalDuration(context, argumentValues[0], &d))
        return JS_EXCEPTION;
    if (durationHasMixedSigns(&d))
        return context->ThrowRangeError("mixed-sign duration not allowed");
    if (durationIsOutOfRange(&d))
        return context->ThrowRangeError("duration out of range");
    if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
        return JS_EXCEPTION;
    if (argumentCount >= 2 && !JS_IsUndefined(argumentValues[1])) {
        if (tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
            return JS_EXCEPTION;
    }
    year = s->year;
    month = s->month;
    day = s->day;
    {
        int originalMc = 0, originalHasL = 0;
        tiIsoToCalendarDate(s->calendar, s->year, s->month, s->day, &year, &month, &day);
        tiCalendarMonthToMonthCode(s->calendar, year, month, &originalMc, &originalHasL);
        year = year + sign * (int)d.years;
        month = tiCalendarMonthCodeToMonth(s->calendar, year, originalMc, originalHasL);
        if (month < 0) {
            if (!overflowConstrain)
                return context->ThrowRangeError("invalid PlainDate");
            month = tiCalendarMonthCodeToMonth(s->calendar, year, originalMc, 0);
        } else if (!overflowConstrain) {
            int resultMc, resultHasL;
            tiCalendarMonthToMonthCode(s->calendar, year, month, &resultMc, &resultHasL);
            if (resultMc != originalMc || resultHasL != originalHasL)
                return context->ThrowRangeError("invalid PlainDate");
        }
    }
    month += sign * (int)d.months;
    plainDateBalanceMonth(&year, &month, s->calendar);
    {
        int dim = tiCalendarDaysInMonth(s->calendar, year, month);
        if (day > dim) {
            if (!overflowConstrain)
                return context->ThrowRangeError("invalid PlainDate");
            day = dim;
        }
    }
    day += sign * (int)(d.weeks * 7 + d.days);
    /* Balance smaller time units into days */
    totalNanoseconds = tiDurationTimeFieldsToNanoseconds(&d);
    dayDelta = (int64_t)(totalNanoseconds / 86400000000000LL);
    day += sign * (int)dayDelta;
    plainDateBalanceDate(&year, &month, &day, s->calendar);
    {
        int isoY, isoM, isoDirect;
        tiCalendarDateToIso(s->calendar, year, month, day, &isoY, &isoM, &isoDirect);
        year = isoY; month = isoM; day = isoDirect;
    }
    return jsCreatePlaindateWithCalendar(context, year, month, day, s->calendar);
}

static JSValue jsPlaindateDifference(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues, int isUntil)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    JSValue otherValue;
    JSPlainDateData *other;
    int otherYear, otherMonth, otherDay;
    JSDurationData d = {0};
    TIUnit largestUnit = TI_UNIT_INVALID;
    TIUnit smallestUnit = TI_UNIT_INVALID;
    int64_t roundingIncrement = 1;
    TIRoundingMode roundingMode = ROUND_TRUNC;
    if (!s)
        return JS_EXCEPTION;
    otherValue = jsPlaindateFrom(context, JS_UNDEFINED, 1, argumentValues);
    if (JS_IsException(otherValue))
        return JS_EXCEPTION;
    other = (JSPlainDateData*)JS_GetOpaque(otherValue, jsPlaindateClassId);
    if (!other) {
        context->FreeValue(otherValue);
        return context->ThrowTypeError("invalid PlainDate");
    }
    if (s->calendar != other->calendar) {
        context->FreeValue(otherValue);
        return context->ThrowRangeError("calendars must be the same");
    }
    otherYear = other->year;
    otherMonth = other->month;
    otherDay = other->day;
    if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0) {
        context->FreeValue(otherValue);
        return JS_EXCEPTION;
    }
    if (argumentCount >= 2 && !JS_IsUndefined(argumentValues[1])) {
        if (tiParseUnitOption(context, argumentValues[1], CSTR("largestUnit"), &largestUnit, TI_UNIT_OPT_ALLOW_UNDEFINED | TI_UNIT_OPT_ALLOW_AUTO, TI_UNIT_INVALID) < 0) {
            context->FreeValue(otherValue);
            return JS_EXCEPTION;
        }
        if (tiGetRoundingIncrementOption(context, argumentValues[1], &roundingIncrement) < 0) {
            context->FreeValue(otherValue);
            return JS_EXCEPTION;
        }
        if (tiGetRoundingModeOptionDefault(context, argumentValues[1], &roundingMode, ROUND_TRUNC) < 0) {
            context->FreeValue(otherValue);
            return JS_EXCEPTION;
        }
        if (tiParseUnitOption(context, argumentValues[1], CSTR("smallestUnit"), &smallestUnit, TI_UNIT_OPT_ALLOW_UNDEFINED, TI_UNIT_INVALID) < 0) {
            context->FreeValue(otherValue);
            return JS_EXCEPTION;
        }
        /* Validate unit restrictions */
        if (largestUnit != TI_UNIT_INVALID && largestUnit != TI_UNIT_AUTO &&
            largestUnit != TI_UNIT_YEAR && largestUnit != TI_UNIT_MONTH &&
            largestUnit != TI_UNIT_WEEK && largestUnit != TI_UNIT_DAY) {
            context->FreeValue(otherValue);
            return context->ThrowRangeError("invalid largestUnit");
        }
        if (smallestUnit != TI_UNIT_INVALID && smallestUnit != TI_UNIT_YEAR &&
            smallestUnit != TI_UNIT_MONTH && smallestUnit != TI_UNIT_WEEK &&
            smallestUnit != TI_UNIT_DAY) {
            context->FreeValue(otherValue);
            return context->ThrowRangeError("invalid smallestUnit");
        }
    }
    context->FreeValue(otherValue);
    if (smallestUnit == TI_UNIT_INVALID)
        smallestUnit = TI_UNIT_DAY;
    if (largestUnit == TI_UNIT_INVALID || largestUnit == TI_UNIT_AUTO)
        largestUnit = (smallestUnit < TI_UNIT_DAY) ? smallestUnit : TI_UNIT_DAY;

    if (largestUnit > smallestUnit) {
        return context->ThrowRangeError("invalid unit combination");
    }

    /* Compute monthCode for Chinese/Dangi/Hebrew */
    int sMc = 0, sHasL = 0, sHasMc = 0;
    int oMc = 0, oHasL = 0, oHasMc = 0;
    int sCalendarY = s->year, sCalendarM = s->month, sCalendarDirect = s->day;
    int oCalendarY = otherYear, oCalendarM = otherMonth, oCalendarDirect = otherDay;
    if (s->calendar == CAL_CHINESE || s->calendar == CAL_DANGI || s->calendar == CAL_HEBREW) {
        tiIsoToCalendarDate(s->calendar, s->year, s->month, s->day, &sCalendarY, &sCalendarM, &sCalendarDirect);
        tiIsoToCalendarDate(s->calendar, otherYear, otherMonth, otherDay, &oCalendarY, &oCalendarM, &oCalendarDirect);
        tiCalendarMonthToMonthCode(s->calendar, sCalendarY, sCalendarM, &sMc, &sHasL);
        sHasMc = 1;
        tiCalendarMonthToMonthCode(s->calendar, oCalendarY, oCalendarM, &oMc, &oHasL);
        oHasMc = 1;
    }

    if ((largestUnit == TI_UNIT_YEAR || largestUnit == TI_UNIT_MONTH) &&
        (s->calendar == CAL_CHINESE || s->calendar == CAL_DANGI || s->calendar == CAL_HEBREW) &&
        sHasMc && oHasMc) {
        tiCalendarDateUntilWithMonthcode(s->calendar,
            sCalendarY, sCalendarM, sCalendarDirect, sMc, sHasMc, sHasL,
            oCalendarY, oCalendarM, oCalendarDirect, oMc, oHasMc, oHasL,
            largestUnit,
            &d.years, &d.months, &d.weeks, &d.days);
    } else if ((largestUnit == TI_UNIT_YEAR || largestUnit == TI_UNIT_MONTH) &&
               s->calendar != CAL_ISO8601 && s->calendar != CAL_GREGORY &&
               s->calendar != CAL_BUDDHIST && s->calendar != CAL_ROC && s->calendar != CAL_JAPANESE) {
        if (s->calendar != CAL_CHINESE && s->calendar != CAL_DANGI && s->calendar != CAL_HEBREW) {
            tiIsoToCalendarDate(s->calendar, s->year, s->month, s->day, &sCalendarY, &sCalendarM, &sCalendarDirect);
            tiIsoToCalendarDate(s->calendar, otherYear, otherMonth, otherDay, &oCalendarY, &oCalendarM, &oCalendarDirect);
        }
        tiCalendarDateUntil(s->calendar,
            sCalendarY, sCalendarM, sCalendarDirect,
            oCalendarY, oCalendarM, oCalendarDirect,
            largestUnit,
            &d.years, &d.months, &d.weeks, &d.days);
    } else if ((largestUnit == TI_UNIT_WEEK || largestUnit == TI_UNIT_DAY) &&
               s->calendar != CAL_ISO8601 && s->calendar != CAL_GREGORY &&
               s->calendar != CAL_CHINESE && s->calendar != CAL_DANGI && s->calendar != CAL_HEBREW &&
               s->calendar != CAL_BUDDHIST && s->calendar != CAL_ROC && s->calendar != CAL_JAPANESE) {
        tiIsoToCalendarDate(s->calendar, s->year, s->month, s->day, &sCalendarY, &sCalendarM, &sCalendarDirect);
        tiIsoToCalendarDate(s->calendar, otherYear, otherMonth, otherDay, &oCalendarY, &oCalendarM, &oCalendarDirect);
        tiCalendarDateUntil(s->calendar,
            sCalendarY, sCalendarM, sCalendarDirect,
            oCalendarY, oCalendarM, oCalendarDirect,
            largestUnit,
            &d.years, &d.months, &d.weeks, &d.days);
    } else {
        tiIsoCalendarDateUntil(s->year, s->month, s->day,
                                    otherYear, otherMonth, otherDay,
                                    largestUnit,
                                    &d.years, &d.months, &d.weeks, &d.days);
    }
    if (smallestUnit != TI_UNIT_DAY || roundingIncrement != 1) {
        TIRoundingMode rm = isUntil ? roundingMode : tiNegateRoundingMode(roundingMode);
        if (smallestUnit == TI_UNIT_DAY) {
            /* For PlainDate, day is not a calendar unit; just round the day count */
            d.days = tiRoundToIncrement(d.days, roundingIncrement, rm);
        } else {
            if (tiRoundIsoDateDuration(context,
                                            s->year, s->month, s->day,
                                            otherYear, otherMonth, otherDay,
                                            0, 0,
                                            d.years, d.months, d.weeks, d.days,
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
        d.weeks = -d.weeks;
        d.days = -d.days;
    }
    return jsCreateDuration(context, &d);
}

static JSValue js_plaindate_toZonedDateTime(JSContext *context, JSValueConst thisValue,
                                            int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    JSTimeSpec ts;
    const char *timeZone = "UTC";
    char timeZoneBuffer[64] = "UTC";
    int64_t timeZoneOffsetNanoseconds = 0;
    int hour = 0, minute = 0, second = 0, ms = 0, us = 0, ns = 0;
    if (!s)
        return JS_EXCEPTION;
    int has_plainTime = 0;
    if (JS_IsString(argumentValues[0])) {
        const char *str = context->ToCString(argumentValues[0]);
        if (!str)
            return JS_EXCEPTION;
        {
            int64_t offsetNanoseconds = 0;
            int returnValue = tiParseTemporalTimezoneString(str, &offsetNanoseconds);
            if (returnValue < 0) {
                context->FreeCString(str);
                return context->ThrowRangeError("invalid time zone");
            }
            if (tiCanonicalizeTimezoneIdentifier(str, offsetNanoseconds, timeZoneBuffer, sizeof(timeZoneBuffer)) < 0) {
                context->FreeCString(str);
                return context->ThrowRangeError("unsupported time zone");
            }
            timeZoneOffsetNanoseconds = offsetNanoseconds;
        }
        timeZone = timeZoneBuffer;
        context->FreeCString(str);
    } else if (JS_IsObject(argumentValues[0])) {
        JSValue v = context->GetPropertyStr(argumentValues[0], CSTR("timeZone"));
        if (JS_IsException(v))
            return JS_EXCEPTION;
        if (JS_IsUndefined(v)) {
            context->FreeValue(v);
            return context->ThrowTypeError("missing timeZone");
        }
        if (!JS_IsString(v) && !JS_IsObject(v)) {
            context->FreeValue(v);
            return context->ThrowTypeError("timeZone must be a string or object");
        }
        if (JS_IsString(v)) {
            const char *str = context->ToCString(v);
            if (!str) {
                context->FreeValue(v);
                return JS_EXCEPTION;
            }
            {
                int64_t offsetNanoseconds = 0;
                int returnValue = tiParseTemporalTimezoneString(str, &offsetNanoseconds);
                if (returnValue < 0) {
                    context->FreeCString(str);
                    context->FreeValue(v);
                    return context->ThrowRangeError("invalid time zone");
                }
                if (tiCanonicalizeTimezoneIdentifier(str, offsetNanoseconds, timeZoneBuffer, sizeof(timeZoneBuffer)) < 0) {
                    context->FreeCString(str);
                    context->FreeValue(v);
                    return context->ThrowRangeError("unsupported time zone");
                }
                timeZoneOffsetNanoseconds = offsetNanoseconds;
            }
            timeZone = timeZoneBuffer;
            context->FreeCString(str);
        } else {
            /* Object timezone: not supported yet */
            context->FreeValue(v);
            return context->ThrowTypeError("unsupported time zone argument");
        }
        context->FreeValue(v);
        v = context->GetPropertyStr(argumentValues[0], CSTR("plainTime"));
        if (JS_IsException(v))
            return JS_EXCEPTION;
        if (!JS_IsUndefined(v)) {
            has_plainTime = 1;
            JSPlainTimeData *pt = (JSPlainTimeData*)JS_GetOpaque(v, jsPlaintimeClassId);
            if (pt) {
                hour = pt->hour;
                minute = pt->minute;
                second = pt->second;
                ms = pt->millisecond;
                us = pt->microsecond;
                ns = pt->nanosecond;
            } else {
                JSValue plainTimeValue = jsPlaintimeFrom(context, JS_UNDEFINED, 1, &v);
                if (JS_IsException(plainTimeValue)) {
                    context->FreeValue(v);
                    return JS_EXCEPTION;
                }
                pt = (JSPlainTimeData*)JS_GetOpaque(plainTimeValue, jsPlaintimeClassId);
                if (pt) {
                    hour = pt->hour;
                    minute = pt->minute;
                    second = pt->second;
                    ms = pt->millisecond;
                    us = pt->microsecond;
                    ns = pt->nanosecond;
                }
                context->FreeValue(plainTimeValue);
            }
            context->FreeValue(v);
        }
    } else {
        return context->ThrowTypeError("unsupported time zone argument");
    }
    {
        int64_t days = plainDateTimeToOrdinalDays(s->year, s->month, s->day);
        int64_t epochDays = days - 719162; /* days before 1970 */
        int64_t epochSecond = epochDays * 86400LL;
        epochSecond += hour * 3600LL + minute * 60LL + second;
        ts.secs = epochSecond;
        ts.nsecs = (uint32_t)(ms * 1000000 + us * 1000 + ns);
    }
    {
        int timeZoneId = tiTimeZoneFindId(timeZone);
        if (timeZoneId >= 0) {
            if (has_plainTime) {
                /* Object with plainTime: use compatible disambiguation */
                int64_t utcSecond;
                int offset_sec;
                if (tiTimeZoneLocalToUtc(timeZoneId, ts.secs, 2, &utcSecond, &offset_sec) < 0)
                    return context->ThrowRangeError("multiple instants found");
                ts.secs = utcSecond;
            } else {
                /* String or object without plainTime: use startOfDay semantics */
                int64_t utcSecond;
                int offset_sec;
                if (tiTimeZoneLocalToUtc(timeZoneId, ts.secs, 0, &utcSecond, &offset_sec) < 0)
                    return context->ThrowRangeError("multiple instants found");
                if (utcSecond + tiTimeZoneOffsetAtSecond(timeZoneId, utcSecond) == ts.secs) {
                    ts.secs = utcSecond;
                } else {
                    /* Gap at midnight: return next transition after (midnight - 1 day) */
                    int64_t nextTrans = tiTimeZoneNextTransitionSecond(timeZoneId, ts.secs - 86400LL);
                    if (nextTrans != INT64_MIN) {
                        ts.secs = nextTrans;
                    } else {
                        ts.secs = utcSecond;
                    }
                }
            }
        } else {
            int64_t offset_sec = timeZoneOffsetNanoseconds / 1000000000LL;
            int offsetNanosecond = (int)(timeZoneOffsetNanoseconds % 1000000000LL);
            ts.secs -= offset_sec;
            {
                int64_t newNanosecond = (int64_t)ts.nsecs - offsetNanosecond;
                if (newNanosecond < 0) {
                    newNanosecond += 1000000000;
                    ts.secs -= 1;
                } else if (newNanosecond >= 1000000000) {
                    newNanosecond -= 1000000000;
                    ts.secs += 1;
                }
                ts.nsecs = (uint32_t)newNanosecond;
            }
        }
    }
    return jsCreateZoneddatetime(context, &ts, timeZone, s->calendar);
}

static JSValue js_plaindate_toPlainDateTime(JSContext *context, JSValueConst thisValue,
                                            int argumentCount, JSValueConst *argumentValues)
{
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    int hour = 0, minute = 0, second = 0, ms = 0, us = 0, ns = 0;
    if (!s)
        return JS_EXCEPTION;
    if (argumentCount >= 1 && !JS_IsUndefined(argumentValues[0])) {
        JSPlainTimeData *pt = (JSPlainTimeData*)JS_GetOpaque(argumentValues[0], jsPlaintimeClassId);
        if (pt) {
            hour = pt->hour;
            minute = pt->minute;
            second = pt->second;
            ms = pt->millisecond;
            us = pt->microsecond;
            ns = pt->nanosecond;
        } else if (JS_GetOpaque(argumentValues[0], jsPlaindatetimeClassId)) {
            JSPlainDateTimeData *pdt = (JSPlainDateTimeData*)JS_GetOpaque(argumentValues[0], jsPlaindatetimeClassId);
            hour = pdt->hour;
            minute = pdt->minute;
            second = pdt->second;
            ms = pdt->millisecond;
            us = pdt->microsecond;
            ns = pdt->nanosecond;
        } else if (JS_GetOpaque(argumentValues[0], jsZoneddatetimeClassId)) {
            JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(argumentValues[0], jsZoneddatetimeClassId);
            int64_t epochSecond = zdt->ts.secs;
            int epochNanosecond = (int)zdt->ts.nsecs;
            {
                int64_t offsetNanoseconds = 0;
                int returnValue = tiParseTemporalTimezoneString(zdt->timeZone, &offsetNanoseconds);
                if (returnValue == 0) {
                    int64_t offset_sec = offsetNanoseconds / 1000000000LL;
                    int offsetNanosecond = (int)(offsetNanoseconds % 1000000000LL);
                    epochSecond += offset_sec;
                    epochNanosecond += offsetNanosecond;
                    if (epochNanosecond >= 1000000000) {
                        epochNanosecond -= 1000000000;
                        epochSecond += 1;
                    } else if (epochNanosecond < 0) {
                        epochNanosecond += 1000000000;
                        epochSecond -= 1;
                    }
                }
            }
            {
                int64_t y;
                int mo, d;
                tiEpochSecondToDate(epochSecond, &y, &mo, &d, &hour, &minute, &second);
                ms = epochNanosecond / 1000000;
                us = (epochNanosecond % 1000000) / 1000;
                ns = epochNanosecond % 1000;
            }
        } else {
            JSValue plainTimeValue = jsPlaintimeFrom(context, JS_UNDEFINED, 1, argumentValues);
            if (JS_IsException(plainTimeValue))
                return plainTimeValue;
            {
                JSPlainTimeData *pt2 = (JSPlainTimeData*)JS_GetOpaque(plainTimeValue, jsPlaintimeClassId);
                if (pt2) {
                    hour = pt2->hour;
                    minute = pt2->minute;
                    second = pt2->second;
                    ms = pt2->millisecond;
                    us = pt2->microsecond;
                    ns = pt2->nanosecond;
                }
            }
            context->FreeValue(plainTimeValue);
        }
    }
    return jsCreatePlaindatetimeWithCalendar(context, s->year, s->month, s->day,
                                   hour, minute, second, ms, us, ns, s->calendar);
}

static JSValue js_plaindate_toPlainYearMonth(JSContext *context, JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    int referenceDay;
    if (!s)
        return JS_EXCEPTION;
    referenceDay = (s->calendar == CAL_ISO8601 || s->calendar == CAL_GREGORY) ? 1 : s->day;
    return jsCreatePlainyearmonthWithCalendar(context, s->year, s->month, referenceDay, s->calendar);
}

static JSValue js_plaindate_toPlainMonthDay(JSContext *context, JSValueConst thisValue,
                                            int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    int referenceYear;
    if (!s)
        return JS_EXCEPTION;
    referenceYear = (s->calendar == CAL_ISO8601 || s->calendar == CAL_GREGORY) ? 1972 : s->year;
    return jsCreatePlainmonthdayWithCalendar(context, referenceYear, s->month, s->day, s->calendar);
}

static JSValue js_plaindate_withCalendar(JSContext *context, JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSPlainDateData *s = (JSPlainDateData*)context->GetOpaque2(thisValue, jsPlaindateClassId);
    JSPlainDateData *t;
    JSValue object;
    CalendarType cal;
    if (!s)
        return JS_EXCEPTION;
    if (tiResolveCalendarValue(context, argumentValues[0], &cal) < 0)
        return JS_EXCEPTION;
    t = (JSPlainDateData*)jsMallocz(context, sizeof(*t));
    if (!t)
        return JS_EXCEPTION;
    *t = *s;
    t->calendar = cal;
    object = context->NewObjectClass((int)jsPlaindateClassId);
    if (JS_IsException(object)) {
        jsFree(context, t);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(object, t);
    return object;
}

static JSValue jsPlaindateFrom(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    JSValue value;
    int overflowConstrain = 1;
    value = argumentValues[0];
    if (JS_IsObject(value)) {
        JSPlainDateData *s = (JSPlainDateData*)JS_GetOpaque(value, jsPlaindateClassId);
        if (s) {
            if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                return JS_EXCEPTION;
            return jsCreatePlaindateWithCalendar(context, s->year, s->month, s->day, s->calendar);
        }
        {
            JSPlainDateTimeData *pdt = (JSPlainDateTimeData*)JS_GetOpaque(value, jsPlaindatetimeClassId);
            if (pdt) {
                int year = pdt->year, month = pdt->month, day = pdt->day;
                if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                    return JS_EXCEPTION;
                if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                    return JS_EXCEPTION;
                if (pdt->calendar != CAL_ISO8601 && pdt->calendar != CAL_GREGORY)
                    tiCalendarDateToIso(pdt->calendar, pdt->year, pdt->month, pdt->day, &year, &month, &day);
                return jsCreatePlaindateWithCalendar(context, year, month, day, pdt->calendar);
            }
        }
        {
            JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(value, jsZoneddatetimeClassId);
            if (zdt) {
                int64_t year;
                int month, day, hour, minute, second;
                if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                    return JS_EXCEPTION;
                if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                    return JS_EXCEPTION;
                tiEpochSecondToDate(zdt->ts.secs, &year, &month, &day, &hour, &minute, &second);
                return jsCreatePlaindateWithCalendar(context, (int)year, month, day, zdt->calendar);
            }
        }
        {
            TIPreparedFields fields;
            uint32_t fieldMask = TI_FIELD_YEAR | TI_FIELD_MONTH | TI_FIELD_MONTH_CODE |
                                  TI_FIELD_DAY;
            CalendarType cal = CAL_ISO8601;
            if (tiResolveCalendarFromObject(context, value, &cal) < 0)
                return JS_EXCEPTION;
            if (tiPrepareCalendarFields(context, value, fieldMask, 0, 0, &fields, cal) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                return JS_EXCEPTION;
            return tiCreatePlaindateFromFields(context, &fields, overflowConstrain);
        }
    }
    if (JS_IsString(value)) {
        const char *str = context->ToCString(value);
        TISODateTimeParseResult r;
        if (!str)
            return JS_EXCEPTION;
        if (tiParseIsoDatetimeString(context, str, &r, TI_PARSE_DEFAULT) < 0) {
            context->FreeCString(str);
            return context->ThrowRangeError("invalid PlainDate string");
        }
        context->FreeCString(str);
        if (!r.hasDate)
            return context->ThrowRangeError("invalid PlainDate string");
        if (r.hasUtc)
            return context->ThrowRangeError("invalid PlainDate string");
        if (r.hasTimeZoneOffset && !r.hasTime)
            return context->ThrowRangeError("invalid PlainDate string");
        {
            CalendarType cal = r.hasCalendar ? r.calendar : CAL_ISO8601;
            if (cal == CAL_UNKNOWN)
                return context->ThrowRangeError("invalid calendar ID");
            /* String contains ISO fields; store them directly */
            if (!plainDateIsValidDate(r.year, r.month, r.day))
                return context->ThrowRangeError("invalid PlainDate");
            /* Validate options AFTER successful string parse */
            if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                return JS_EXCEPTION;
            if (!overflowConstrain && !plainDateIsValidDate(r.year, r.month, r.day))
                return context->ThrowRangeError("invalid PlainDate");
            return jsCreatePlaindateWithCalendar(context, r.year, r.month, r.day, cal);
        }
    }
    return context->ThrowTypeError("unsupported argument type for Temporal.PlainDate.from");
}

static const JSCFunctionListEntry jsPlaindatePrototypeFunctions[] = {
    JS_CGETSET_MAGIC_DEF("year", jsPlaindateGetField, NULL, PLAINDATE_YEAR),
    JS_CGETSET_MAGIC_DEF("month", jsPlaindateGetField, NULL, PLAINDATE_MONTH),
    JS_CGETSET_DEF("monthCode", js_plaindate_get_monthCode, NULL),
    JS_CGETSET_MAGIC_DEF("day", jsPlaindateGetField, NULL, PLAINDATE_DAY),
    JS_CGETSET_DEF("calendarId", js_plaindate_get_calendarId, NULL),
    JS_CGETSET_DEF("era", jsPlaindateGetEra, NULL),
    JS_CGETSET_DEF("eraYear", js_plaindate_get_eraYear, NULL),
    JS_CGETSET_DEF("inLeapYear", js_plaindate_get_inLeapYear, NULL),
    JS_CGETSET_DEF("daysInMonth", js_plaindate_get_daysInMonth, NULL),
    JS_CGETSET_DEF("daysInYear", js_plaindate_get_daysInYear, NULL),
    JS_CGETSET_DEF("daysInWeek", js_plaindate_get_daysInWeek, NULL),
    JS_CGETSET_DEF("monthsInYear", js_plaindate_get_monthsInYear, NULL),
    JS_CGETSET_DEF("dayOfYear", js_plaindate_get_dayOfYear, NULL),
    JS_CGETSET_DEF("dayOfWeek", js_plaindate_get_dayOfWeek, NULL),
    JS_CGETSET_DEF("weekOfYear", js_plaindate_get_weekOfYear, NULL),
    JS_CGETSET_DEF("yearOfWeek", js_plaindate_get_yearOfWeek, NULL),
    JS_CFUNC_DEF("equals", 1, jsPlaindateEquals),
    JS_CFUNC_DEF("toString", 0, js_plaindate_toString),
    JS_CFUNC_DEF("toJSON", 0, js_plaindate_toJSON),
    JS_CFUNC_DEF("toLocaleString", 0, js_plaindate_toLocaleString),
    JS_CFUNC_MAGIC_DEF("add", 1, jsPlaindateAddSubtract, 1),
    JS_CFUNC_MAGIC_DEF("subtract", 1, jsPlaindateAddSubtract, 0),
    JS_CFUNC_MAGIC_DEF("until", 1, jsPlaindateDifference, 1),
    JS_CFUNC_MAGIC_DEF("since", 1, jsPlaindateDifference, 0),
    JS_CFUNC_DEF("toZonedDateTime", 1, js_plaindate_toZonedDateTime),
    JS_CFUNC_DEF("toPlainDateTime", 0, js_plaindate_toPlainDateTime),

    JS_CFUNC_DEF("toPlainYearMonth", 0, js_plaindate_toPlainYearMonth),
    JS_CFUNC_DEF("toPlainMonthDay", 0, js_plaindate_toPlainMonthDay),
    JS_CFUNC_DEF("with", 1, jsPlaindateWith),
    JS_CFUNC_DEF("withCalendar", 1, js_plaindate_withCalendar),
    JS_CFUNC_DEF("valueOf", 0, js_plaindate_valueOf),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Temporal.PlainDate", JS_PROP_CONFIGURABLE),
};

static const JSCFunctionListEntry jsPlaindateStaticFunctions[] = {
    JS_CFUNC_DEF("from", 1, jsPlaindateFrom),
    JS_CFUNC_DEF("compare", 2, jsPlaindateCompare),
};

int jsAddPlaindate(JSContext *context, JSValue temporalObject)
{
    JSValue constructor;
    
    JS_NewClassID(&jsPlaindateClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsPlaindateClassId, &jsPlaindateClass);
    
    constructor = context->NewCConstructor((int)jsPlaindateClassId, CSTR("PlainDate"),
                               (JSCFunction *)jsPlaindateConstructor, 3,
                               JS_CFUNC_constructor, 0,
                               JS_UNDEFINED,
                               jsPlaindateStaticFunctions, countof(jsPlaindateStaticFunctions),
                               jsPlaindatePrototypeFunctions, countof(jsPlaindatePrototypeFunctions),
                               JS_NEW_CTOR_NO_GLOBAL);
    if (JS_IsException(constructor))
        return -1;
    if (context->DefinePropertyValueStr(temporalObject, CSTR("PlainDate"), constructor,
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
        return -1;
    return 0;
}
