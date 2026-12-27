/*
 * QuickJS Temporal.PlainDateTime implementation (minimal)
 */

#include <string.h>
#include <math.h>

#include "internal.h"
#include "util/cutils.h"
#include "temporal_private.h"

JSClassID jsPlaindatetimeClassId;

static void jsPlaindatetimeFinalizer(JSRuntime *runtime, JSValue value)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)JS_GetOpaque(value, jsPlaindatetimeClassId);
    if (s)
        runtime->Free(s);
}

static const JSClassDef jsPlaindatetimeClass = {
    "Temporal.PlainDateTime",
    .finalizer = jsPlaindatetimeFinalizer,
};

static void plainDateTimeGetCalendarDate(JSPlainDateTimeData *s, int *calendarYear, int *calendarMonth, int *calendarDay)
{
    tiIsoToCalendarDate(s->calendar, s->year, s->month, s->day, calendarYear, calendarMonth, calendarDay);
}

int plainDateTimeIsWithinLimits(int year, int month, int day,
                                 int hour, int minute, int second,
                                 int millisecond, int microsecond, int nanosecond);

JSValue jsCreatePlaindatetime(JSContext *context, int year, int month, int day,
                                        int hour, int minute, int second,
                                        int millisecond, int microsecond, int nanosecond)
{
    return jsCreatePlaindatetimeWithCalendar(context, year, month, day, hour, minute, second,
                                                  millisecond, microsecond, nanosecond, CAL_ISO8601);
}

static JSValue jsCreatePlaindatetimeWithCalendar2(JSContext *context, JSValueConst new_target, int year, int month, int day,
                                                      int hour, int minute, int second,
                                                      int millisecond, int microsecond, int nanosecond,
                                                      CalendarType calendar)
{
    JSPlainDateTimeData *s;
    JSValue object;
    if (!plainDateTimeIsWithinLimits(year, month, day, hour, minute, second,
                              millisecond, microsecond, nanosecond)) {
        return context->ThrowRangeError("PlainDateTime outside valid ISO range");
    }
    s = (JSPlainDateTimeData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;
    s->year = year;
    s->month = month;
    s->day = day;
    s->hour = hour;
    s->minute = minute;
    s->second = second;
    s->millisecond = millisecond;
    s->microsecond = microsecond;
    s->nanosecond = nanosecond;
    s->calendar = calendar;
    object = context->CreateFromConstructor(new_target, jsPlaindatetimeClassId);
    if (JS_IsException(object)) {
        jsFree(context, s);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(object, s);
    return object;
}

JSValue jsCreatePlaindatetimeWithCalendar(JSContext *context, int year, int month, int day,
                                                int hour, int minute, int second,
                                                int millisecond, int microsecond, int nanosecond,
                                                CalendarType calendar)
{
    return jsCreatePlaindatetimeWithCalendar2(context, JS_UNDEFINED, year, month, day, hour, minute, second,
                                                  millisecond, microsecond, nanosecond, calendar);
}

static JSValue tiCreatePlaindatetimeFromFields(JSContext *context, TIPreparedFields *fields,
                                             int overflowConstrain)
{
    int year, month, day, hour, minute, second, ms, us, ns;

    if (tiResolveDateFromFields(context, fields, overflowConstrain, &year, &month, &day, 1) < 0)
        return JS_EXCEPTION;

    hour = (fields->presentMask & TI_FIELD_HOUR) ? fields->hour : 0;
    minute = (fields->presentMask & TI_FIELD_MINUTE) ? fields->minute : 0;
    second = (fields->presentMask & TI_FIELD_SECOND) ? fields->second : 0;
    ms = (fields->presentMask & TI_FIELD_MILLISECOND) ? fields->millisecond : 0;
    us = (fields->presentMask & TI_FIELD_MICROSECOND) ? fields->microsecond : 0;
    ns = (fields->presentMask & TI_FIELD_NANOSECOND) ? fields->nanosecond : 0;

    if (!overflowConstrain) {
        if (hour < 0 || hour > 23)
            return context->ThrowRangeError("invalid hour");
        if (minute < 0 || minute > 59)
            return context->ThrowRangeError("invalid minute");
        if (second < 0 || second > 59)
            return context->ThrowRangeError("invalid second");
        if (ms < 0 || ms > 999)
            return context->ThrowRangeError("invalid millisecond");
        if (us < 0 || us > 999)
            return context->ThrowRangeError("invalid microsecond");
        if (ns < 0 || ns > 999)
            return context->ThrowRangeError("invalid nanosecond");
    } else {
        if (hour > 23) hour = 23; else if (hour < 0) hour = 0;
        if (minute > 59) minute = 59; else if (minute < 0) minute = 0;
        if (second > 59) second = 59; else if (second < 0) second = 0;
        if (ms > 999) ms = 999; else if (ms < 0) ms = 0;
        if (us > 999) us = 999; else if (us < 0) us = 0;
        if (ns > 999) ns = 999; else if (ns < 0) ns = 0;
    }

    {
        int isoY, isoM, isoDirect;
        tiCalendarDateToIso(fields->calendar, year, month, day, &isoY, &isoM, &isoDirect);
        year = isoY; month = isoM; day = isoDirect;
    }
    return jsCreatePlaindatetimeWithCalendar(context, year, month, day, hour, minute, second, ms, us, ns, fields->calendar);
}

static void plainDateTimeBalanceDate(int *year, int *month, int *day);

static int plainDateTimeIsValidDate(int year, int month, int day)
{
    if (month < 1 || month > 12)
        return 0;
    if (day < 1 || day > plainDateDaysInMonth(year, month))
        return 0;
    return 1;
}

static int plainDateTimeIsValidDateForCalendar(int year, int month, int day, CalendarType cal)
{
    int maximumMonth = (cal == CAL_ISO8601 || cal == CAL_GREGORY) ? 12 : tiCalendarMonthsInYear(cal, year);
    if (month < 1 || month > maximumMonth)
        return 0;
    {
        int dim = (cal == CAL_ISO8601 || cal == CAL_GREGORY) ? plainDateDaysInMonth(year, month) : tiCalendarDaysInMonth(cal, year, month);
        if (day < 1 || day > dim)
            return 0;
    }
    return 1;
}

static int plainDateTimeIsValidTime(int hour, int minute, int second,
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

/* PlainDateTime limits: -271821-04-19T00:00:00.000000001 to +275760-09-13T23:59:59.999999999 */
int plainDateTimeIsWithinLimits(int year, int month, int day,
                                 int hour, int minute, int second,
                                 int millisecond, int microsecond, int nanosecond)
{
    if (year < -271821 || year > 275760)
        return 0;
    if (year == -271821) {
        if (month < 4) return 0;
        if (month == 4 && day < 19) return 0;
        if (month == 4 && day == 19) {
            if (hour < 0 || minute < 0 || second < 0 ||
                millisecond < 0 || microsecond < 0 || nanosecond < 0)
                return 0;
            /* Minimum is 00:00:00.000000001; 00:00:00.000000000 is out of range */
            if (hour == 0 && minute == 0 && second == 0 &&
                millisecond == 0 && microsecond == 0 && nanosecond == 0)
                return 0;
        }
    }
    if (year == 275760) {
        if (month > 9) return 0;
        if (month == 9 && day > 13) return 0;
        if (month == 9 && day == 13) {
            if (hour > 23 || minute > 59 || second > 59 ||
                millisecond > 999 || microsecond > 999 || nanosecond > 999)
                return 0;
        }
    }
    return 1;
}

static int plainDateTimeToIntegerWithTruncation(JSContext *context, JSValueConst value, int *pres)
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

/* Temporal.PlainDateTime constructor */
static JSValue jsPlaindatetimeConstructor(JSContext *context, JSValueConst new_target,
                                             int argumentCount, JSValueConst *argumentValues)
{
    int year, month, day, hour = 0, minute = 0, second = 0;
    int millisecond = 0, microsecond = 0, nanosecond = 0;
    CalendarType calendar = CAL_ISO8601;
    if (JS_IsUndefined(argumentValues[0])) {
        context->ThrowRangeError("value must be an integer");
        return JS_EXCEPTION;
    }
    if (plainDateTimeToIntegerWithTruncation(context, argumentValues[0], &year) < 0)
        return JS_EXCEPTION;
    if (JS_IsUndefined(argumentValues[1])) {
        context->ThrowRangeError("value must be an integer");
        return JS_EXCEPTION;
    }
    if (plainDateTimeToIntegerWithTruncation(context, argumentValues[1], &month) < 0)
        return JS_EXCEPTION;
    if (JS_IsUndefined(argumentValues[2])) {
        context->ThrowRangeError("value must be an integer");
        return JS_EXCEPTION;
    }
    if (plainDateTimeToIntegerWithTruncation(context, argumentValues[2], &day) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 3 && plainDateTimeToIntegerWithTruncation(context, argumentValues[3], &hour) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 4 && plainDateTimeToIntegerWithTruncation(context, argumentValues[4], &minute) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 5 && plainDateTimeToIntegerWithTruncation(context, argumentValues[5], &second) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 6 && plainDateTimeToIntegerWithTruncation(context, argumentValues[6], &millisecond) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 7 && plainDateTimeToIntegerWithTruncation(context, argumentValues[7], &microsecond) < 0)
        return JS_EXCEPTION;
    if (argumentCount > 8 && plainDateTimeToIntegerWithTruncation(context, argumentValues[8], &nanosecond) < 0)
        return JS_EXCEPTION;
    if (!plainDateTimeIsValidDate(year, month, day))
        return context->ThrowRangeError("invalid PlainDateTime date");
    if (!plainDateTimeIsValidTime(hour, minute, second, millisecond, microsecond, nanosecond))
        return context->ThrowRangeError("invalid PlainDateTime time");
    if (argumentCount > 9) {
        int calendarResult = tiValidateConstructorCalendar(context, argumentValues[9], &calendar);
        if (calendarResult < 0)
            return JS_EXCEPTION;
    }
    return jsCreatePlaindatetimeWithCalendar2(context, new_target, year, month, day, hour, minute, second,
                                                  millisecond, microsecond, nanosecond, calendar);
}

/* Getters */
enum {
    PLAINDATETIME_YEAR = 0,
    PLAINDATETIME_MONTH,
    PLAINDATETIME_DAY,
    PLAINDATETIME_HOUR,
    PLAINDATETIME_MINUTE,
    PLAINDATETIME_SECOND,
    PLAINDATETIME_MILLISECOND,
    PLAINDATETIME_MICROSECOND,
    PLAINDATETIME_NANOSECOND,
};

static JSValue jsPlaindatetimeGetField(JSContext *context, JSValueConst thisValue, int magic)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainDateTimeGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    switch (magic) {
    case PLAINDATETIME_YEAR: return context->NewInt32(calendarY);
    case PLAINDATETIME_MONTH: return context->NewInt32(calendarM);
    case PLAINDATETIME_DAY: return context->NewInt32(calendarDirect);
    case PLAINDATETIME_HOUR: return context->NewInt32(s->hour);
    case PLAINDATETIME_MINUTE: return context->NewInt32(s->minute);
    case PLAINDATETIME_SECOND: return context->NewInt32(s->second);
    case PLAINDATETIME_MILLISECOND: return context->NewInt32(s->millisecond);
    case PLAINDATETIME_MICROSECOND: return context->NewInt32(s->microsecond);
    case PLAINDATETIME_NANOSECOND: return context->NewInt32(s->nanosecond);
    default: return JS_UNDEFINED;
    }
}

static JSValue js_plaindatetime_get_monthCode(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainDateTimeGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return tiGetMonthCode(context, s->calendar, calendarY, calendarM);
}

static JSValue js_plaindatetime_get_calendarId(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewString(tiCalendarName(s->calendar));
}

static int plainDateTimeDayOfWeek(int year, int month, int day)
{
    int a = (14 - month) / 12;
    int y = year - a;
    int m = month + 12 * a - 2;
    int d = (day + y + y / 4 - y / 100 + y / 400 + (31 * m) / 12) % 7;
    return (d == 0) ? 7 : d;
}

static void plainDateTimeIsoWeek(int year, int month, int day, int *weekYear, int *weekNumber)
{
    int dow = plainDateTimeDayOfWeek(year, month, day);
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

static JSValue jsPlaindatetimeGetEra(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    TIEra era;
    int dummyEraYear;
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    if (s->calendar == CAL_ISO8601)
        return JS_UNDEFINED;
    plainDateTimeGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    tiCalendarEraAndEraYear(s->calendar, s->year, s->month, s->day, calendarY, &era, &dummyEraYear);
    if (era != TI_ERA_UNKNOWN)
        return context->NewString(tiEraName(era));
    return JS_UNDEFINED;
}

static JSValue js_plaindatetime_get_eraYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    int eraYear;
    TIEra era;
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    if (s->calendar == CAL_ISO8601)
        return JS_UNDEFINED;
    plainDateTimeGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    tiCalendarEraAndEraYear(s->calendar, s->year, s->month, s->day, calendarY, &era, &eraYear);
    if (era != TI_ERA_UNKNOWN)
        return context->NewInt32(eraYear);
    return JS_UNDEFINED;
}

static JSValue js_plaindatetime_get_inLeapYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainDateTimeGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewBool(tiCalendarIsLeapYear(s->calendar, calendarY));
}

static JSValue js_plaindatetime_get_daysInMonth(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainDateTimeGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDaysInMonth(s->calendar, calendarY, calendarM));
}

