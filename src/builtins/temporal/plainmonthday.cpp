/*
 * QuickJS Temporal.PlainMonthDay implementation (minimal)
 */

#include <string.h>
#include <math.h>

#include "internal.h"
#include "util/cutils.h"
#include "temporal_private.h"

JSClassID jsPlainmonthdayClassId;


static void jsPlainmonthdayFinalizer(JSRuntime *runtime, JSValue value)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)JS_GetOpaque(value, jsPlainmonthdayClassId);
    if (s)
        runtime->Free(s);
}

static const JSClassDef jsPlainmonthdayClass = {
    "Temporal.PlainMonthDay",
    .finalizer = jsPlainmonthdayFinalizer,
};

static JSValue jsCreatePlainmonthdayWithCalendar2(JSContext *context, JSValueConst new_target, int isoYear, int isoMonth, int isoDay, CalendarType calendar)
{
    JSPlainMonthDayData *s;
    JSValue object;
    if (!tiIsDateWithinIsoLimits(isoYear, isoMonth, isoDay))
        return context->ThrowRangeError("PlainMonthDay out of range");
    s = (JSPlainMonthDayData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;
    s->isoYear = isoYear;
    s->isoMonth = isoMonth;
    s->isoDay = isoDay;
    s->calendar = calendar;
    object = context->CreateFromConstructor(new_target, jsPlainmonthdayClassId);
    if (JS_IsException(object)) {
        jsFree(context, s);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(object, s);
    return object;
}

JSValue jsCreatePlainmonthdayWithCalendar(JSContext *context, int isoYear, int isoMonth, int isoDay, CalendarType calendar)
{
    return jsCreatePlainmonthdayWithCalendar2(context, JS_UNDEFINED, isoYear, isoMonth, isoDay, calendar);
}

static int plainMonthDayToIntegerWithTruncation(JSContext *context, JSValueConst value, int *pres)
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

/* Temporal.PlainMonthDay constructor */
static JSValue jsPlainmonthdayConstructor(JSContext *context, JSValueConst new_target,
                                             int argumentCount, JSValueConst *argumentValues)
{
    int month, day, year = 1972;
    if (plainMonthDayToIntegerWithTruncation(context, argumentValues[0], &month) < 0)
        return JS_EXCEPTION;
    if (plainMonthDayToIntegerWithTruncation(context, argumentValues[1], &day) < 0)
        return JS_EXCEPTION;
    {
        CalendarType calendar = CAL_ISO8601;
        if (argumentCount > 2) {
            int calendarResult = tiValidateConstructorCalendar(context, argumentValues[2], &calendar);
            if (calendarResult < 0)
                return JS_EXCEPTION;
        }
        if (argumentCount > 3 && !JS_IsUndefined(argumentValues[3])) {
            if (plainMonthDayToIntegerWithTruncation(context, argumentValues[3], &year) < 0)
                return JS_EXCEPTION;
            if (tiIsMinusZero(argumentValues[3]))
                return context->ThrowRangeError("minus zero year is not allowed");
        }
        if (month < 1 || month > 12 || day < 1 || day > plainDateDaysInMonth(year, month))
            return context->ThrowRangeError("invalid PlainMonthDay");
        return jsCreatePlainmonthdayWithCalendar2(context, new_target, year, month, day, calendar);
    }
}

/* Getters */
static JSValue js_plainmonthday_get_monthCode(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainMonthDayGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return tiGetMonthCode(context, s->calendar, calendarY, calendarM);
}

static JSValue jsPlainmonthdayGetDay(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainMonthDayGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(calendarDirect);
}

static JSValue js_plainmonthday_get_referenceISOYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewInt32(s->isoYear);
}

static JSValue js_plainmonthday_get_calendarId(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewString(tiCalendarName(s->calendar));
}

static int plainMonthDayDayOfWeek(int year, int month, int day)
{
    int a = (14 - month) / 12;
    int y = year - a;
    int m = month + 12 * a - 2;
    int d = (day + y + y / 4 - y / 100 + y / 400 + (31 * m) / 12) % 7;
    return (d == 0) ? 7 : d;
}

static void plainMonthDayIsoWeek(int year, int month, int day, int *weekYear, int *weekNumber)
{
    int dow = plainMonthDayDayOfWeek(year, month, day);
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

static JSValue jsPlainmonthdayGetEra(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    int calendarY, calendarM, calendarDirect;
    TIEra era;
    int dummyEraYear;
    if (!s)
        return JS_EXCEPTION;
    if (s->calendar == CAL_ISO8601)
        return JS_UNDEFINED;
    plainMonthDayGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    tiCalendarEraAndEraYear(s->calendar, s->isoYear, s->isoMonth, s->isoDay,
                                  calendarY, &era, &dummyEraYear);
    if (era != TI_ERA_UNKNOWN)
        return context->NewString(tiEraName(era));
    return JS_UNDEFINED;
}

static JSValue js_plainmonthday_get_eraYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    int calendarY, calendarM, calendarDirect;
    TIEra era;
    int eraYear;
    if (!s)
        return JS_EXCEPTION;
    if (s->calendar == CAL_ISO8601)
        return JS_UNDEFINED;
    plainMonthDayGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    tiCalendarEraAndEraYear(s->calendar, s->isoYear, s->isoMonth, s->isoDay,
                                  calendarY, &era, &eraYear);
    if (era != TI_ERA_UNKNOWN)
        return context->NewInt32(eraYear);
    return JS_UNDEFINED;
}

static JSValue js_plainmonthday_get_inLeapYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainMonthDayGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewBool(tiCalendarIsLeapYear(s->calendar, calendarY));
}