static JSValue js_plaindatetime_get_daysInYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainDateTimeGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDaysInYear(s->calendar, calendarY));
}

static JSValue js_plaindatetime_get_daysInWeek(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewInt32(7);
}

static JSValue js_plaindatetime_get_monthsInYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainDateTimeGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarMonthsInYear(s->calendar, calendarY));
}

static JSValue js_plaindatetime_get_dayOfYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainDateTimeGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDayOfYear(s->calendar, calendarY, calendarM, calendarDirect));
}

static JSValue js_plaindatetime_get_dayOfWeek(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewInt32(plainDateTimeDayOfWeek(s->year, s->month, s->day));
}

static JSValue js_plaindatetime_get_weekOfYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    int weekYear, weekNumber;
    if (!s)
        return JS_EXCEPTION;
    if (s->calendar != CAL_ISO8601)
        return JS_UNDEFINED;
    plainDateTimeIsoWeek(s->year, s->month, s->day, &weekYear, &weekNumber);
    return context->NewInt32(weekNumber);
}

static JSValue js_plaindatetime_get_yearOfWeek(JSContext *context, JSValueConst thisValue)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    int weekYear, weekNumber;
    if (!s)
        return JS_EXCEPTION;
    if (s->calendar != CAL_ISO8601)
        return JS_UNDEFINED;
    plainDateTimeIsoWeek(s->year, s->month, s->day, &weekYear, &weekNumber);
    return context->NewInt64(weekYear);
}

/* Temporal.PlainDateTime.prototype.equals */
static JSValue jsPlaindatetimeFrom(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues);

static JSValue jsPlaindatetimeEquals(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    (void)argumentCount;
    JSPlainDateTimeData *s, *other;
    JSValue otherValue;
    s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    if (JS_IsNumber(argumentValues[0]) || JS_IsUndefined(argumentValues[0]) || JS_IsNull(argumentValues[0]) ||
        JS_IsBool(argumentValues[0]) || context->IsBigInt(argumentValues[0]))
        return context->ThrowTypeError("invalid PlainDateTime");
    otherValue = jsPlaindatetimeFrom(context, JS_UNDEFINED, 1, argumentValues);
    if (JS_IsException(otherValue))
        return JS_EXCEPTION;
    other = (JSPlainDateTimeData*)JS_GetOpaque(otherValue, jsPlaindatetimeClassId);
    if (!other) {
        context->FreeValue(otherValue);
        return context->NewBool(0);
    }
    {
        int result = s->year == other->year && s->month == other->month &&
                  s->day == other->day && s->hour == other->hour &&
                  s->minute == other->minute && s->second == other->second &&
                  s->millisecond == other->millisecond &&
                  s->microsecond == other->microsecond &&
                  s->nanosecond == other->nanosecond &&
                  s->calendar == other->calendar;
        context->FreeValue(otherValue);
        return context->NewBool(result);
    }
}