static JSValue js_plainmonthday_get_daysInMonth(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainMonthDayGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDaysInMonth(s->calendar, calendarY, calendarM));
}

static JSValue js_plainmonthday_get_daysInYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainMonthDayGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDaysInYear(s->calendar, calendarY));
}

static JSValue js_plainmonthday_get_daysInWeek(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewInt32(7);
}

static JSValue js_plainmonthday_get_monthsInYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainMonthDayGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarMonthsInYear(s->calendar, calendarY));
}

static JSValue js_plainmonthday_get_dayOfYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    int calendarY, calendarM, calendarDirect;
    if (!s)
        return JS_EXCEPTION;
    plainMonthDayGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDayOfYear(s->calendar, calendarY, calendarM, calendarDirect));
}

static JSValue js_plainmonthday_get_dayOfWeek(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewInt32(plainMonthDayDayOfWeek(s->isoYear, s->isoMonth, s->isoDay));
}

static JSValue js_plainmonthday_get_weekOfYear(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    int weekYear, weekNumber;
    if (!s)
        return JS_EXCEPTION;
    plainMonthDayIsoWeek(s->isoYear, s->isoMonth, s->isoDay, &weekYear, &weekNumber);
    return context->NewInt32(weekNumber);
}

static JSValue js_plainmonthday_get_yearOfWeek(JSContext *context, JSValueConst thisValue)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    int weekYear, weekNumber;
    if (!s)
        return JS_EXCEPTION;
    plainMonthDayIsoWeek(s->isoYear, s->isoMonth, s->isoDay, &weekYear, &weekNumber);
    return context->NewInt64(weekYear);
}

static JSValue jsPlainmonthdayFrom(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues);

/* Temporal.PlainMonthDay.prototype.equals */
static JSValue jsPlainmonthdayEquals(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    (void)argumentCount;
    JSPlainMonthDayData *s, *other;
    JSValue otherValue;
    s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    if (!s)
        return JS_EXCEPTION;
    otherValue = jsPlainmonthdayFrom(context, JS_UNDEFINED, 1, &argumentValues[0]);
    if (JS_IsException(otherValue))
        return JS_EXCEPTION;
    other = (JSPlainMonthDayData*)JS_GetOpaque(otherValue, jsPlainmonthdayClassId);
    if (!other) {
        context->FreeValue(otherValue);
        return context->NewBool(0);
    }
    {
        int result = s->isoYear == other->isoYear && s->isoMonth == other->isoMonth &&
                  s->isoDay == other->isoDay &&
                  s->calendar == other->calendar;
        context->FreeValue(otherValue);
        return context->NewBool(result);
    }
}