/* Temporal.PlainDateTime.compare */
static JSValue jsPlaindatetimeCompare(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)thisValue;
    JSPlainDateTimeData *s1, *s2;
    JSValue v1, v2;
    int cmp;
    v1 = jsPlaindatetimeFrom(context, JS_UNDEFINED, 1, argumentValues);
    if (JS_IsException(v1))
        return JS_EXCEPTION;
    v2 = jsPlaindatetimeFrom(context, JS_UNDEFINED, 1, argumentValues + 1);
    if (JS_IsException(v2)) {
        context->FreeValue(v1);
        return JS_EXCEPTION;
    }
    s1 = (JSPlainDateTimeData*)JS_GetOpaque(v1, jsPlaindatetimeClassId);
    s2 = (JSPlainDateTimeData*)JS_GetOpaque(v2, jsPlaindatetimeClassId);
    if (!s1 || !s2) {
        context->FreeValue(v1);
        context->FreeValue(v2);
        return context->ThrowTypeError("compare arguments must be PlainDateTime objects");
    }
    if (s1->year != s2->year)
        cmp = s1->year < s2->year ? -1 : 1;
    else if (s1->month != s2->month)
        cmp = s1->month < s2->month ? -1 : 1;
    else if (s1->day != s2->day)
        cmp = s1->day < s2->day ? -1 : 1;
    else if (s1->hour != s2->hour)
        cmp = s1->hour < s2->hour ? -1 : 1;
    else if (s1->minute != s2->minute)
        cmp = s1->minute < s2->minute ? -1 : 1;
    else if (s1->second != s2->second)
        cmp = s1->second < s2->second ? -1 : 1;
    else if (s1->millisecond != s2->millisecond)
        cmp = s1->millisecond < s2->millisecond ? -1 : 1;
    else if (s1->microsecond != s2->microsecond)
        cmp = s1->microsecond < s2->microsecond ? -1 : 1;
    else if (s1->nanosecond != s2->nanosecond)
        cmp = s1->nanosecond < s2->nanosecond ? -1 : 1;
    else
        cmp = 0;
    context->FreeValue(v1);
    context->FreeValue(v2);
    return context->NewInt32(cmp);
}

/* Format PlainDateTime as ISO string */
static JSValue js_plaindatetime_toString(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues)
{
    JSPlainDateTimeData *s;
    JSPlainTimeData rounded = {0};
    char buffer[128];
    int n;
    int calendarName = 0; /* 0=auto (no annotation for ISO), 1=always, 2=critical */
    int precision_type = -1; /* -1=auto, 0=second, 1-9=digits, 10=minute, 11=second, 12=ms, 13=us, 14=ns */
    int fsdIsAuto = 1;
    int fsdValue = 0;
    TIUnit smallestUnit = TI_UNIT_INVALID;
    int has_smallestUnit = 0;
    TIRoundingMode roundingMode = ROUND_TRUNC;
    if (argumentCount >= 1 && tiValidateOptionsObject(context, argumentValues[0]) < 0)
        return JS_EXCEPTION;
    s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    if (argumentCount >= 1 && JS_IsObject(argumentValues[0])) {
        /* Step 1: calendarName */
        if (tiGetCalendarNameOption(context, argumentValues[0], &calendarName) < 0)
            return JS_EXCEPTION;
        /* Step 2: fractionalSecondDigits */
        {
            int fsd = tiGetFractionalSecondDigitsOption(context, argumentValues[0], &fsdValue);
            if (fsd < 0)
                return JS_EXCEPTION;
            if (fsdValue != -1)
                fsdIsAuto = 0;
        }
        /* Step 3: roundingMode */
        {
            TIRoundingMode mode;
            if (tiGetRoundingModeOptionDefault(context, argumentValues[0], &mode, ROUND_TRUNC) < 0)
                return JS_EXCEPTION;
            roundingMode = mode;
        }
        /* Step 4: smallestUnit */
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
    /* Determine precision */
    if (has_smallestUnit && smallestUnit >= TI_UNIT_MINUTE && smallestUnit <= TI_UNIT_NANOSECOND) {
        precision_type = tiPrecisionFromSmallestUnit(smallestUnit);
    } else if (!fsdIsAuto) {
        precision_type = fsdValue;
    } else {
        precision_type = -1; /* auto */
    }
    /* Apply rounding */
    {
        int formatYear = s->year;
        int formatMonth = s->month;
        int formatDay = s->day;
        rounded.hour = s->hour;
        rounded.minute = s->minute;
        rounded.second = s->second;
        rounded.millisecond = s->millisecond;
        rounded.microsecond = s->microsecond;
        rounded.nanosecond = s->nanosecond;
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
            if (roundedNanoseconds >= 86400000000000LL) {
                roundedNanoseconds -= 86400000000000LL;
                formatDay++;
                plainDateTimeBalanceDate(&formatYear, &formatMonth, &formatDay);
            }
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
            if ((s->calendar == CAL_ISO8601 || s->calendar == CAL_GREGORY) &&
                !plainDateTimeIsWithinLimits(formatYear, formatMonth, formatDay,
                                      rounded.hour, rounded.minute, rounded.second,
                                      rounded.millisecond, rounded.microsecond, rounded.nanosecond))
                return context->ThrowRangeError("PlainDateTime outside valid range");
        }
        /* Format date */
        if (formatYear < 0)
            n = snprintf(buffer, sizeof(buffer), "-%06d-%02d-%02dT",
                         -formatYear, formatMonth, formatDay);
        else if (formatYear >= 10000)
            n = snprintf(buffer, sizeof(buffer), "+%06d-%02d-%02dT",
                         formatYear, formatMonth, formatDay);
        else
            n = snprintf(buffer, sizeof(buffer), "%04d-%02d-%02dT",
                         formatYear, formatMonth, formatDay);
    }
    /* Format time */
    if (precision_type == 10) { /* minute */
        n += snprintf(buffer + n, sizeof(buffer) - (size_t)n, "%02d:%02d",
                      rounded.hour, rounded.minute);
    } else {
        n += snprintf(buffer + n, sizeof(buffer) - (size_t)n, "%02d:%02d:%02d",
                      rounded.hour, rounded.minute, rounded.second);
        if (precision_type != 0 && precision_type != 11) {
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
                while (digits > 0 && frac[digits - 1] == '0')
                    digits--;
            }
            if (digits > 0) {
                frac[digits] = '\0';
                n += snprintf(buffer + n, sizeof(buffer) - (size_t)n, ".%s", frac);
            }
        }
    }
    tiAppendCalendarAnnotation(buffer, sizeof(buffer), s->calendar, calendarName);
    return context->NewString(CString::FromArray(buffer));
}

static JSValue js_plaindatetime_toJSON(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    return js_plaindatetime_toString(context, thisValue, 0, NULL);
}

static JSValue js_plaindatetime_toLocaleString(JSContext *context, JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    return ti_temporal_toLocaleString(context, thisValue, argumentCount, argumentValues, 0, js_plaindatetime_toString);
}

static JSValue js_plaindatetime_valueOf(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    (void)thisValue;
    return context->ThrowTypeError("cannot compare Temporal.PlainDateTime with < or >");
}

/* Temporal.PlainDateTime.prototype.with */
static JSValue jsPlaindatetimeWith(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSPlainDateTimeData *s;
    int year, month, day, hour, minute, second;
    int millisecond, microsecond, nanosecond;
    int originalCalendarYear, originalCalendarMonth;
    JSValue value;
    int hasMonthProperty = 0;
    int hasYearProperty = 0;
    int hasMonthCode = 0;
    int monthCodeValue = 0;
    int hasMonthCodeL = 0;
    int overflowConstrain = 1;
    TIPreparedFields fields;
    s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    tiIsoToCalendarDate(s->calendar, s->year, s->month, s->day, &originalCalendarYear, &originalCalendarMonth, &day);
    year = originalCalendarYear; month = originalCalendarMonth;
    hour = s->hour; minute = s->minute; second = s->second;
    millisecond = s->millisecond; microsecond = s->microsecond; nanosecond = s->nanosecond;
    value = argumentValues[0];
    if (tiIsPartialTemporalObject(context, value) < 0)
        return JS_EXCEPTION;
    if (tiPrepareCalendarFields(context, value,
                                    TI_FIELD_DAY | TI_FIELD_MONTH | TI_FIELD_MONTH_CODE |
                                    TI_FIELD_YEAR | TI_FIELD_HOUR | TI_FIELD_MINUTE |
                                    TI_FIELD_SECOND | TI_FIELD_MILLISECOND | TI_FIELD_MICROSECOND |
                                    TI_FIELD_NANOSECOND,
                                    0, 1, &fields, s->calendar) < 0)
        return JS_EXCEPTION;
    /* Merge fields with existing object */
    if (fields.presentMask & TI_FIELD_DAY) {
        day = fields.day;
    }
    if (fields.presentMask & TI_FIELD_HOUR) {
        hour = fields.hour;
    }
    if (fields.presentMask & TI_FIELD_MICROSECOND) {
        microsecond = fields.microsecond;
    }
    if (fields.presentMask & TI_FIELD_MILLISECOND) {
        millisecond = fields.millisecond;
    }
    if (fields.presentMask & TI_FIELD_MINUTE) {
        minute = fields.minute;
    }
    if (fields.presentMask & TI_FIELD_MONTH) {
        hasMonthProperty = 1;
        month = fields.month;
    }
    if (fields.presentMask & TI_FIELD_MONTH_CODE) {
        hasMonthCode = 1;
        monthCodeValue = fields.monthFromCode;
        hasMonthCodeL = fields.monthCodeHasL;
    }
    if (fields.presentMask & TI_FIELD_NANOSECOND) {
        nanosecond = fields.nanosecond;
    }
    if (fields.presentMask & TI_FIELD_SECOND) {
        second = fields.second;
    }
    if (fields.presentMask & TI_FIELD_YEAR) {
        hasYearProperty = 1;
        year = (int)fields.year;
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
            int calendarYearFromEra;
            if (fields.era == TI_ERA_UNKNOWN || tiCalendarEraToCalendarYear(s->calendar, fields.era, (int)fields.eraYear, &calendarYearFromEra) < 0)
                return context->ThrowRangeError("invalid era");
            if (hasYearProperty && year != calendarYearFromEra)
                return context->ThrowRangeError("year and era/eraYear must agree");
            year = calendarYearFromEra;
        }
    }

    /* monthCode processing */
    if (hasMonthCode) {
        if (s->calendar == CAL_ISO8601 || s->calendar == CAL_GREGORY) {
            if (monthCodeValue < 1 || monthCodeValue > 12 || hasMonthCodeL)
                return context->ThrowRangeError("monthCode is not valid for ISO 8601 calendar");
        } else {
            if (!tiCalendarValidateMonthCode(s->calendar, monthCodeValue, hasMonthCodeL))
                return context->ThrowRangeError("monthCode is not valid for this calendar");
        }
    }
    if (hasMonthCode && hasMonthProperty) {
        int resolvedMonth = tiCalendarMonthCodeToMonth(s->calendar, year, monthCodeValue, hasMonthCodeL);
        if (resolvedMonth >= 0 && resolvedMonth != month)
            return context->ThrowRangeError("month and monthCode must agree");
    }
    if (hasMonthCode) {
        if (!(s->calendar == CAL_ISO8601 || s->calendar == CAL_GREGORY)) {
            int resolvedMonth = tiCalendarMonthCodeToMonth(s->calendar, year, monthCodeValue, hasMonthCodeL);
            if (resolvedMonth < 0)
                return context->ThrowRangeError("monthCode is not valid for this calendar");
            month = resolvedMonth;
        } else {
            month = monthCodeValue;
        }
    }
    /* If monthCode was preserved from source but year changed, re-resolve */
    if (!hasMonthCode && !hasMonthProperty && year != originalCalendarYear) {
        int originalMc, originalHasL;
        int resultMc, resultHasL;
        int resolvedMonth;
        tiCalendarMonthToMonthCode(s->calendar, originalCalendarYear, originalCalendarMonth, &originalMc, &originalHasL);
        resolvedMonth = tiCalendarMonthCodeToMonth(s->calendar, year, originalMc, originalHasL);
        if (resolvedMonth < 0) {
            if (!overflowConstrain)
                return context->ThrowRangeError("invalid PlainDateTime date");
            resolvedMonth = tiCalendarMonthCodeToMonth(s->calendar, year, originalMc, 0);
        }
        month = resolvedMonth;
        tiCalendarMonthToMonthCode(s->calendar, year, month, &resultMc, &resultHasL);
        if (!overflowConstrain && (resultMc != originalMc || resultHasL != originalHasL))
            return context->ThrowRangeError("invalid PlainDateTime date");
    }
    {
        int is_valid = plainDateTimeIsValidDateForCalendar(year, month, day, s->calendar);
        if (!is_valid) {
            if (!overflowConstrain)
                return context->ThrowRangeError("invalid PlainDateTime date");
            {
                int maximumMonth = tiCalendarMonthsInYear(s->calendar, year);
                if (month > maximumMonth)
                    month = maximumMonth;
                else if (month < 1)
                    month = 1;
            }
            {
                int dim = tiCalendarDaysInMonth(s->calendar, year, month);
                if (day > dim)
                    day = dim;
                else if (day < 1)
                    day = 1;
            }
        }
    }
    if (!plainDateTimeIsValidTime(hour, minute, second, millisecond, microsecond, nanosecond)) {
        if (!overflowConstrain)
            return context->ThrowRangeError("invalid PlainDateTime time");
        /* Clamp each field independently to valid range */
        if (nanosecond > 999) nanosecond = 999;
        else if (nanosecond < 0) nanosecond = 0;
        if (microsecond > 999) microsecond = 999;
        else if (microsecond < 0) microsecond = 0;
        if (millisecond > 999) millisecond = 999;
        else if (millisecond < 0) millisecond = 0;
        if (second > 59) second = 59;
        else if (second < 0) second = 0;
        if (minute > 59) minute = 59;
        else if (minute < 0) minute = 0;
        if (hour > 23) {
            hour = 23;
            minute = 59;
            second = 59;
            millisecond = 999;
            microsecond = 999;
            nanosecond = 999;
        } else if (hour < 0) {
            hour = 0;
            minute = 0;
            second = 0;
            millisecond = 0;
            microsecond = 0;
            nanosecond = 0;
        }
    }
    {
        int isoY, isoM, isoDirect;
        tiCalendarDateToIso(s->calendar, year, month, day, &isoY, &isoM, &isoDirect);
        year = isoY; month = isoM; day = isoDirect;
    }
    return jsCreatePlaindatetimeWithCalendar(context, year, month, day, hour, minute, second,
                                    millisecond, microsecond, nanosecond, s->calendar);
}

static void plainDateTimeBalanceMonth(int *year, int *month)
{
    while (*month > 12) { *month -= 12; (*year)++; }
    while (*month < 1) { *month += 12; (*year)--; }
}

static void plainDateTimeBalanceDate(int *year, int *month, int *day)
{
    int dim;
    plainDateTimeBalanceMonth(year, month);
    while (*day > (dim = plainDateDaysInMonth(*year, *month))) {
        *day -= dim;
        (*month)++;
        if (*month > 12) { *month = 1; (*year)++; }
    }
    while (*day < 1) {
        (*month)--;
        if (*month < 1) { *month = 12; (*year)--; }
        dim = plainDateDaysInMonth(*year, *month);
        *day += dim;
    }
}