/* Temporal.PlainMonthDay.prototype.with */
static JSValue jsPlainmonthdayWith(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSPlainMonthDayData *s;
    int month, day;
    int yearForOverflow = 0;
    int hasYear = 0;
    JSValue value;
    int hasMonthCode = 0;
    int monthCodeValue = 0;
    int hasMonthCodeL = 0;
    int hasMonthProperty = 0;
    int monthPropertyValue = 0;
    TIPreparedFields fields;
    int originalCalendarY, originalCalendarM, originalCalendarDirect;
    int isoY, isoM, isoDirect;
    s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    if (!s)
        return JS_EXCEPTION;
    plainMonthDayGetCalendarDate(s, &originalCalendarY, &originalCalendarM, &originalCalendarDirect);
    month = originalCalendarM;
    day = originalCalendarDirect;
    value = argumentValues[0];
    if (tiIsPartialTemporalObject(context, value) < 0)
        return JS_EXCEPTION;
    if (tiPrepareCalendarFields(context, value,
                                    TI_FIELD_DAY | TI_FIELD_MONTH | TI_FIELD_MONTH_CODE |
                                    TI_FIELD_YEAR,
                                    0, 1, &fields, CAL_ISO8601) < 0)
        return JS_EXCEPTION;
    /* Merge fields with existing object */
    if (fields.presentMask & TI_FIELD_DAY) {
        day = fields.day;
    }
    if (fields.presentMask & TI_FIELD_MONTH) {
        hasMonthProperty = 1;
        monthPropertyValue = fields.month;
        month = fields.month;
    }
    if (fields.presentMask & TI_FIELD_MONTH_CODE) {
        hasMonthCode = 1;
        monthCodeValue = fields.monthFromCode;
        hasMonthCodeL = fields.monthCodeHasL;
    }
    if (fields.presentMask & TI_FIELD_YEAR) {
        hasYear = 1;
        yearForOverflow = (int)fields.year;
    }
    /* Validate options type */
    if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
        return JS_EXCEPTION;
    {
        int overflowConstrain = 1;
        if (argumentCount >= 2 && !JS_IsUndefined(argumentValues[1])) {
            if (tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                return JS_EXCEPTION;
        }
        if (s->calendar != CAL_ISO8601 && hasMonthProperty && !hasMonthCode)
            return context->ThrowTypeError("monthCode is required");
        if (hasMonthCode) {
            if (!tiCalendarValidateMonthCode(s->calendar, monthCodeValue, hasMonthCodeL))
                return context->ThrowRangeError("monthCode is not valid for this calendar");
            month = monthCodeValue;
        } else if (hasMonthProperty) {
            month = monthPropertyValue;
        }
        if (hasMonthCode && hasMonthProperty && monthCodeValue != monthPropertyValue &&
            tiCalendarEnforcesMonthMonthcodeAgreement(s->calendar))
            return context->ThrowRangeError("month and monthCode must agree");
        {
            int referenceYear = hasYear ? yearForOverflow : originalCalendarY;
            int maximumMonth = tiCalendarMonthsInYear(s->calendar, referenceYear);

            if (month < 1 || month > maximumMonth) {
                if (!overflowConstrain)
                    return context->ThrowRangeError("invalid PlainMonthDay");
                if (month > maximumMonth)
                    month = maximumMonth;
                else if (month < 1)
                    month = 1;
            }

            int dim = tiCalendarDaysInMonth(s->calendar, referenceYear, month);
            if (day > dim || day < 1) {
                if (!overflowConstrain)
                    return context->ThrowRangeError("invalid PlainMonthDay");
                if (day > dim)
                    day = dim;
                else if (day < 1)
                    day = 1;
            }
        }
        if (tiCalendarMonthdayIsoReferenceDate(s->calendar, month,
                                                       hasMonthCode ? hasMonthCodeL : 0,
                                                       day, overflowConstrain, 0,
                                                       &isoY, &isoM, &isoDirect) < 0)
            return context->ThrowRangeError("invalid PlainMonthDay");
        return jsCreatePlainmonthdayWithCalendar(context, isoY, isoM, isoDirect, s->calendar);
    }
}

/* Format PlainMonthDay as ISO string */
static JSValue js_plainmonthday_toString(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues)
{
    JSPlainMonthDayData *s;
    char buffer[64];
    int calendarName = 0; /* 0 = auto/never, 1 = always, 2 = critical */
    if (argumentCount >= 1 && tiValidateOptionsObject(context, argumentValues[0]) < 0)
        return JS_EXCEPTION;
    if (argumentCount >= 1 && !JS_IsUndefined(argumentValues[0])) {
        if (tiGetCalendarNameOption(context, argumentValues[0], &calendarName) < 0)
            return JS_EXCEPTION;
    }
    s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    if (!s)
        return JS_EXCEPTION;
    if (calendarName == 1 || calendarName == 2 || (calendarName == 0 && s->calendar != CAL_ISO8601) || (calendarName == 3 && s->calendar != CAL_ISO8601)) {
        if (s->isoYear < 0)
            snprintf(buffer, sizeof(buffer), "-%06d-%02d-%02d", -s->isoYear, s->isoMonth, s->isoDay);
        else if (s->isoYear >= 10000)
            snprintf(buffer, sizeof(buffer), "+%06d-%02d-%02d", s->isoYear, s->isoMonth, s->isoDay);
        else
            snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", s->isoYear, s->isoMonth, s->isoDay);
    } else {
        snprintf(buffer, sizeof(buffer), "%02d-%02d", s->isoMonth, s->isoDay);
    }
    tiAppendCalendarAnnotation(buffer, sizeof(buffer), s->calendar, calendarName);
    return context->NewString(CString::FromArray(buffer));
}

static JSValue js_plainmonthday_toJSON(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    return js_plainmonthday_toString(context, thisValue, 0, NULL);
}

static JSValue js_plainmonthday_toLocaleString(JSContext *context, JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues)
{
    JSPlainMonthDayData *s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    if (!s)
        return JS_EXCEPTION;
    return ti_temporal_toLocaleString(context, thisValue, argumentCount, argumentValues, 1, js_plainmonthday_toString);
}

static JSValue js_plainmonthday_valueOf(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    (void)thisValue;
    return context->ThrowTypeError("cannot compare Temporal.PlainMonthDay with < or >");
}

/* Temporal.PlainMonthDay.from */
static JSValue jsPlainmonthdayFrom(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    int overflowConstrain = 1;
    int referenceYear = 1972;
    int month = 0;
    int day = 0;
    int hasYear = 0;
    JSValue value;
    CalendarType calendar = CAL_ISO8601;
    int monthCodeHasL = 0;
    int parsedMonth = 0;
    int hasMonthCode = 0;
    value = argumentValues[0];
    if (JS_IsObject(value)) {
        JSPlainMonthDayData *s = (JSPlainMonthDayData*)JS_GetOpaque(value, jsPlainmonthdayClassId);
        if (s) {
            if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                return JS_EXCEPTION;
            return jsCreatePlainmonthdayWithCalendar(context, s->isoYear, s->isoMonth, s->isoDay, s->calendar);
        }
        {
            TIPreparedFields fields;
            int hasMonth = 0;
            int hasNumericMonth = 0;
            int hasDay = 0;
            int hasAny = 0;
            JSValue calendarV = context->GetPropertyStr(value, CSTR("calendar"));
            if (JS_IsException(calendarV))
                return JS_EXCEPTION;
            if (!JS_IsUndefined(calendarV)) {
                hasAny = 1;
                if (tiResolveCalendarValue(context, calendarV, &calendar) < 0) {
                    context->FreeValue(calendarV);
                    return JS_EXCEPTION;
                }
            }
            context->FreeValue(calendarV);
            if (tiPrepareCalendarFields(context, value,
                                            TI_FIELD_DAY | TI_FIELD_MONTH | TI_FIELD_MONTH_CODE |
                                            TI_FIELD_YEAR,
                                            0, 0, &fields, calendar) < 0)
                return JS_EXCEPTION;
            if (fields.presentMask)
                hasAny = 1;
            /* Extract fields from prepared structure */
            if (fields.presentMask & TI_FIELD_DAY) {
                hasDay = 1;
                day = fields.day;
            }
            if (fields.presentMask & TI_FIELD_MONTH) {
                hasMonth = 1;
                hasNumericMonth = 1;
                month = fields.month;
            }
            if (fields.presentMask & TI_FIELD_MONTH_CODE) {
                hasMonth = 1;
                hasMonthCode = 1;
                parsedMonth = fields.monthFromCode;
                monthCodeHasL = fields.monthCodeHasL;
            }
            if (fields.presentMask & TI_FIELD_YEAR) {
                hasYear = 1;
                referenceYear = (int)fields.year;
            }
            /* era/eraYear processing */
            if (tiCalendarRequiresEra(calendar) &&
                (fields.presentMask & (TI_FIELD_ERA | TI_FIELD_ERA_YEAR))) {
                if (!(fields.presentMask & TI_FIELD_ERA) || !(fields.presentMask & TI_FIELD_ERA_YEAR))
                    return context->ThrowTypeError("era and eraYear must both be present");
                {
                    int isoYear;
                    if (fields.era == TI_ERA_UNKNOWN || tiCalendarEraToIsoYear(calendar, fields.era, (int)fields.eraYear, &isoYear) < 0)
                        return context->ThrowRangeError("invalid era");
                    if (hasYear && referenceYear != isoYear)
                        return context->ThrowRangeError("year and era/eraYear must agree");
                    referenceYear = isoYear;
                    hasYear = 1;
                }
            }
            if (!hasAny)
                return context->ThrowTypeError("plain object is not a valid property bag and does not convert to a string");
            /* Validate options AFTER reading fields */
            if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                return JS_EXCEPTION;
            /* Missing property check before algorithmic validation */
            if (!hasMonth || !hasDay)
                return context->ThrowTypeError("invalid PlainMonthDay");
            /* Non-ISO calendars require monthCode or year */
            if (calendar != CAL_ISO8601 && !hasMonthCode && !hasYear) {
                return context->ThrowTypeError("invalid PlainMonthDay");
            }
            /* Non-ISO calendars require year when numeric month is present */
            if (calendar != CAL_ISO8601 && hasNumericMonth && !hasYear) {
                return context->ThrowTypeError("invalid PlainMonthDay");
            }
            /* Validate monthCode */
            if (fields.presentMask & TI_FIELD_MONTH_CODE) {
                if (!tiCalendarValidateMonthCode(calendar, parsedMonth, fields.monthCodeHasL))
                    return context->ThrowRangeError("invalid PlainMonthDay");
                month = parsedMonth;
            }
            /* Check month/monthCode agreement */
            if (hasNumericMonth && (fields.presentMask & TI_FIELD_MONTH_CODE)) {
                int resolved = tiCalendarMonthCodeToMonth(calendar, referenceYear, parsedMonth, fields.monthCodeHasL);
                if (resolved >= 0 && fields.month != resolved)
                    return context->ThrowRangeError("month and monthCode must agree");
            }
            /* Bail out early if year is out of supported range for non-ISO calendars */
            if (hasYear && calendar != CAL_ISO8601) {
                if (referenceYear < -271821 || referenceYear > 275760)
                    return context->ThrowRangeError("invalid PlainMonthDay");
            }
            /* When only numeric month is provided, convert to monthCode */
            if (hasMonth && !hasMonthCode && calendar != CAL_ISO8601 && calendar != CAL_GREGORY) {
                int userYear = hasYear ? referenceYear : 1972;
                int computedMc, computedHasL;
                int maximumM = tiCalendarMonthsInYear(calendar, userYear);
                if (month < 1 || month > maximumM) {
                    if (!overflowConstrain)
                        return context->ThrowRangeError("invalid PlainMonthDay");
                    if (month < 1) month = 1;
                    else month = maximumM;
                }
                tiCalendarMonthToMonthCode(calendar, userYear, month, &computedMc, &computedHasL);
                month = computedMc;
                monthCodeHasL = computedHasL;
                hasMonthCode = 1;
            }
        }
        if (month < 1)
            return context->ThrowRangeError("invalid PlainMonthDay");
        {
            int isoY, isoM, isoDirect;
            {
                int overflowYear = hasYear ? referenceYear : 0;
                if (tiCalendarMonthdayIsoReferenceDate(calendar, month,
                                                              hasMonthCode ? monthCodeHasL : 0,
                                                              day, overflowConstrain, overflowYear,
                                                              &isoY, &isoM, &isoDirect) < 0)
                    return context->ThrowRangeError("invalid PlainMonthDay");
                return jsCreatePlainmonthdayWithCalendar(context, isoY, isoM, isoDirect, calendar);
            }
        }
    }
    if (JS_IsString(value)) {
        const char *str = context->ToCString(value);
        TISODateTimeParseResult result;
        int pmMonth, pmDay, pmYear;
        CalendarType stringCalendar;
        if (!str)
            return JS_EXCEPTION;
        if (tiIsMinusZeroYear(str)) {
            context->FreeCString(str);
            return context->ThrowRangeError("invalid PlainMonthDay string");
        }
        memset(&result, 0, sizeof(result));
        if (tiParseIsoDatetimeString(context, str, &result, TI_PARSE_PLAIN_MONTHDAY) < 0) {
            context->FreeCString(str);
            return context->ThrowRangeError("invalid PlainMonthDay string");
        }
        context->FreeCString(str);
        if (result.hasDate) {
            pmMonth = result.month;
            pmDay = result.day;
            pmYear = result.year;
        } else {
            pmMonth = result.month;
            pmDay = result.day;
            pmYear = 0;
        }
        stringCalendar = result.hasCalendar ? result.calendar : CAL_ISO8601;
        if (stringCalendar == CAL_UNKNOWN)
            return context->ThrowRangeError("invalid PlainMonthDay string");
        /* For month-day strings without a year, only iso8601 calendar is allowed */
        if (!result.hasDate && stringCalendar != CAL_ISO8601)
            return context->ThrowRangeError("invalid PlainMonthDay string");
        /* Validate options AFTER string parsing */
        if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
            return JS_EXCEPTION;
        if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
            return JS_EXCEPTION;
        {
            int stringReferenceYear = 1972;
            if (stringCalendar != CAL_ISO8601) {
                int calendarY, calendarM, calendarDirect, calendarMonth, calendarHasL;
                int isoY, isoM, isoDirect;
                if (!tiIsDateWithinIsoLimits(pmYear, pmMonth, pmDay))
                    return context->ThrowRangeError("invalid PlainMonthDay string");
                /* ISODateToFields(calendar, isoDate, ~month-day~) gives the
                   month code and day of the parsed date; the resulting
                   PlainMonthDay stores a reference date chosen by
                   CalendarMonthDayFromFields (~constrain~). */
                tiIsoToCalendarDate(stringCalendar, pmYear, pmMonth, pmDay,
                                        &calendarY, &calendarM, &calendarDirect);
                tiCalendarMonthToMonthCode(stringCalendar, calendarY, calendarM,
                                                &calendarMonth, &calendarHasL);
                if (tiCalendarMonthdayIsoReferenceDate(stringCalendar, calendarMonth,
                                                            calendarHasL, calendarDirect, 1, 0,
                                                            &isoY, &isoM, &isoDirect) < 0)
                    return context->ThrowRangeError("invalid PlainMonthDay string");
                return jsCreatePlainmonthdayWithCalendar(context, isoY, isoM, isoDirect,
                                                             stringCalendar);
            }
            return jsCreatePlainmonthdayWithCalendar(context, stringReferenceYear, pmMonth, pmDay, stringCalendar);
        }
    }
    return context->ThrowTypeError("unsupported argument type for Temporal.PlainMonthDay.from");
}

static JSValue js_plainmonthday_toPlainDate(JSContext *context, JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues)
{
    JSPlainMonthDayData *s;
    JSValue value;
    int year;
    s = (JSPlainMonthDayData*)context->GetOpaque2(thisValue, jsPlainmonthdayClassId);
    if (!s)
        return JS_EXCEPTION;
    value = argumentValues[0];
    if (!JS_IsObject(value))
        return context->ThrowTypeError("toPlainDate argument must be an object");
    {
        JSValue v = context->GetPropertyStr(value, CSTR("year"));
        double d;
        int hasYear = 0;
        if (!JS_IsUndefined(v)) {
            if (context->ToFloat64(&d, v) < 0) {
                context->FreeValue(v);
                return JS_EXCEPTION;
            }
            if (tiIsMinusZero(v)) {
                context->FreeValue(v);
                return context->ThrowRangeError("minus zero year is not allowed");
            }
            context->FreeValue(v);
            if (!isfinite(d)) {
                context->ThrowRangeError("year must be an integer");
                return JS_EXCEPTION;
            }
            if (d < INT32_MIN || d > INT32_MAX) {
                context->ThrowRangeError("year out of range");
                return JS_EXCEPTION;
            }
            year = (int)(d < 0 ? ceil(d) : floor(d));
            hasYear = 1;
        } else {
            context->FreeValue(v);
        }
        /* era/eraYear fallback for calendars that support eras */
        if (!hasYear && tiCalendarRequiresEra(s->calendar)) {
            JSValue eraV = context->GetPropertyStr(value, CSTR("era"));
            JSValue eraYear_v = context->GetPropertyStr(value, CSTR("eraYear"));
            if (!JS_IsUndefined(eraV) || !JS_IsUndefined(eraYear_v)) {
                if (JS_IsUndefined(eraV) || JS_IsUndefined(eraYear_v)) {
                    context->FreeValue(eraV);
                    context->FreeValue(eraYear_v);
                    return context->ThrowTypeError("era and eraYear must both be present");
                }
                const char *eraString = context->ToCString(eraV);
                if (!eraString) {
                    context->FreeValue(eraV);
                    context->FreeValue(eraYear_v);
                    return JS_EXCEPTION;
                }
                TIEra era = tiStringToEra(eraString);
                context->FreeCString(eraString);
                context->FreeValue(eraV);
                if (era == TI_ERA_UNKNOWN) {
                    context->FreeValue(eraYear_v);
                    return context->ThrowRangeError("invalid era");
                }
                if (context->ToFloat64(&d, eraYear_v) < 0) {
                    context->FreeValue(eraYear_v);
                    return JS_EXCEPTION;
                }
                context->FreeValue(eraYear_v);
                if (!isfinite(d)) {
                    context->ThrowRangeError("eraYear must be an integer");
                    return JS_EXCEPTION;
                }
                int isoYear;
                if (tiCalendarEraToIsoYear(s->calendar, era, (int)d, &isoYear) < 0)
                    return context->ThrowRangeError("invalid era");
                year = isoYear;
                hasYear = 1;
            } else {
                context->FreeValue(eraV);
                context->FreeValue(eraYear_v);
            }
        }
        if (!hasYear)
            return context->ThrowTypeError("missing year property");
    }
    {
        int calendarY, calendarM, calendarDirect;
        int isoY, isoM, isoDirect;
        int day;
        int dim;
        plainMonthDayGetCalendarDate(s, &calendarY, &calendarM, &calendarDirect);
        day = calendarDirect;
        dim = tiCalendarDaysInMonth(s->calendar, year, calendarM);
        if (day > dim || day < 1) {
            int overflowConstrain = 1;
            if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2 && !JS_IsUndefined(argumentValues[1])) {
                if (tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                    return JS_EXCEPTION;
            }
            if (!overflowConstrain)
                return context->ThrowRangeError("invalid PlainDate");
            if (day > dim)
                day = dim;
            else if (day < 1)
                day = 1;
        }
        if (tiCalendarDateToIso(s->calendar, year, calendarM, day, &isoY, &isoM, &isoDirect) < 0)
            return context->ThrowRangeError("invalid PlainDate");
        return jsCreatePlaindateWithCalendar(context, isoY, isoM, isoDirect, s->calendar);
    }
}

static const JSCFunctionListEntry jsPlainmonthdayPrototypeFunctions[] = {
    JS_CGETSET_DEF("monthCode", js_plainmonthday_get_monthCode, NULL),
    JS_CGETSET_DEF("day", jsPlainmonthdayGetDay, NULL),
    JS_CGETSET_DEF("referenceISOYear", js_plainmonthday_get_referenceISOYear, NULL),
    JS_CGETSET_DEF("calendarId", js_plainmonthday_get_calendarId, NULL),
    JS_CGETSET_DEF("era", jsPlainmonthdayGetEra, NULL),
    JS_CGETSET_DEF("eraYear", js_plainmonthday_get_eraYear, NULL),
    JS_CGETSET_DEF("inLeapYear", js_plainmonthday_get_inLeapYear, NULL),
    JS_CGETSET_DEF("daysInMonth", js_plainmonthday_get_daysInMonth, NULL),
    JS_CGETSET_DEF("daysInYear", js_plainmonthday_get_daysInYear, NULL),
    JS_CGETSET_DEF("daysInWeek", js_plainmonthday_get_daysInWeek, NULL),
    JS_CGETSET_DEF("monthsInYear", js_plainmonthday_get_monthsInYear, NULL),
    JS_CGETSET_DEF("dayOfYear", js_plainmonthday_get_dayOfYear, NULL),
    JS_CGETSET_DEF("dayOfWeek", js_plainmonthday_get_dayOfWeek, NULL),
    JS_CGETSET_DEF("weekOfYear", js_plainmonthday_get_weekOfYear, NULL),
    JS_CGETSET_DEF("yearOfWeek", js_plainmonthday_get_yearOfWeek, NULL),
    JS_CFUNC_DEF("equals", 1, jsPlainmonthdayEquals),
    JS_CFUNC_DEF("toString", 0, js_plainmonthday_toString),
    JS_CFUNC_DEF("toJSON", 0, js_plainmonthday_toJSON),
    JS_CFUNC_DEF("toLocaleString", 0, js_plainmonthday_toLocaleString),
    JS_CFUNC_DEF("with", 1, jsPlainmonthdayWith),
    JS_CFUNC_DEF("toPlainDate", 1, js_plainmonthday_toPlainDate),
    JS_CFUNC_DEF("valueOf", 0, js_plainmonthday_valueOf),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Temporal.PlainMonthDay", JS_PROP_CONFIGURABLE),
};

static const JSCFunctionListEntry jsPlainmonthdayStaticFunctions[] = {
    JS_CFUNC_DEF("from", 1, jsPlainmonthdayFrom),
};

int jsAddPlainmonthday(JSContext *context, JSValue temporalObject)
{
    JSValue constructor;
    
    JS_NewClassID(&jsPlainmonthdayClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsPlainmonthdayClassId, &jsPlainmonthdayClass);
    
    constructor = context->NewCConstructor((int)jsPlainmonthdayClassId, CSTR("PlainMonthDay"),
                               (JSCFunction *)jsPlainmonthdayConstructor, 2,
                               JS_CFUNC_constructor, 0,
                               JS_UNDEFINED,
                               jsPlainmonthdayStaticFunctions, countof(jsPlainmonthdayStaticFunctions),
                               jsPlainmonthdayPrototypeFunctions, countof(jsPlainmonthdayPrototypeFunctions),
                               JS_NEW_CTOR_NO_GLOBAL);
    if (JS_IsException(constructor))
        return -1;
    if (context->DefinePropertyValueStr(temporalObject, CSTR("PlainMonthDay"), constructor,
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
        return -1;
    return 0;
}