static JSValue jsPlaindatetimeAddSubtract(JSContext *context, JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues,
                                              int isAdd)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    JSDurationData d = {0};
    int year, month, day, hour, minute, second, ms, us, ns;
    int overflowConstrain = 1;
    jsInt128T totalNanoseconds, timeNanoseconds, durNanoseconds;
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
    /* Date part */
    year = s->year; month = s->month; day = s->day;
    tiIsoToCalendarDate(s->calendar, s->year, s->month, s->day, &year, &month, &day);
    {
        int originalMc = 0, originalHasL = 0;
        tiCalendarMonthToMonthCode(s->calendar, year, month, &originalMc, &originalHasL);
        year += sign * (int)d.years;
        month = tiCalendarMonthCodeToMonth(s->calendar, year, originalMc, originalHasL);
        if (month < 0) {
            if (!overflowConstrain)
                return context->ThrowRangeError("invalid PlainDateTime");
            month = tiCalendarMonthCodeToMonth(s->calendar, year, originalMc, 0);
        } else if (!overflowConstrain) {
            int resultMc, resultHasL;
            tiCalendarMonthToMonthCode(s->calendar, year, month, &resultMc, &resultHasL);
            if (resultMc != originalMc || resultHasL != originalHasL)
                return context->ThrowRangeError("invalid PlainDateTime");
        }
    }
    month += sign * (int)d.months;
    plainDateTimeBalanceMonthCalendar(&year, &month, s->calendar);
    {
        int dim = tiCalendarDaysInMonth(s->calendar, year, month);
        if (day > dim) {
            if (!overflowConstrain)
                return context->ThrowRangeError("invalid PlainDateTime");
            day = dim;
        }
    }
    day += sign * (int)(d.weeks * 7 + d.days);
    plainDateTimeBalanceDateCalendar(&year, &month, &day, s->calendar);
    /* Time part */
    hour = s->hour;
    minute = s->minute;
    second = s->second;
    ms = s->millisecond;
    us = (int)s->microsecond;
    ns = (int)s->nanosecond;
    {
        int64_t timeSecond = hour * 3600LL + minute * 60LL + second;
        timeNanoseconds = (jsInt128T)timeSecond * 1000000000LL + (jsInt128T)ms * 1000000LL + (jsInt128T)us * 1000LL + ns;
    }
    durNanoseconds = tiDurationTimeFieldsToNanoseconds(&d);
    totalNanoseconds = timeNanoseconds + sign * durNanoseconds;
    dayDelta = (int64_t)(totalNanoseconds / 86400000000000LL);
    totalNanoseconds = totalNanoseconds % 86400000000000LL;
    if (totalNanoseconds < 0) {
        dayDelta--;
        totalNanoseconds += 86400000000000LL;
    }
    day += (int)dayDelta;
    plainDateTimeBalanceDateCalendar(&year, &month, &day, s->calendar);
    hour = (int)(totalNanoseconds / 3600000000000LL);
    totalNanoseconds %= 3600000000000LL;
    minute = (int)(totalNanoseconds / 60000000000LL);
    totalNanoseconds %= 60000000000LL;
    second = (int)(totalNanoseconds / 1000000000LL);
    totalNanoseconds %= 1000000000LL;
    ms = (int)(totalNanoseconds / 1000000LL);
    totalNanoseconds %= 1000000LL;
    us = (int)(totalNanoseconds / 1000LL);
    ns = (int)(totalNanoseconds % 1000LL);
    {
        int isoY, isoM, isoDirect;
        tiCalendarDateToIso(s->calendar, year, month, day, &isoY, &isoM, &isoDirect);
        year = isoY; month = isoM; day = isoDirect;
    }
    if (!plainDateTimeIsWithinLimits(year, month, day, hour, minute, second, ms, us, ns))
        return context->ThrowRangeError("invalid PlainDateTime");
    {
        JSValue object = jsCreatePlaindatetime(context, year, month, day, hour, minute, second, ms, us, ns);
        if (!JS_IsException(object)) {
            JSPlainDateTimeData *result = (JSPlainDateTimeData*)JS_GetOpaque(object, jsPlaindatetimeClassId);
            if (result)
                result->calendar = s->calendar;
        }
        return object;
    }
}

static JSValue js_plaindatetime_withPlainTime(JSContext *context, JSValueConst thisValue,
                                               int argumentCount, JSValueConst *argumentValues)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    JSPlainTimeData *pt;
    JSValue plainTimeValue;
    if (!s)
        return JS_EXCEPTION;
    if (argumentCount >= 1 && !JS_IsUndefined(argumentValues[0])) {
        plainTimeValue = jsPlaintimeFrom(context, JS_UNDEFINED, 1, argumentValues);
    } else {
        JSPlainTimeData temporary = {0};
        plainTimeValue = jsCreatePlaintime(context, &temporary);
    }
    if (JS_IsException(plainTimeValue))
        return plainTimeValue;
    pt = (JSPlainTimeData*)JS_GetOpaque(plainTimeValue, jsPlaintimeClassId);
    if (!pt) {
        context->FreeValue(plainTimeValue);
        return context->ThrowTypeError("invalid PlainTime");
    }
    {
        JSValue plainDateTimeValue = jsCreatePlaindatetime(context, s->year, s->month, s->day,
                                                  pt->hour, pt->minute, pt->second,
                                                  pt->millisecond, pt->microsecond, pt->nanosecond);
        JSPlainDateTimeData *result = (JSPlainDateTimeData*)JS_GetOpaque(plainDateTimeValue, jsPlaindatetimeClassId);
        if (result)
            result->calendar = s->calendar;
        context->FreeValue(plainTimeValue);
        return plainDateTimeValue;
    }
}

static JSValue plaindatetimeDifference(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues,
                                         int isUntil)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    JSValue otherValue;
    JSPlainDateTimeData *other;
    JSDurationData diff = {0};
    TIUnit largestUnit = TI_UNIT_INVALID;
    TIUnit smallestUnit = TI_UNIT_INVALID;
    int64_t roundingIncrement = 1;
    TIRoundingMode roundingMode = ROUND_TRUNC;
    int otherYear, otherMonth, otherDay;
    int otherHour, otherMinute, otherSecond;
    int otherMilliseconds, otherMicroseconds, otherNanoseconds;

    if (!s)
        return JS_EXCEPTION;
    otherValue = jsPlaindatetimeFrom(context, JS_UNDEFINED, 1, argumentValues);
    if (JS_IsException(otherValue))
        return JS_EXCEPTION;
    other = (JSPlainDateTimeData*)JS_GetOpaque(otherValue, jsPlaindatetimeClassId);
    if (!other) {
        context->FreeValue(otherValue);
        return context->ThrowTypeError("invalid PlainDateTime");
    }
    if (s->calendar != other->calendar) {
        context->FreeValue(otherValue);
        return context->ThrowRangeError("calendars must be the same");
    }

    otherYear = other->year;
    otherMonth = other->month;
    otherDay = other->day;
    otherHour = other->hour;
    otherMinute = other->minute;
    otherSecond = other->second;
    otherMilliseconds = other->millisecond;
    otherMicroseconds = other->microsecond;
    otherNanoseconds = other->nanosecond;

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

        TIUnit su = TI_UNIT_INVALID;
        if (tiParseUnitOption(context, argumentValues[1], CSTR("smallestUnit"), &su, TI_UNIT_OPT_ALLOW_UNDEFINED, TI_UNIT_INVALID) < 0) {
            context->FreeValue(otherValue);
            return JS_EXCEPTION;
        }

        if (su != TI_UNIT_INVALID) {
            smallestUnit = su;
        }
    }

    context->FreeValue(otherValue);

    if (smallestUnit == TI_UNIT_INVALID)
        smallestUnit = TI_UNIT_NANOSECOND;
    if (largestUnit == TI_UNIT_INVALID || largestUnit == TI_UNIT_AUTO)
        largestUnit = (smallestUnit < TI_UNIT_DAY) ? smallestUnit : TI_UNIT_DAY;

    if (largestUnit > smallestUnit) {
        return context->ThrowRangeError("largestUnit must be larger than smallestUnit");
    }

    {
        int64_t maximum = 0;
        switch (smallestUnit) {
        case TI_UNIT_HOUR:        maximum = 24; break;
        case TI_UNIT_MINUTE:      maximum = 60; break;
        case TI_UNIT_SECOND:      maximum = 60; break;
        case TI_UNIT_MILLISECOND: maximum = 1000; break;
        case TI_UNIT_MICROSECOND: maximum = 1000; break;
        case TI_UNIT_NANOSECOND:  maximum = 1000; break;
        default:                  maximum = 0; break;
        }
        if (maximum > 0 && (roundingIncrement >= maximum || maximum % roundingIncrement != 0)) {
            return context->ThrowRangeError("roundingIncrement does not divide evenly into the unit");
        }
    }

    if (s->calendar != CAL_ISO8601 && s->calendar != CAL_GREGORY &&
        s->calendar != CAL_BUDDHIST && s->calendar != CAL_ROC && s->calendar != CAL_JAPANESE &&
        (largestUnit == TI_UNIT_YEAR || largestUnit == TI_UNIT_MONTH)) {
        int sCalendarY, sCalendarM, sCalendarDirect;
        int oCalendarY, oCalendarM, oCalendarDirect;
        tiIsoToCalendarDate(s->calendar, s->year, s->month, s->day, &sCalendarY, &sCalendarM, &sCalendarDirect);
        tiIsoToCalendarDate(s->calendar, otherYear, otherMonth, otherDay, &oCalendarY, &oCalendarM, &oCalendarDirect);
        tiCalendarDatetimeDifference(s->calendar,
            sCalendarY, sCalendarM, sCalendarDirect, s->hour, s->minute, s->second, s->millisecond, s->microsecond, s->nanosecond,
            oCalendarY, oCalendarM, oCalendarDirect, otherHour, otherMinute, otherSecond, otherMilliseconds, otherMicroseconds, otherNanoseconds,
            largestUnit, &diff);
    } else {
        tiIsoDatetimeDifference(s->year, s->month, s->day, s->hour, s->minute, s->second, s->millisecond, s->microsecond, s->nanosecond,
                                    otherYear, otherMonth, otherDay, otherHour, otherMinute, otherSecond, otherMilliseconds, otherMicroseconds, otherNanoseconds,
                                    largestUnit, &diff);
    }
    if (smallestUnit != TI_UNIT_NANOSECOND || roundingIncrement != 1) {
        if (tiRoundRelativeDurationIso(context,
                                            s->year, s->month, s->day, s->hour, s->minute, s->second, s->millisecond, s->microsecond, s->nanosecond,
                                            &diff, largestUnit, smallestUnit, roundingIncrement,
                                            isUntil ? roundingMode : tiNegateRoundingMode(roundingMode), FALSE, &diff) < 0)
            return JS_EXCEPTION;
    }
    tiBalanceTimeDuration(&diff, largestUnit);

    if (!isUntil) {
        diff.years = -diff.years;
        diff.months = -diff.months;
        diff.weeks = -diff.weeks;
        diff.days = -diff.days;
        diff.hours = -diff.hours;
        diff.minutes = -diff.minutes;
        diff.seconds = -diff.seconds;
        diff.milliseconds = -diff.milliseconds;
        jsInt128T us = diff.microseconds.int128Value;
        diff.microseconds.int128Value = -us;
        jsInt128T ns = diff.nanoseconds.int128Value;
        diff.nanoseconds.int128Value = -ns;
    }

    return jsCreateDuration(context, &diff);
}



static JSValue js_plaindatetime_toPlainDate(JSContext *context, JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    return jsCreatePlaindate(context, s->year, s->month, s->day);
}

static JSValue js_plaindatetime_toPlainTime(JSContext *context, JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    JSPlainTimeData pt;
    if (!s)
        return JS_EXCEPTION;
    pt.hour = s->hour;
    pt.minute = s->minute;
    pt.second = s->second;
    pt.millisecond = s->millisecond;
    pt.microsecond = s->microsecond;
    pt.nanosecond = s->nanosecond;
    return jsCreatePlaintime(context, &pt);
}

static int64_t plainDateTimeUnitToNanoseconds(TIUnit unit)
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

static JSValue jsPlaindatetimeRound(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    JSValue options;
    const char *smallestUnit = NULL;
    TIRoundingMode mode = ROUND_HALF_EXPAND;
    int64_t roundingIncrement = 1;
    TIUnit unit = TI_UNIT_INVALID;
    jsInt128T totalNanoseconds, roundedNanoseconds, unitNanoseconds, incrementNanoseconds;
    int64_t days;
    int64_t year;
    int month, day, hour, minute, second, ms, us, ns;
    if (!s)
        return JS_EXCEPTION;
    if (JS_IsUndefined(argumentValues[0]))
        return context->ThrowTypeError("roundTo is required");
    if (!JS_IsString(argumentValues[0]) && !JS_IsObject(argumentValues[0]))
        return context->ThrowTypeError("roundTo must be an object or string");
    if (JS_IsString(argumentValues[0])) {
        size_t suLength;
        smallestUnit = context->ToCStringLen(&suLength, argumentValues[0]);
        if (!smallestUnit)
            return JS_EXCEPTION;
        unit = tiStringToUnit(smallestUnit, suLength);
        context->FreeCString(smallestUnit);
        if (unit == TI_UNIT_INVALID)
            return context->ThrowRangeError("invalid smallestUnit");
        options = context->NewObjectProto(JS_NULL);
        if (JS_IsException(options))
            return JS_EXCEPTION;
    } else {
        options = context->ToObject(argumentValues[0]);
        if (JS_IsException(options))
            return JS_EXCEPTION;
    }
    if (tiGetRoundingIncrementOption(context, options, &roundingIncrement) < 0) {
        context->FreeValue(options);
        return JS_EXCEPTION;
    }
    if (tiGetRoundingModeOptionDefault(context, options, &mode, ROUND_HALF_EXPAND) < 0) {
        context->FreeValue(options);
        return JS_EXCEPTION;
    }
    /* Read smallestUnit last */
    if (!JS_IsString(argumentValues[0])) {
        if (tiParseUnitOption(context, options, CSTR("smallestUnit"), &unit, TI_UNIT_OPT_ALLOW_UNDEFINED, TI_UNIT_INVALID) < 0) {
            context->FreeValue(options);
            return JS_EXCEPTION;
        }
    }
    if (unit == TI_UNIT_INVALID) {
        context->FreeValue(options);
        return context->ThrowRangeError("smallestUnit is required");
    }
    /* PlainDateTime.round only supports day and time units */
    if (unit < TI_UNIT_DAY || unit > TI_UNIT_NANOSECOND) {
        context->FreeValue(options);
        return context->ThrowRangeError("invalid smallestUnit");
    }
    context->FreeValue(options);
    /* Validate roundingIncrement against per-unit maximum */
    {
        int64_t maximum;
        int inclusive;
        switch (unit) {
        case TI_UNIT_DAY:         maximum = 1; inclusive = 1; break;
        case TI_UNIT_HOUR:        maximum = 24; inclusive = 0; break;
        case TI_UNIT_MINUTE:      maximum = 60; inclusive = 0; break;
        case TI_UNIT_SECOND:      maximum = 60; inclusive = 0; break;
        case TI_UNIT_MILLISECOND: maximum = 1000; inclusive = 0; break;
        case TI_UNIT_MICROSECOND: maximum = 1000; inclusive = 0; break;
        case TI_UNIT_NANOSECOND:  maximum = 1000; inclusive = 0; break;
        default:                  maximum = 0; inclusive = 0; break;
        }
        if ((inclusive ? roundingIncrement > maximum : roundingIncrement >= maximum) || maximum % roundingIncrement != 0) {
            return context->ThrowRangeError("roundingIncrement does not divide evenly into the unit");
        }
    }
    /* Compute total nanoseconds from date-time */
    days = plainDateTimeToOrdinalDays(s->year, s->month, s->day);
    totalNanoseconds = (jsInt128T)days * 86400000000000LL +
               (jsInt128T)s->hour * 3600000000000LL +
               (jsInt128T)s->minute * 60000000000LL +
               (jsInt128T)s->second * 1000000000LL +
               (jsInt128T)s->millisecond * 1000000LL +
               (jsInt128T)s->microsecond * 1000LL +
               (jsInt128T)s->nanosecond;
    unitNanoseconds = plainDateTimeUnitToNanoseconds(unit);
    if (unitNanoseconds <= 0)
        return context->ThrowRangeError("invalid unit");
    incrementNanoseconds = unitNanoseconds * roundingIncrement;
    roundedNanoseconds = tiRoundToIncrementAsIfPositive128(totalNanoseconds, incrementNanoseconds, mode);
    /* Convert back to date-time */
    days = (int64_t)(roundedNanoseconds / 86400000000000LL);
    roundedNanoseconds %= 86400000000000LL;
    if (roundedNanoseconds < 0) {
        days--;
        roundedNanoseconds += 86400000000000LL;
    }
    tiEpochSecondToDate((days - 719162) * 86400LL, &year, &month, &day, NULL, NULL, NULL);
    hour = (int)(roundedNanoseconds / 3600000000000LL);
    roundedNanoseconds %= 3600000000000LL;
    minute = (int)(roundedNanoseconds / 60000000000LL);
    roundedNanoseconds %= 60000000000LL;
    second = (int)(roundedNanoseconds / 1000000000LL);
    roundedNanoseconds %= 1000000000LL;
    ms = (int)(roundedNanoseconds / 1000000LL);
    roundedNanoseconds %= 1000000LL;
    us = (int)(roundedNanoseconds / 1000LL);
    ns = (int)(roundedNanoseconds % 1000LL);
    return jsCreatePlaindatetime(context, (int)year, month, day, hour, minute, second, ms, us, ns);
}

static JSValue js_plaindatetime_withCalendar(JSContext *context, JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    JSPlainDateTimeData *t;
    JSValue object;
    CalendarType cal;
    if (!s)
        return JS_EXCEPTION;
    if (tiResolveCalendarValue(context, argumentValues[0], &cal) < 0)
        return JS_EXCEPTION;
    t = (JSPlainDateTimeData*)jsMallocz(context, sizeof(*t));
    if (!t)
        return JS_EXCEPTION;
    *t = *s;
    t->calendar = cal;
    object = context->NewObjectClass((int)jsPlaindatetimeClassId);
    if (JS_IsException(object)) {
        jsFree(context, t);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(object, t);
    return object;
}

static JSValue js_plaindatetime_toZonedDateTime(JSContext *context, JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues)
{
    JSPlainDateTimeData *s = (JSPlainDateTimeData*)context->GetOpaque2(thisValue, jsPlaindatetimeClassId);
    JSTimeSpec ts;
    char timeZoneBuffer[64] = "UTC";
    const char *timeZone = "UTC";
    int64_t timeZoneOffsetNanoseconds = 0;
    int hasTimeZone = 0;
    int unsupportedTimeZone = 0;
    if (!s)
        return JS_EXCEPTION;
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
                unsupportedTimeZone = 1;
            } else {
                timeZoneOffsetNanoseconds = offsetNanoseconds;
                timeZone = timeZoneBuffer;
            }
        }
        context->FreeCString(str);
        hasTimeZone = 1;
    } else if (JS_IsObject(argumentValues[0])) {
        JSValue v = context->GetPropertyStr(argumentValues[0], CSTR("timeZone"));
        if (JS_IsException(v)) {
            context->FreeValue(v);
            return JS_EXCEPTION;
        }
        if (JS_IsUndefined(v)) {
            context->FreeValue(v);
            return context->ThrowTypeError("unsupported time zone argument");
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
                    unsupportedTimeZone = 1;
                } else {
                    timeZoneOffsetNanoseconds = offsetNanoseconds;
                    timeZone = timeZoneBuffer;
                }
            }
            context->FreeCString(str);
            hasTimeZone = 1;
        }
        context->FreeValue(v);
        if (!hasTimeZone)
            return context->ThrowTypeError("unsupported time zone argument");
    } else {
        return context->ThrowTypeError("unsupported time zone argument");
    }
    {
        int disIndex = 2; /* default compatible */
        if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
            return JS_EXCEPTION;
        if (argumentCount >= 2 && JS_IsObject(argumentValues[1])) {
            static const CString disValues[] = { CSTR("earlier"), CSTR("later"), CSTR("compatible"), CSTR("reject") };
            disIndex = tiGetStringOption(context, argumentValues[1], CSTR("disambiguation"), disValues, 4, 2);
            if (disIndex < 0)
                return JS_EXCEPTION;
        }
        if (unsupportedTimeZone)
            return context->ThrowRangeError("unsupported time zone");
        {
            int64_t days = plainDateTimeToOrdinalDays(s->year, s->month, s->day);
            int64_t epochDays = days - 719162;
            int64_t epochSecond = epochDays * 86400LL;
            epochSecond += s->hour * 3600LL + s->minute * 60LL + s->second;
            ts.secs = epochSecond;
            ts.nsecs = (uint32_t)(s->millisecond * 1000000 + s->microsecond * 1000 + s->nanosecond);
        }
        {
            int timeZoneId = tiTimeZoneFindId(timeZone);
            if (timeZoneId >= 0) {
                int64_t utcSecond;
                int offset_sec;
                if (tiTimeZoneLocalToUtc(timeZoneId, ts.secs, disIndex, &utcSecond, &offset_sec) < 0)
                    return context->ThrowRangeError("multiple instants found");
                ts.secs = utcSecond;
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
}

/* Temporal.PlainDateTime.from */
static JSValue jsPlaindatetimeFrom(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    int millisecond = 0, microsecond = 0, nanosecond = 0;
    JSValue value;
    int overflowConstrain = 1; /* default is constrain */
    value = argumentValues[0];
    if (JS_IsObject(value)) {
        JSPlainDateTimeData *s = (JSPlainDateTimeData*)JS_GetOpaque(value, jsPlaindatetimeClassId);
        if (s) {
            if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                return JS_EXCEPTION;
            return jsCreatePlaindatetimeWithCalendar(context, s->year, s->month, s->day,
                                            s->hour, s->minute, s->second,
                                            s->millisecond, s->microsecond, s->nanosecond, s->calendar);
        }
        {
            JSPlainDateData *pd = (JSPlainDateData*)JS_GetOpaque(value, jsPlaindateClassId);
            if (pd) {
                if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                    return JS_EXCEPTION;
                if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                    return JS_EXCEPTION;
                return jsCreatePlaindatetimeWithCalendar(context, pd->year, pd->month, pd->day,
                                                0, 0, 0, 0, 0, 0, pd->calendar);
            }
        }
        {
            JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(value, jsZoneddatetimeClassId);
            if (zdt) {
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
                    int mo, d, h, mi, se;
                    tiEpochSecondToDate(epochSecond, &y, &mo, &d, &h, &mi, &se);
                    int ms = epochNanosecond / 1000000;
                    int us = (epochNanosecond % 1000000) / 1000;
                    int ns = epochNanosecond % 1000;
                    if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                        return JS_EXCEPTION;
                    if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                        return JS_EXCEPTION;
                    return jsCreatePlaindatetime(context, (int)y, mo, d, h, mi, se, ms, us, ns);
                }
            }
        }
        {
            TIPreparedFields fields;
            uint32_t fieldMask = TI_FIELD_YEAR | TI_FIELD_MONTH | TI_FIELD_MONTH_CODE |
                                  TI_FIELD_DAY | TI_FIELD_HOUR | TI_FIELD_MINUTE |
                                  TI_FIELD_SECOND | TI_FIELD_MILLISECOND | TI_FIELD_MICROSECOND |
                                  TI_FIELD_NANOSECOND;
            CalendarType cal = CAL_ISO8601;
            if (tiResolveCalendarFromObject(context, value, &cal) < 0)
                return JS_EXCEPTION;
            if (tiPrepareCalendarFields(context, value, fieldMask, 0, 0, &fields, cal) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                return JS_EXCEPTION;
            return tiCreatePlaindatetimeFromFields(context, &fields, overflowConstrain);
        }
    }
    if (JS_IsString(value)) {
        const char *str = context->ToCString(value);
        TISODateTimeParseResult r;
        if (!str)
            return JS_EXCEPTION;
        if (tiParseIsoDatetimeString(context, str, &r, TI_PARSE_DEFAULT) < 0) {
            context->FreeCString(str);
            return context->ThrowRangeError("invalid PlainDateTime string");
        }
        context->FreeCString(str);
        if (!r.hasDate)
            return context->ThrowRangeError("invalid PlainDateTime string");
        if (r.hasUtc)
            return context->ThrowRangeError("invalid PlainDateTime string");
        if (r.hasTimeZoneOffset && !r.hasTime)
            return context->ThrowRangeError("invalid PlainDateTime string");
        {
            CalendarType cal = r.hasCalendar ? r.calendar : CAL_ISO8601;
            if (cal == CAL_UNKNOWN)
                return context->ThrowRangeError("invalid calendar ID");
            year = r.year;
            month = r.month;
            day = r.day;
            hour = r.hour;
            minute = r.minute;
            second = r.second;
            millisecond = r.millisecond;
            microsecond = r.microsecond;
            nanosecond = r.nanosecond;
            if (!plainDateTimeIsValidDate(year, month, day))
                return context->ThrowRangeError("invalid PlainDateTime");
            if (!plainDateTimeIsValidTime(hour, minute, second, millisecond, microsecond, nanosecond))
                return context->ThrowRangeError("invalid PlainDateTime");
            /* Validate options AFTER string parsing */
            if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                return JS_EXCEPTION;
            return jsCreatePlaindatetimeWithCalendar(context, year, month, day, hour, minute, second,
                                            millisecond, microsecond, nanosecond, cal);
        }
    }
    return context->ThrowTypeError("unsupported argument type for Temporal.PlainDateTime.from");
}

static const JSCFunctionListEntry jsPlaindatetimePrototypeFunctions[] = {
    JS_CGETSET_MAGIC_DEF("year", jsPlaindatetimeGetField, NULL, PLAINDATETIME_YEAR),
    JS_CGETSET_MAGIC_DEF("month", jsPlaindatetimeGetField, NULL, PLAINDATETIME_MONTH),
    JS_CGETSET_DEF("monthCode", js_plaindatetime_get_monthCode, NULL),
    JS_CGETSET_MAGIC_DEF("day", jsPlaindatetimeGetField, NULL, PLAINDATETIME_DAY),
    JS_CGETSET_MAGIC_DEF("hour", jsPlaindatetimeGetField, NULL, PLAINDATETIME_HOUR),
    JS_CGETSET_MAGIC_DEF("minute", jsPlaindatetimeGetField, NULL, PLAINDATETIME_MINUTE),
    JS_CGETSET_MAGIC_DEF("second", jsPlaindatetimeGetField, NULL, PLAINDATETIME_SECOND),
    JS_CGETSET_MAGIC_DEF("millisecond", jsPlaindatetimeGetField, NULL, PLAINDATETIME_MILLISECOND),
    JS_CGETSET_MAGIC_DEF("microsecond", jsPlaindatetimeGetField, NULL, PLAINDATETIME_MICROSECOND),
    JS_CGETSET_MAGIC_DEF("nanosecond", jsPlaindatetimeGetField, NULL, PLAINDATETIME_NANOSECOND),
    JS_CGETSET_DEF("calendarId", js_plaindatetime_get_calendarId, NULL),
    JS_CGETSET_DEF("era", jsPlaindatetimeGetEra, NULL),
    JS_CGETSET_DEF("eraYear", js_plaindatetime_get_eraYear, NULL),
    JS_CGETSET_DEF("inLeapYear", js_plaindatetime_get_inLeapYear, NULL),
    JS_CGETSET_DEF("daysInMonth", js_plaindatetime_get_daysInMonth, NULL),
    JS_CGETSET_DEF("daysInYear", js_plaindatetime_get_daysInYear, NULL),
    JS_CGETSET_DEF("daysInWeek", js_plaindatetime_get_daysInWeek, NULL),
    JS_CGETSET_DEF("monthsInYear", js_plaindatetime_get_monthsInYear, NULL),
    JS_CGETSET_DEF("dayOfYear", js_plaindatetime_get_dayOfYear, NULL),
    JS_CGETSET_DEF("dayOfWeek", js_plaindatetime_get_dayOfWeek, NULL),
    JS_CGETSET_DEF("weekOfYear", js_plaindatetime_get_weekOfYear, NULL),
    JS_CGETSET_DEF("yearOfWeek", js_plaindatetime_get_yearOfWeek, NULL),
    JS_CFUNC_DEF("equals", 1, jsPlaindatetimeEquals),
    JS_CFUNC_DEF("toString", 0, js_plaindatetime_toString),
    JS_CFUNC_DEF("toJSON", 0, js_plaindatetime_toJSON),
    JS_CFUNC_DEF("toLocaleString", 0, js_plaindatetime_toLocaleString),
    JS_CFUNC_MAGIC_DEF("add", 1, jsPlaindatetimeAddSubtract, 1),
    JS_CFUNC_MAGIC_DEF("subtract", 1, jsPlaindatetimeAddSubtract, 0),
    JS_CFUNC_MAGIC_DEF("until", 1, plaindatetimeDifference, 1),
    JS_CFUNC_MAGIC_DEF("since", 1, plaindatetimeDifference, 0),
    JS_CFUNC_DEF("round", 1, jsPlaindatetimeRound),
    JS_CFUNC_DEF("toPlainDate", 0, js_plaindatetime_toPlainDate),
    JS_CFUNC_DEF("toPlainTime", 0, js_plaindatetime_toPlainTime),
    JS_CFUNC_DEF("toZonedDateTime", 1, js_plaindatetime_toZonedDateTime),
    JS_CFUNC_DEF("with", 1, jsPlaindatetimeWith),
    JS_CFUNC_DEF("withCalendar", 1, js_plaindatetime_withCalendar),
    JS_CFUNC_DEF("withPlainTime", 0, js_plaindatetime_withPlainTime),
    JS_CFUNC_DEF("valueOf", 0, js_plaindatetime_valueOf),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Temporal.PlainDateTime", JS_PROP_CONFIGURABLE),
};

static const JSCFunctionListEntry jsPlaindatetimeStaticFunctions[] = {
    JS_CFUNC_DEF("from", 1, jsPlaindatetimeFrom),
    JS_CFUNC_DEF("compare", 2, jsPlaindatetimeCompare),
};

int jsAddPlaindatetime(JSContext *context, JSValue temporalObject)
{
    JSValue constructor;
    
    JS_NewClassID(&jsPlaindatetimeClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsPlaindatetimeClassId, &jsPlaindatetimeClass);
    
    constructor = context->NewCConstructor((int)jsPlaindatetimeClassId, CSTR("PlainDateTime"),
                               (JSCFunction *)jsPlaindatetimeConstructor, 3,
                               JS_CFUNC_constructor, 0,
                               JS_UNDEFINED,
                               jsPlaindatetimeStaticFunctions, countof(jsPlaindatetimeStaticFunctions),
                               jsPlaindatetimePrototypeFunctions, countof(jsPlaindatetimePrototypeFunctions),
                               JS_NEW_CTOR_NO_GLOBAL);
    if (JS_IsException(constructor))
        return -1;
    if (context->DefinePropertyValueStr(temporalObject, CSTR("PlainDateTime"), constructor,
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
        return -1;
    return 0;
}
