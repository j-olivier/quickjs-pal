/*
 * QuickJS Temporal.ZonedDateTime implementation (minimal)
 */

#include <string.h>
#include <math.h>
#include <ctype.h>

#include "internal.h"
#include "util/cutils.h"
#include "temporal_private.h"
#include "../intl/intl_private.h"
#include "timezone.h"

JSClassID jsZoneddatetimeClassId;

/* Public helper to extract timespec from a ZonedDateTime without toString conversion */
int jsZoneddatetimeGetTimespec(JSContext *context, JSValueConst value, JSTimeSpec *ts)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)JS_GetOpaque(value, jsZoneddatetimeClassId);
    if (!s)
        return -1;
    *ts = s->ts;
    return 0;
}

static void jsZoneddatetimeFinalizer(JSRuntime *runtime, JSValue value)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)JS_GetOpaque(value, jsZoneddatetimeClassId);
    if (s)
        runtime->Free(s);
}

static const JSClassDef jsZoneddatetimeClass = {
    "Temporal.ZonedDateTime",
    .finalizer = jsZoneddatetimeFinalizer,
};

static JSValue jsCreateZoneddatetime2(JSContext *context, JSValueConst new_target, const JSTimeSpec *ts,
                                        const char *timeZone, CalendarType calendar)
{
    JSZonedDateTimeData *s;
    JSValue object;
    if (!isValidEpochTimespec(ts))
        return context->ThrowRangeError("epoch nanoseconds outside valid limits");
    s = (JSZonedDateTimeData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;
    s->ts = *ts;
    pstrcpy(s->timeZone, sizeof(s->timeZone), timeZone);
    s->calendar = calendar;
    object = context->CreateFromConstructor(new_target, jsZoneddatetimeClassId);
    if (JS_IsException(object)) {
        jsFree(context, s);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(object, s);
    return object;
}

JSValue jsCreateZoneddatetime(JSContext *context, const JSTimeSpec *ts,
                                const char *timeZone, CalendarType calendar)
{
    return jsCreateZoneddatetime2(context, JS_UNDEFINED, ts, timeZone, calendar);
}
    
/* Apply timezone offset to UTC epoch seconds to get local wall-clock time */
/* Create a ZonedDateTime from prepared fields */
JSValue tiCreateZoneddatetimeFromFields(JSContext *context, TIPreparedFields *fields,
                                             int overflowConstrain, JSValueConst options)
{
    int year, month, day, hour, minute, second, ms, us, ns;
    int64_t offsetNanoseconds = 0;
    const char *timeZone = "UTC";
    JSTimeSpec ts;
    int hasOffset = 0;

    if (fields->calendar == CAL_ISO8601 || fields->calendar == CAL_GREGORY) {
        if (!(fields->presentMask & TI_FIELD_YEAR))
            return context->ThrowTypeError("missing required property");
        if (!(fields->presentMask & TI_FIELD_DAY))
            return context->ThrowTypeError("missing required property");
        if (!(fields->presentMask & (TI_FIELD_MONTH | TI_FIELD_MONTH_CODE)))
            return context->ThrowTypeError("missing required property");
    }

    year = (int)fields->year;
    month = (fields->presentMask & TI_FIELD_MONTH) ? fields->month : 0;
    day = fields->day;

    if (fields->presentMask & TI_FIELD_MONTH_CODE) {
        if (fields->calendar == CAL_ISO8601) {
            if (fields->monthFromCode < 1 || fields->monthFromCode > 12)
                return context->ThrowRangeError("monthCode is not valid for ISO 8601 calendar");
            if (fields->monthCodeHasL)
                return context->ThrowRangeError("monthCode is not valid for ISO 8601 calendar");
            month = fields->monthFromCode;
        } else {
            if (!tiCalendarValidateMonthCode(fields->calendar, fields->monthFromCode, fields->monthCodeHasL))
                return context->ThrowRangeError("monthCode is not valid for this calendar");
            if (!(fields->presentMask & TI_FIELD_MONTH))
                month = fields->monthFromCode;
        }
    }

    if ((fields->calendar == CAL_ISO8601 || fields->calendar == CAL_GREGORY) &&
        (fields->presentMask & TI_FIELD_MONTH_CODE) && (fields->presentMask & TI_FIELD_MONTH) &&
        fields->month != fields->monthFromCode)
        return context->ThrowRangeError("month and monthCode must agree");

    if (month <= 0)
        return context->ThrowRangeError("month must be positive");
    if (day <= 0)
        return context->ThrowRangeError("day must be positive");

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

    if (!plainDateIsValidDate(year, month, day)) {
        if (!overflowConstrain)
            return context->ThrowRangeError("invalid ZonedDateTime");
        if (month > 12) month = 12;
        else if (month < 1) month = 1;
        {
            int dim = plainDateDaysInMonth(year, month);
            if (day > dim) day = dim;
            else if (day < 1) day = 1;
        }
    }

    /* Get timeZone */
    if (fields->presentMask & TI_FIELD_TIMEZONE) {
        if (fields->time_zone[0])
            timeZone = fields->time_zone;
    }

    /* Use offset if present */
    if (fields->presentMask & TI_FIELD_OFFSET) {
        offsetNanoseconds = fields->offsetNanoseconds;
        hasOffset = 1;
    }

    /* Compute local seconds */
    {
        int64_t days = plainDateTimeToOrdinalDays(year, month, day);
        int64_t localSecond = (days - 719162) * 86400LL + hour * 3600LL + minute * 60LL + second;
        int localNanosecond = ms * 1000000 + us * 1000 + ns;
        int64_t timeZoneOffsetNanoseconds = 0;

        /* Get timezone offset */
        {
            int returnValue = tiParseTemporalTimezoneString(timeZone, &timeZoneOffsetNanoseconds);
            if (returnValue < 0)
                return context->ThrowRangeError("invalid timeZone");
        }

        /* For named timezones, look up the exact offset */
        {
            int timeZoneId = tiTimeZoneFindId(timeZone);
            if (timeZoneId >= 0) {
                int iterator;
                ts.secs = localSecond;
                for (iterator = 0; iterator < 4; iterator++) {
                    int offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, ts.secs);
                    int64_t newSecond = localSecond - offset_sec;
                    if (newSecond == ts.secs)
                        break;
                    ts.secs = newSecond;
                }
                timeZoneOffsetNanoseconds = tiTimeZoneOffsetAtSecond(timeZoneId, ts.secs) * 1000000000LL;
            }
        }

        /* Apply offset: UTC = local - offset */
        if (hasOffset) {
            /* If options say "use", use property offset; otherwise validate */
            int usePropertyOffset = 0;
            if (!JS_IsUndefined(options) && !JS_IsNull(options)) {
                JSValue optOffset = context->GetPropertyStr(options, CSTR("offset"));
                if (JS_IsException(optOffset))
                    return JS_EXCEPTION;
                if (!JS_IsUndefined(optOffset)) {
                    const char *ostr = context->ToCString(optOffset);
                    if (ostr) {
                        if (strcmp(ostr, "use") == 0)
                            usePropertyOffset = 1;
                        context->FreeCString(ostr);
                    }
                }
                context->FreeValue(optOffset);
            }
            if (usePropertyOffset) {
                timeZoneOffsetNanoseconds = offsetNanoseconds;
            } else {
                /* Validate property bag offset against timezone (default = exact reject) */
                if (offsetNanoseconds != timeZoneOffsetNanoseconds)
                    return context->ThrowRangeError("offset does not match time zone");
            }
        }

        {
            int64_t offset_sec = timeZoneOffsetNanoseconds / 1000000000LL;
            int offsetNanosecond = (int)(timeZoneOffsetNanoseconds % 1000000000LL);
            ts.secs = localSecond - offset_sec;
            {
                int newNanosecond = localNanosecond - offsetNanosecond;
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

    return jsCreateZoneddatetime(context, &ts, timeZone, fields->calendar);
}
static void zonedDateTimeApplyTimezoneOffset(JSContext *context, JSZonedDateTimeData *s,
                                       int64_t *epochSecond, int *epochNanosecond)
{
    int timeZoneId = tiTimeZoneFindId(s->timeZone);
    if (timeZoneId >= 0) {
        int offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, *epochSecond);
        *epochSecond += offset_sec;
    } else {
        int64_t offsetNanoseconds = 0;
        int returnValue = tiParseTemporalTimezoneString(s->timeZone, &offsetNanoseconds);
        if (returnValue == 0) {
            int64_t offset_sec = offsetNanoseconds / 1000000000LL;
            int offsetNanosecond = (int)(offsetNanoseconds % 1000000000LL);
            *epochSecond += offset_sec;
            *epochNanosecond += offsetNanosecond;
            if (*epochNanosecond >= 1000000000) {
                *epochNanosecond -= 1000000000;
                *epochSecond += 1;
            } else if (*epochNanosecond < 0) {
                *epochNanosecond += 1000000000;
                *epochSecond -= 1;
            }
        }
    }
}

/* Convert local wall-clock time to UTC epoch by subtracting timezone offset.
   For named timezones, iterates to find the correct epoch. */
/* Temporal.ZonedDateTime constructor */
static JSValue jsZoneddatetimeConstructor(JSContext *context, JSValueConst new_target,
                                             int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    JSTimeSpec ts;
    const char *timeZone = "UTC";
    CalendarType calendar = CAL_ISO8601;
    int timeZoneAllocated = 0;
    if (tiBigintToTimespec(context, argumentValues[0], &ts) < 0)
        return JS_EXCEPTION;
    if (!isValidEpochTimespec(&ts))
        return context->ThrowRangeError("epochNanoseconds out of range");
    {
        int timeZoneResult = tiValidateTimezoneIdentifier(context, argumentCount > 1 ? argumentValues[1] : JS_UNDEFINED, &timeZone);
        if (timeZoneResult < 0)
            return JS_EXCEPTION;
        if (timeZoneResult == 1)
            timeZoneAllocated = 1;
    }
    if (argumentCount > 2) {
        int calendarResult = tiValidateConstructorCalendar(context, argumentValues[2], &calendar);
        if (calendarResult < 0) {
            if (timeZoneAllocated) context->FreeCString(timeZone);
            return JS_EXCEPTION;
        }
    }
    object = jsCreateZoneddatetime2(context, new_target, &ts, timeZone, calendar);
    if (timeZoneAllocated) context->FreeCString(timeZone);
    return object;
}

/* Getters for epoch values */
static JSValue js_zoneddatetime_get_epochNanoseconds(JSContext *context, JSValueConst thisValue)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    return tiTimespecToBigint(context, &s->ts);
}

static JSValue js_zoneddatetime_get_epochMilliseconds(JSContext *context, JSValueConst thisValue)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    jsInt128T totalNanoseconds;
    int64_t ms;
    if (!s)
        return JS_EXCEPTION;
    totalNanoseconds = tiTimespecToNanoseconds(&s->ts);
    ms = (int64_t)(totalNanoseconds / 1000000);
    if (totalNanoseconds < 0 && totalNanoseconds % 1000000 != 0)
        ms -= 1;
    return context->NewInt64(ms);
}

static JSValue js_zoneddatetime_get_timeZoneId(JSContext *context, JSValueConst thisValue)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewString(CString::FromArray(s->timeZone));
}

static JSValue js_zoneddatetime_get_calendarId(JSContext *context, JSValueConst thisValue)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewString(tiCalendarName(s->calendar));
}

/* Getters for date/time components (apply timezone offset for local wall-clock time) */
/* Getters for date/time components (apply timezone offset for local wall-clock time) */
static BOOL zonedDateTimeGetLocalFields(JSContext *context, JSValueConst thisValue,
                                 int64_t *year, int *month, int *day,
                                 int *hour, int *minute, int *second,
                                 JSZonedDateTimeData **ps)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    int64_t epochSecond;
    int epochNanosecond;
    if (!s)
        return FALSE;
    epochSecond = s->ts.secs;
    epochNanosecond = (int)s->ts.nsecs;
    zonedDateTimeApplyTimezoneOffset(context, s, &epochSecond, &epochNanosecond);
    tiEpochSecondToDate(epochSecond, year, month, day, hour, minute, second);
    if (ps)
        *ps = s;
    return TRUE;
}

static JSValue jsZoneddatetimeGetYear(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    JSZonedDateTimeData *s;
    int calendarYear, calendarMonth, calendarDay;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, &s))
        return JS_EXCEPTION;
    calendarYear = (int)year; calendarMonth = month; calendarDay = day;
    tiIsoToCalendarDate(s->calendar, (int)year, month, day, &calendarYear, &calendarMonth, &calendarDay);
    return context->NewInt64(calendarYear);
}


static JSValue jsZoneddatetimeGetMonth(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    JSZonedDateTimeData *s;
    int calendarYear, calendarMonth, calendarDay;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, &s))
        return JS_EXCEPTION;
    calendarYear = (int)year; calendarMonth = month; calendarDay = day;
    tiIsoToCalendarDate(s->calendar, (int)year, month, day, &calendarYear, &calendarMonth, &calendarDay);
    return context->NewInt32(calendarMonth);
}


static JSValue jsZoneddatetimeGetDay(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    JSZonedDateTimeData *s;
    int calendarYear, calendarMonth, calendarDay;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, &s))
        return JS_EXCEPTION;
    calendarYear = (int)year; calendarMonth = month; calendarDay = day;
    tiIsoToCalendarDate(s->calendar, (int)year, month, day, &calendarYear, &calendarMonth, &calendarDay);
    return context->NewInt32(calendarDay);
}


static JSValue jsZoneddatetimeGetHour(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, NULL))
        return JS_EXCEPTION;
    return context->NewInt32(hour);
}


static JSValue jsZoneddatetimeGetMinute(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, NULL))
        return JS_EXCEPTION;
    return context->NewInt32(minute);
}


static JSValue jsZoneddatetimeGetSecond(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, NULL))
        return JS_EXCEPTION;
    return context->NewInt32(second);
}


static JSValue jsZoneddatetimeGetMillisecond(JSContext *context, JSValueConst thisValue)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewInt32(s->ts.nsecs / 1000000);
}


static JSValue jsZoneddatetimeGetMicrosecond(JSContext *context, JSValueConst thisValue)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewInt32((s->ts.nsecs / 1000) % 1000);
}


static JSValue jsZoneddatetimeGetNanosecond(JSContext *context, JSValueConst thisValue)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewInt32(s->ts.nsecs % 1000);
}


static JSValue jsZoneddatetimeGetOffset(JSContext *context, JSValueConst thisValue)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    int64_t offsetNanoseconds;
    int timeZoneId;
    char buffer[16];
    if (!s)
        return JS_EXCEPTION;
    timeZoneId = tiTimeZoneFindId(s->timeZone);
    if (timeZoneId >= 0) {
        int offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, s->ts.secs);
        offsetNanoseconds = (int64_t)offset_sec * 1000000000LL;
    } else {
        int returnValue = tiParseTemporalTimezoneString(s->timeZone, &offsetNanoseconds);
        if (returnValue != 0)
            offsetNanoseconds = 0;
    }
    {
        int64_t offSecond = offsetNanoseconds / 1000000000LL;
        int64_t absSecond = offSecond >= 0 ? offSecond : -offSecond;
        int hours = (int)(absSecond / 3600);
        int mins = (int)((absSecond % 3600) / 60);
        int secs = (int)(absSecond % 60);
        if (secs)
            snprintf(buffer, sizeof(buffer), "%c%02d:%02d:%02d",
                     offSecond >= 0 ? '+' : '-', hours, mins, secs);
        else
            snprintf(buffer, sizeof(buffer), "%c%02d:%02d",
                     offSecond >= 0 ? '+' : '-', hours, mins);
        return context->NewString(CString::FromArray(buffer));
    }
}

static JSValue js_zoneddatetime_get_offsetNanoseconds(JSContext *context, JSValueConst thisValue)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    int64_t offsetNanoseconds;
    int timeZoneId;
    if (!s)
        return JS_EXCEPTION;
    timeZoneId = tiTimeZoneFindId(s->timeZone);
    if (timeZoneId >= 0) {
        int offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, s->ts.secs);
        offsetNanoseconds = (int64_t)offset_sec * 1000000000LL;
    } else {
        int returnValue = tiParseTemporalTimezoneString(s->timeZone, &offsetNanoseconds);
        if (returnValue != 0)
            offsetNanoseconds = 0;
    }
    return context->NewInt64(offsetNanoseconds);
}

static JSValue jsZoneddatetimeGetEra(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    JSZonedDateTimeData *s;
    int calendarYear, calendarM, calendarDirect;
    TIEra era;
    int dummyEraYear;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, &s))
        return JS_EXCEPTION;
    if (s->calendar == CAL_ISO8601)
        return JS_UNDEFINED;
    calendarYear = (int)year; calendarM = month; calendarDirect = day;
    tiIsoToCalendarDate(s->calendar, (int)year, month, day, &calendarYear, &calendarM, &calendarDirect);
    tiCalendarEraAndEraYear(s->calendar, (int)year, month, day, calendarYear, &era, &dummyEraYear);
    if (era != TI_ERA_UNKNOWN)
        return context->NewString(tiEraName(era));
    return JS_UNDEFINED;
}


static JSValue js_zoneddatetime_get_eraYear(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    JSZonedDateTimeData *s;
    int calendarYear, calendarM, calendarDirect;
    TIEra era;
    int eraYear;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, &s))
        return JS_EXCEPTION;
    if (s->calendar == CAL_ISO8601)
        return JS_UNDEFINED;
    calendarYear = (int)year; calendarM = month; calendarDirect = day;
    tiIsoToCalendarDate(s->calendar, (int)year, month, day, &calendarYear, &calendarM, &calendarDirect);
    tiCalendarEraAndEraYear(s->calendar, (int)year, month, day, calendarYear, &era, &eraYear);
    if (era != TI_ERA_UNKNOWN)
        return context->NewInt32(eraYear);
    return JS_UNDEFINED;
}


static JSValue js_zoneddatetime_get_monthCode(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    JSZonedDateTimeData *s;
    int calendarYear, calendarM, calendarDirect;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, &s))
        return JS_EXCEPTION;
    calendarYear = (int)year; calendarM = month; calendarDirect = day;
    tiIsoToCalendarDate(s->calendar, (int)year, month, day, &calendarYear, &calendarM, &calendarDirect);
    return tiGetMonthCode(context, s->calendar, calendarYear, calendarM);
}



static JSValue js_zoneddatetime_get_inLeapYear(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    JSZonedDateTimeData *s;
    int calendarYear, calendarM, calendarDirect;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, &s))
        return JS_EXCEPTION;
    calendarYear = (int)year; calendarM = month; calendarDirect = day;
    tiIsoToCalendarDate(s->calendar, (int)year, month, day, &calendarYear, &calendarM, &calendarDirect);
    return context->NewBool(tiCalendarIsLeapYear(s->calendar, calendarYear));
}


static JSValue js_zoneddatetime_get_daysInYear(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    JSZonedDateTimeData *s;
    int calendarYear, calendarM, calendarDirect;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, &s))
        return JS_EXCEPTION;
    calendarYear = (int)year; calendarM = month; calendarDirect = day;
    tiIsoToCalendarDate(s->calendar, (int)year, month, day, &calendarYear, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDaysInYear(s->calendar, calendarYear));
}


static JSValue js_zoneddatetime_get_daysInWeek(JSContext *context, JSValueConst thisValue)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewInt32(7);
}

static JSValue js_zoneddatetime_get_monthsInYear(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    JSZonedDateTimeData *s;
    int calendarYear, calendarM, calendarDirect;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, &s))
        return JS_EXCEPTION;
    calendarYear = (int)year; calendarM = month; calendarDirect = day;
    tiIsoToCalendarDate(s->calendar, (int)year, month, day, &calendarYear, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarMonthsInYear(s->calendar, calendarYear));
}


static JSValue js_zoneddatetime_get_hoursInDay(JSContext *context, JSValueConst thisValue)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    int64_t offset_sec;
    int64_t localSecond, dayNumber;
    int64_t startTodayUtc, startTomorrowUtc;
    JSTimeSpec todayTs, tomorrowTs;
    int timeZoneId;

    if (!s)
        return JS_EXCEPTION;

    timeZoneId = tiTimeZoneFindId(s->timeZone);
    if (timeZoneId >= 0) {
        offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, s->ts.secs);
    } else {
        int64_t offsetNanoseconds = 0;
        int returnValue = tiParseTemporalTimezoneString(s->timeZone, &offsetNanoseconds);
        if (returnValue < 0)
            return context->ThrowRangeError("invalid time zone");
        offset_sec = offsetNanoseconds / 1000000000LL;
    }

    localSecond = s->ts.secs + offset_sec;
    dayNumber = floorDiv64(localSecond, 86400LL);

    if (timeZoneId >= 0) {
        startTodayUtc = tiGetStartOfDaySecond(timeZoneId, dayNumber * 86400LL);
        if (startTodayUtc == INT64_MIN)
            return context->ThrowRangeError("multiple instants found");
        startTomorrowUtc = tiGetStartOfDaySecond(timeZoneId, (dayNumber + 1) * 86400LL);
        if (startTomorrowUtc == INT64_MIN)
            return context->ThrowRangeError("multiple instants found");
    } else {
        startTodayUtc = dayNumber * 86400LL - offset_sec;
        startTomorrowUtc = (dayNumber + 1) * 86400LL - offset_sec;
    }

    todayTs.secs = startTodayUtc;
    todayTs.nsecs = 0;
    tomorrowTs.secs = startTomorrowUtc;
    tomorrowTs.nsecs = 0;

    if (!isValidEpochTimespec(&todayTs) || !isValidEpochTimespec(&tomorrowTs))
        return context->ThrowRangeError("hoursInDay out of range");

    return context->NewFloat64((double)(startTomorrowUtc - startTodayUtc) / 3600.0);
}


/* ISO day of week: 1=Monday, 7=Sunday */
static int zonedDateTimeIsoDayOfWeek(int year, int month, int day)
{
    /* Using Zeller's congruence variant for Gregorian calendar */
    int a = (14 - month) / 12;
    int y = year - a;
    int m = month + 12 * a - 2;
    int d = (day + y + y / 4 - y / 100 + y / 400 + (31 * m) / 12) % 7;
    /* d: 0=Sunday, 1=Monday, ..., 6=Saturday */
    return (d == 0) ? 7 : d;
}

/* ISO week computation: week 1 contains the first Thursday */
static void zonedDateTimeIsoWeek(int year, int month, int day, int *weekYear, int *weekNumber)
{
    int dow = zonedDateTimeIsoDayOfWeek(year, month, day);
    int ordinal = day;
    int m;
    for (m = 1; m < month; m++) {
        ordinal += plainDateDaysInMonth(year, m);
    }
    /* Find Thursday of current week */
    int thursdayOrdinal = ordinal + (4 - dow);
    /* Year of the Thursday */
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

static JSValue js_zoneddatetime_get_weekOfYear(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    int weekYear, weekNumber;
    JSZonedDateTimeData *s;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, &s))
        return JS_EXCEPTION;
    if (s->calendar != CAL_ISO8601)
        return JS_UNDEFINED;
    if (year < 1 || year > 9999)
        return JS_UNDEFINED;
    zonedDateTimeIsoWeek((int)year, month, day, &weekYear, &weekNumber);
    return context->NewInt32(weekNumber);
}


static JSValue js_zoneddatetime_get_yearOfWeek(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    int weekYear, weekNumber;
    JSZonedDateTimeData *s;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, &s))
        return JS_EXCEPTION;
    if (s->calendar != CAL_ISO8601)
        return JS_UNDEFINED;
    if (year < 1 || year > 9999)
        return JS_UNDEFINED;
    zonedDateTimeIsoWeek((int)year, month, day, &weekYear, &weekNumber);
    return context->NewInt64(weekYear);
}


static JSValue js_zoneddatetime_get_daysInMonth(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    JSZonedDateTimeData *s;
    int calendarYear, calendarM, calendarDirect;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, &s))
        return JS_EXCEPTION;
    calendarYear = (int)year; calendarM = month; calendarDirect = day;
    tiIsoToCalendarDate(s->calendar, (int)year, month, day, &calendarYear, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDaysInMonth(s->calendar, calendarYear, calendarM));
}


static JSValue js_zoneddatetime_get_dayOfYear(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    JSZonedDateTimeData *s;
    int calendarYear, calendarM, calendarDirect;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, &s))
        return JS_EXCEPTION;
    calendarYear = (int)year; calendarM = month; calendarDirect = day;
    tiIsoToCalendarDate(s->calendar, (int)year, month, day, &calendarYear, &calendarM, &calendarDirect);
    return context->NewInt32(tiCalendarDayOfYear(s->calendar, calendarYear, calendarM, calendarDirect));
}


static JSValue js_zoneddatetime_get_dayOfWeek(JSContext *context, JSValueConst thisValue)
{
    int64_t year;
    int month, day, hour, minute, second;
    int a, y, m, d;
    if (!zonedDateTimeGetLocalFields(context, thisValue, &year, &month, &day, &hour, &minute, &second, NULL))
        return JS_EXCEPTION;
    a = (14 - month) / 12;
    y = (int)year - a;
    m = month + 12 * a - 2;
    d = (day + y + y / 4 - y / 100 + y / 400 + (31 * m) / 12) % 7;
    return context->NewInt32((d == 0) ? 7 : d);
}


JSValue jsZoneddatetimeFrom(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues);

static JSValue jsZoneddatetimeCompare(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)thisValue;
    JSValue aValue, bValue;
    JSZonedDateTimeData *a, *b;
    jsInt128T nanosecondsA, nanosecondsB;
    aValue = jsZoneddatetimeFrom(context, JS_UNDEFINED, 1, argumentValues);
    if (JS_IsException(aValue))
        return JS_EXCEPTION;
    bValue = jsZoneddatetimeFrom(context, JS_UNDEFINED, 1, &argumentValues[1]);
    if (JS_IsException(bValue)) {
        context->FreeValue(aValue);
        return JS_EXCEPTION;
    }
    a = (JSZonedDateTimeData*)JS_GetOpaque(aValue, jsZoneddatetimeClassId);
    b = (JSZonedDateTimeData*)JS_GetOpaque(bValue, jsZoneddatetimeClassId);
    if (!a || !b) {
        context->FreeValue(aValue);
        context->FreeValue(bValue);
        return context->ThrowTypeError("invalid ZonedDateTime");
    }
    nanosecondsA = tiTimespecToNanoseconds(&a->ts);
    nanosecondsB = tiTimespecToNanoseconds(&b->ts);
    context->FreeValue(aValue);
    context->FreeValue(bValue);
    if (nanosecondsA < nanosecondsB)
        return context->NewInt32(-1);
    if (nanosecondsA > nanosecondsB)
        return context->NewInt32(1);
    return context->NewInt32(0);
}

static JSValue js_zoneddatetime_withCalendar(JSContext *context, JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    JSZonedDateTimeData *t;
    JSValue object;
    CalendarType cal;
    if (!s)
        return JS_EXCEPTION;
    if (tiResolveCalendarValue(context, argumentValues[0], &cal) < 0)
        return JS_EXCEPTION;
    t = (JSZonedDateTimeData*)jsMallocz(context, sizeof(*t));
    if (!t)
        return JS_EXCEPTION;
    *t = *s;
    t->calendar = cal;
    object = context->NewObjectClass((int)jsZoneddatetimeClassId);
    if (JS_IsException(object)) {
        jsFree(context, t);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(object, t);
    return object;
}

static JSValue js_zoneddatetime_startOfDay(JSContext *context, JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    int64_t localSecond;
    JSTimeSpec ts;
    int64_t offset_sec = 0;
    int timeZoneId;
    if (!s)
        return JS_EXCEPTION;
    /* Apply timezone offset to get local wall-clock time */
    timeZoneId = tiTimeZoneFindId(s->timeZone);
    if (timeZoneId >= 0) {
        offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, s->ts.secs);
    } else {
        int64_t offsetNanoseconds = 0;
        int returnValue = tiParseTemporalTimezoneString(s->timeZone, &offsetNanoseconds);
        if (returnValue == 0)
            offset_sec = offsetNanoseconds / 1000000000LL;
    }
    localSecond = s->ts.secs + offset_sec;
    /* Floor local time to start of local day */
    {
        int64_t days = localSecond / 86400LL;
        if (localSecond < 0 && localSecond % 86400LL != 0)
            days--;
        ts.secs = days * 86400LL;
        ts.nsecs = 0;
    }
    /* Convert local day start back to UTC, handling DST transitions at midnight */
    if (timeZoneId >= 0) {
        int64_t utcSecond = tiGetStartOfDaySecond(timeZoneId, ts.secs);
        if (utcSecond == INT64_MIN)
            return context->ThrowRangeError("multiple instants found");
        ts.secs = utcSecond;
    } else {
        ts.secs -= offset_sec;
    }
    return jsCreateZoneddatetime(context, &ts, s->timeZone, s->calendar);
}

static JSValue js_zoneddatetime_getTimeZoneTransition(JSContext *context, JSValueConst thisValue,
                                                        int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    JSValue directionValue;
    const char *str;
    size_t length;
    int isNext = -1;
    int64_t transSecond;
    int timeZoneId;
    JSTimeSpec ts;
    if (!s)
        return JS_EXCEPTION;
    if (JS_IsUndefined(argumentValues[0]))
        return context->ThrowTypeError("getTimeZoneTransition requires a direction argument");
    if (JS_IsString(argumentValues[0])) {
        str = context->ToCStringLen(&length, argumentValues[0]);
        if (!str)
            return JS_EXCEPTION;
        if (length == strlen(str) && strcmp(str, "next") == 0)
            isNext = 1;
        else if (length == strlen(str) && strcmp(str, "previous") == 0)
            isNext = 0;
        context->FreeCString(str);
        if (isNext < 0)
            return context->ThrowRangeError("invalid direction");
    } else if (JS_IsObject(argumentValues[0])) {
        directionValue = context->GetPropertyStr(argumentValues[0], CSTR("direction"));
        if (JS_IsException(directionValue))
            return JS_EXCEPTION;
        if (JS_IsUndefined(directionValue))
            return context->ThrowRangeError("invalid direction");
        str = context->ToCStringLen(&length, directionValue);
        context->FreeValue(directionValue);
        if (!str)
            return JS_EXCEPTION;
        if (length == strlen(str) && strcmp(str, "next") == 0)
            isNext = 1;
        else if (length == strlen(str) && strcmp(str, "previous") == 0)
            isNext = 0;
        context->FreeCString(str);
        if (isNext < 0)
            return context->ThrowRangeError("invalid direction");
    } else {
        return context->ThrowTypeError("options must be an object");
    }
    timeZoneId = tiTimeZoneFindId(s->timeZone);
    if (timeZoneId < 0)
        return JS_NULL;
    if (isNext)
        transSecond = tiTimeZoneNextTransitionAt(timeZoneId, s->ts.secs, (int)s->ts.nsecs);
    else
        transSecond = tiTimeZonePreviousTransitionAt(timeZoneId, s->ts.secs, (int)s->ts.nsecs);
    if (transSecond == INT64_MIN)
        return JS_NULL;
    ts.secs = transSecond;
    ts.nsecs = 0;
    return jsCreateZoneddatetime(context, &ts, s->timeZone, s->calendar);
}

static void zonedDateTimeEpochToDatetime(int64_t epochSecond, int epochNanosecond,
                                   int *year, int *month, int *day,
                                   int *hour, int *minute, int *second,
                                   int *ms, int *us, int *ns)
{
    int64_t days = epochSecond / 86400;
    int64_t secondOfDay = epochSecond % 86400;
    if (secondOfDay < 0) {
        secondOfDay += 86400;
        days -= 1;
    }
    int64_t ordinal1970 = plainDateTimeToOrdinalDays(1970, 1, 1);
    int64_t ordinal = ordinal1970 + days;
    plainDateTimeFromOrdinalDays(ordinal, year, month, day);
    *hour = (int)(secondOfDay / 3600);
    secondOfDay %= 3600;
    *minute = (int)(secondOfDay / 60);
    *second = (int)(secondOfDay % 60);
    *ms = epochNanosecond / 1000000;
    epochNanosecond %= 1000000;
    *us = epochNanosecond / 1000;
    *ns = epochNanosecond % 1000;
}

/* Convert a ZonedDateTime instant to local wall-clock ISO date/time */
void tiZoneddatetimeToLocal(const char *timeZone, int64_t epochSecond, int epochNanosecond,
                                      int64_t *outYear, int *outMonth, int *outDay,
                                      int *outHour, int *outMinute, int *outSecond,
                                      int *outMilliseconds, int *outMicroseconds, int *outNanoseconds)
{
    int64_t localSecond = epochSecond;
    int localNanosecond = epochNanosecond;
    int timeZoneId = tiTimeZoneFindId(timeZone);
    if (timeZoneId >= 0) {
        int offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, epochSecond);
        localSecond += offset_sec;
    } else {
        int64_t offsetNanoseconds = 0;
        if (tiParseTemporalTimezoneString(timeZone, &offsetNanoseconds) == 0) {
            int64_t offset_sec = offsetNanoseconds / 1000000000LL;
            int offsetNanosecond = (int)(offsetNanoseconds % 1000000000LL);
            localSecond += offset_sec;
            localNanosecond += offsetNanosecond;
            if (localNanosecond >= 1000000000) {
                localNanosecond -= 1000000000;
                localSecond += 1;
            } else if (localNanosecond < 0) {
                localNanosecond += 1000000000;
                localSecond -= 1;
            }
        }
    }
    tiEpochSecondToDate(localSecond, outYear, outMonth, outDay, outHour, outMinute, outSecond);
    if (outMilliseconds)
        *outMilliseconds = localNanosecond / 1000000;
    if (outMicroseconds)
        *outMicroseconds = (localNanosecond / 1000) % 1000;
    if (outNanoseconds)
        *outNanoseconds = localNanosecond % 1000;
}

/* Spec AddZonedDateTime for ISO-like calendars.
   Returns 0 on success, -1 on error. */
int tiZoneddatetimeAddDurationIso(const char *timeZone, CalendarType calendar,
                                       JSTimeSpec origin, JSDurationData *duration,
                                       int overflowConstrain, JSTimeSpec *out)
{
    /* Time-only path: exact instant arithmetic (AddInstant) */
    if (duration->years == 0 && duration->months == 0 && duration->weeks == 0 && duration->days == 0) {
        jsInt128T totalNanoseconds = tiTimespecToNanoseconds(&origin);
        totalNanoseconds += tiDurationTimeFieldsToNanoseconds(duration);
        jsInt128T limit = (jsInt128T)INSTANT_MAX_SECS * 1000000000LL;
        if (totalNanoseconds < -limit || totalNanoseconds > limit)
            return -1;
        tiNanosecondsToTimespec(totalNanoseconds, out);
        return 0;
    }

    /* Extract local wall-clock date/time */
    int64_t year64;
    int y, m, d, h, minimum, sec, ms, us, ns;
    tiZoneddatetimeToLocal(timeZone, origin.secs, (int)origin.nsecs, &year64, &m, &d, &h, &minimum, &sec, &ms, &us, &ns);
    y = (int)year64;

    /* Add date portion in ISO-like calendar space */
    int ay, am, ad;
    if (tiIsoCalendarDateAdd(y, m, d,
                                  duration->years, duration->months, duration->weeks, duration->days,
                                  &ay, &am, &ad) < 0) {
        return -1;
    }
    if (!tiIsDateWithinIsoLimits(ay, am, ad))
        return -1;

    /* Combine new date with original local time */
    int64_t days = plainDateTimeToOrdinalDays(ay, am, ad);
    int64_t localSecond = (days - 719162) * 86400LL + h * 3600LL + minimum * 60LL + sec;
    int localNanosecond = ms * 1000000 + us * 1000 + ns;

    /* Convert local back to UTC with compatible disambiguation */
    int timeZoneId = tiTimeZoneFindId(timeZone);
    int64_t utcSecond;
    if (timeZoneId >= 0) {
        int offset_sec;
        if (tiTimeZoneLocalToUtc(timeZoneId, localSecond, 2, &utcSecond, &offset_sec) < 0)
            return -1;
    } else {
        int64_t offsetNanoseconds = 0;
        if (tiParseTemporalTimezoneString(timeZone, &offsetNanoseconds) < 0)
            return -1;
        int64_t offset_sec = offsetNanoseconds / 1000000000LL;
        int offsetNanosecond = (int)(offsetNanoseconds % 1000000000LL);
        utcSecond = localSecond - offset_sec;
        localNanosecond -= offsetNanosecond;
        if (localNanosecond < 0) {
            localNanosecond += 1000000000;
            utcSecond -= 1;
        } else if (localNanosecond >= 1000000000) {
            localNanosecond -= 1000000000;
            utcSecond += 1;
        }
    }

    /* Add time portion via instant arithmetic (AddInstant) */
    jsInt128T totalNanoseconds = tiSecondNanosecondToNanoseconds(utcSecond, (uint32_t)localNanosecond);
    totalNanoseconds += tiDurationTimeFieldsToNanoseconds(duration);

    jsInt128T limit = (jsInt128T)INSTANT_MAX_SECS * 1000000000LL;
    if (totalNanoseconds < -limit || totalNanoseconds > limit)
        return -1;

    tiNanosecondsToTimespec(totalNanoseconds, out);
    return 0;
}

/* Spec DifferenceZonedDateTime for ISO-like calendars.
   Returns 0 on success, -1 on error. */
int tiZoneddatetimeDifferenceIso(const char *timeZone, CalendarType calendar,
                                     JSTimeSpec start, JSTimeSpec end,
                                     TIUnit largestUnit, JSDurationData *out)
{
    memset(out, 0, sizeof(*out));

    /* Convert to wall-clock PlainDateTimes */
    int64_t y164, y264;
    int y1, m1, d1, h1, min1, sec1, ms1, us1, ns1;
    int y2, m2, d2, h2, min2, sec2, ms2, us2, ns2;
    tiZoneddatetimeToLocal(timeZone, start.secs, (int)start.nsecs, &y164, &m1, &d1, &h1, &min1, &sec1, &ms1, &us1, &ns1);
    tiZoneddatetimeToLocal(timeZone, end.secs, (int)end.nsecs, &y264, &m2, &d2, &h2, &min2, &sec2, &ms2, &us2, &ns2);
    y1 = (int)y164;
    y2 = (int)y264;

    jsInt128T ns1128 = tiTimespecToNanoseconds(&start);
    jsInt128T ns2128 = tiTimespecToNanoseconds(&end);
    jsInt128T nsDiff = ns2128 - ns1128;

    if (largestUnit <= TI_UNIT_DAY) {
        if (nsDiff == 0)
            return 0;

        int polyfillSign = (nsDiff < 0) ? 1 : -1;

        if (y1 == y2 && m1 == m2 && d1 == d2) {
            /* Same wall-clock calendar day: return instant difference */
            int sign = (nsDiff < 0) ? -1 : 1;
            int64_t absNanoseconds = (int64_t)(nsDiff >= 0 ? nsDiff : -nsDiff);
            int64_t totalSeconds = absNanoseconds / 1000000000LL;
            int64_t ns = absNanoseconds % 1000000000LL;
            int64_t totalMinutes = totalSeconds / 60;
            int64_t seconds = totalSeconds % 60;
            int64_t totalHours = totalMinutes / 60;
            int64_t minutes = totalMinutes % 60;
            int64_t hours = totalHours;
            out->hours = sign * hours;
            out->minutes = sign * minutes;
            out->seconds = sign * seconds;
            out->milliseconds = sign * (ns / 1000000LL);
            ns %= 1000000LL;
            out->microseconds.int128Value = sign * (ns / 1000LL);
            out->nanoseconds.int128Value = sign * (ns % 1000LL);
        } else {
            /* dayCorrection algorithm per spec */
            int dayCorrection = 0;
            int maxDayCorrection = (polyfillSign == -1) ? 2 : 1;
            int64_t timeDiffNs = ((h2 - h1) * 3600LL + (min2 - min1) * 60LL + (sec2 - sec1)) * 1000000000LL
                               + (ms2 - ms1) * 1000000LL + (us2 - us1) * 1000LL + (ns2 - ns1);
            int timeSign = (timeDiffNs < 0) ? -1 : (timeDiffNs > 0) ? 1 : 0;
            if (timeSign == polyfillSign)
                dayCorrection++;

            int intY = y2, intM = m2, intDirect = d2;
            int64_t remNs = 0;
            int timeZoneId = tiTimeZoneFindId(timeZone);

            for (; dayCorrection <= maxDayCorrection; dayCorrection++) {
                int64_t endDays = plainDateTimeToOrdinalDays(y2, m2, d2);
                int64_t intDays = endDays + dayCorrection * polyfillSign;
                int64_t intEpochSecond = (intDays - 719162) * 86400LL;
                int64_t temporaryY64;
                int temporaryH, temporaryMinimum, temporarySecond;
                tiEpochSecondToDate(intEpochSecond, &temporaryY64, &intM, &intDirect, &temporaryH, &temporaryMinimum, &temporarySecond);
                intY = (int)temporaryY64;

                int64_t localSecond = (intDays - 719162) * 86400LL
                                  + h1 * 3600LL + min1 * 60LL + sec1;
                int localNanosecond = ms1 * 1000000 + us1 * 1000 + ns1;

                int64_t utcSecond;
                if (timeZoneId >= 0) {
                    int offset_sec;
                    if (tiTimeZoneLocalToUtc(timeZoneId, localSecond, 2, &utcSecond, &offset_sec) < 0)
                        return -1;
                } else {
                    int64_t offsetNanoseconds = 0;
                    if (tiParseTemporalTimezoneString(timeZone, &offsetNanoseconds) < 0)
                        return -1;
                    int64_t offset_sec = offsetNanoseconds / 1000000000LL;
                    utcSecond = localSecond - offset_sec;
                }

                jsInt128T intermediateNs = tiSecondNanosecondToNanoseconds(utcSecond, (uint32_t)localNanosecond);
                remNs = (int64_t)(ns2128 - intermediateNs);
                int remSign = (remNs < 0) ? -1 : (remNs > 0) ? 1 : 0;
                if (remSign != polyfillSign) {
                    break;
                }
            }

            TIUnit dateLargestUnit = (largestUnit <= TI_UNIT_DAY) ? largestUnit : TI_UNIT_DAY;
            int64_t dateYears = 0, dateMonths = 0, dateWeeks = 0, dateDays = 0;
            tiIsoCalendarDateUntil(y1, m1, d1, intY, intM, intDirect,
                                        dateLargestUnit,
                                        &dateYears, &dateMonths, &dateWeeks, &dateDays);

            out->years = dateYears;
            out->months = dateMonths;
            out->weeks = dateWeeks;
            out->days = dateDays;

            int sign = (remNs < 0) ? -1 : 1;
            int64_t absNanoseconds = remNs >= 0 ? remNs : -remNs;
            int64_t totalSeconds = absNanoseconds / 1000000000LL;
            int64_t ns = absNanoseconds % 1000000000LL;
            int64_t totalMinutes = totalSeconds / 60;
            int64_t seconds = totalSeconds % 60;
            int64_t totalHours = totalMinutes / 60;
            int64_t minutes = totalMinutes % 60;
            int64_t hours = totalHours;
            out->hours = sign * hours;
            out->minutes = sign * minutes;
            out->seconds = sign * seconds;
            out->milliseconds = sign * (ns / 1000000LL);
            ns %= 1000000LL;
            out->microseconds.int128Value = sign * (ns / 1000LL);
            out->nanoseconds.int128Value = sign * (ns % 1000LL);
        }
    } else {
        /* Time units: instant difference */
        out->nanoseconds.int128Value = nsDiff;
        tiBalanceTimeDuration(out, largestUnit);
    }
    return 0;
}

static JSValue jsZoneddatetimeDifference(JSContext *context, JSValueConst thisValue,
                                            int argumentCount, JSValueConst *argumentValues, int isUntil)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    JSValue otherValue;
    JSZonedDateTimeData *other;
    JSDurationData d = {0};
    TIUnit largestUnit = TI_UNIT_INVALID;
    TIUnit smallestUnit = TI_UNIT_INVALID;
    int64_t roundingIncrement = 1;
    TIRoundingMode roundingMode = ROUND_TRUNC;
    if (!s)
        return JS_EXCEPTION;
    otherValue = jsZoneddatetimeFrom(context, JS_UNDEFINED, 1, argumentValues);
    if (JS_IsException(otherValue))
        return JS_EXCEPTION;
    other = (JSZonedDateTimeData*)JS_GetOpaque(otherValue, jsZoneddatetimeClassId);
    if (!other) {
        context->FreeValue(otherValue);
        return context->ThrowTypeError("invalid ZonedDateTime");
    }
    if (s->calendar != other->calendar) {
        context->FreeValue(otherValue);
        return context->ThrowRangeError("calendars must be the same");
    }
    JSTimeSpec otherTs = other->ts;
    char otherTimeZone[64];
    pstrcpy(otherTimeZone, sizeof(otherTimeZone), other->timeZone);
    context->FreeValue(otherValue);
    other = NULL;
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
    }
    if (smallestUnit == TI_UNIT_INVALID)
        smallestUnit = TI_UNIT_NANOSECOND;
    if (largestUnit == TI_UNIT_INVALID || largestUnit == TI_UNIT_AUTO)
        largestUnit = (smallestUnit < TI_UNIT_HOUR) ? smallestUnit : TI_UNIT_HOUR;

    if (largestUnit > smallestUnit) {
        return context->ThrowRangeError("invalid unit combination");
    }
    if (largestUnit <= TI_UNIT_DAY && (s->ts.secs != otherTs.secs || s->ts.nsecs != otherTs.nsecs) &&
        !tiTimezonesAreEqual(s->timeZone, otherTimeZone)) {
        return context->ThrowRangeError("cannot compute difference between different time zones");
    }

    /* roundingIncrement validation for time units */
    if (smallestUnit >= TI_UNIT_HOUR) {
        int64_t maximum = 0;
        switch (smallestUnit) {
        case TI_UNIT_HOUR:        maximum = 24; break;
        case TI_UNIT_MINUTE:      maximum = 60; break;
        case TI_UNIT_SECOND:      maximum = 60; break;
        case TI_UNIT_MILLISECOND: maximum = 1000; break;
        case TI_UNIT_MICROSECOND: maximum = 1000; break;
        case TI_UNIT_NANOSECOND:  maximum = 1000; break;
        default: break;
        }
        if (maximum > 0 && (roundingIncrement >= maximum || maximum % roundingIncrement != 0))
            return context->ThrowRangeError("roundingIncrement does not divide evenly into the unit");
    }

    /* Convert to wall-clock PlainDateTimes */
    int64_t epochSec1 = s->ts.secs;
    int epochNsec1 = (int)s->ts.nsecs;
    zonedDateTimeApplyTimezoneOffset(context, s, &epochSec1, &epochNsec1);
    int y1, m1, d1, h1, min1, sec1, ms1, us1, ns1;
    zonedDateTimeEpochToDatetime(epochSec1, epochNsec1, &y1, &m1, &d1, &h1, &min1, &sec1, &ms1, &us1, &ns1);

    int64_t epochSec2 = otherTs.secs;
    int epochNsec2 = (int)otherTs.nsecs;
    JSZonedDateTimeData otherTemporary = {0};
    otherTemporary.ts = otherTs;
    pstrcpy(otherTemporary.timeZone, sizeof(otherTemporary.timeZone), otherTimeZone);
    zonedDateTimeApplyTimezoneOffset(context, &otherTemporary, &epochSec2, &epochNsec2);
    int y2, m2, d2, h2, min2, sec2, ms2, us2, ns2;
    zonedDateTimeEpochToDatetime(epochSec2, epochNsec2, &y2, &m2, &d2, &h2, &min2, &sec2, &ms2, &us2, &ns2);

    jsInt128T diffNanoseconds = tiTimespecToNanoseconds(&otherTs)
                     - tiTimespecToNanoseconds(&s->ts);

    if (largestUnit <= TI_UNIT_DAY) {
        if (s->calendar == CAL_ISO8601 || s->calendar == CAL_GREGORY ||
            s->calendar == CAL_BUDDHIST || s->calendar == CAL_ROC || s->calendar == CAL_JAPANESE) {
            /* Spec DifferenceZonedDateTime algorithm for ISO-like calendars */
            jsInt128T ns1128 = tiTimespecToNanoseconds(&s->ts);
            jsInt128T ns2128 = tiTimespecToNanoseconds(&otherTs);
            jsInt128T nsDiff = ns2128 - ns1128;
            if (nsDiff == 0) {
                memset(&d, 0, sizeof(d));
            } else {
                int polyfillSign = (nsDiff < 0) ? 1 : -1;
                if (y1 == y2 && m1 == m2 && d1 == d2) {
                    /* Same wall-clock calendar day: return instant difference */
                    int sign = (nsDiff < 0) ? -1 : 1;
                    int64_t absNanoseconds = (int64_t)(nsDiff >= 0 ? nsDiff : -nsDiff);
                    int64_t totalSeconds = absNanoseconds / 1000000000LL;
                    int64_t ns = absNanoseconds % 1000000000LL;
                    int64_t totalMinutes = totalSeconds / 60;
                    int64_t seconds = totalSeconds % 60;
                    int64_t totalHours = totalMinutes / 60;
                    int64_t minutes = totalMinutes % 60;
                    int64_t hours = totalHours;
                    memset(&d, 0, sizeof(d));
                    d.hours = sign * hours;
                    d.minutes = sign * minutes;
                    d.seconds = sign * seconds;
                    d.milliseconds = sign * (ns / 1000000LL);
                    ns %= 1000000LL;
                    d.microseconds.int128Value = sign * (ns / 1000LL);
                    d.nanoseconds.int128Value = sign * (ns % 1000LL);
                } else {
                    /* dayCorrection algorithm */
                    int dayCorrection = 0;
                    int maxDayCorrection = (polyfillSign == -1) ? 2 : 1;
                    int64_t timeDiffNs = ((h2 - h1) * 3600LL + (min2 - min1) * 60LL + (sec2 - sec1)) * 1000000000LL
                                       + (ms2 - ms1) * 1000000LL + (us2 - us1) * 1000LL + (ns2 - ns1);
                    int timeSign = (timeDiffNs < 0) ? -1 : (timeDiffNs > 0) ? 1 : 0;
                    if (timeSign == polyfillSign) {
                        dayCorrection++;
                    }
                    int intY = y2, intM = m2, intDirect = d2;
                    int64_t remNs = 0;
                    int found = 0;
                    for (; dayCorrection <= maxDayCorrection; dayCorrection++) {
                        int64_t endDays = plainDateTimeToOrdinalDays(y2, m2, d2);
                        int64_t intDays = endDays + dayCorrection * polyfillSign;
                        int64_t intEpochSecond = (intDays - 719162) * 86400LL;
                        int64_t temporaryY64;
                        int temporaryH, temporaryMinimum, temporarySecond;
                        tiEpochSecondToDate(intEpochSecond, &temporaryY64, &intM, &intDirect,
                                             &temporaryH, &temporaryMinimum, &temporarySecond);
                        intY = (int)temporaryY64;
                        int64_t localSecond = (intDays - 719162) * 86400LL
                                          + h1 * 3600LL + min1 * 60LL + sec1;
                        int localNanosecond = ms1 * 1000000 + us1 * 1000 + ns1;
                        int timeZoneId = tiTimeZoneFindId(s->timeZone);
                        int64_t utcSecond;
                        if (timeZoneId >= 0) {
                            int offset_sec;
                            if (tiTimeZoneLocalToUtc(timeZoneId, localSecond, 2, &utcSecond, &offset_sec) < 0)
                                return context->ThrowRangeError("multiple instants found");
                        } else {
                            int64_t offsetNanoseconds = 0;
                            if (tiParseTemporalTimezoneString(s->timeZone, &offsetNanoseconds) < 0)
                                return context->ThrowRangeError("unsupported time zone for difference");
                            int64_t offset_sec = offsetNanoseconds / 1000000000LL;
                            utcSecond = localSecond - offset_sec;
                        }
                        jsInt128T intermediateNs = tiSecondNanosecondToNanoseconds(utcSecond, (uint32_t)localNanosecond);
                        remNs = (int64_t)(ns2128 - intermediateNs);
                        int remSign = (remNs < 0) ? -1 : (remNs > 0) ? 1 : 0;
                        if (remSign != polyfillSign) {
                            found = 1;
                            break;
                        }
                    }
                    if (!found) {
                        /* Should not happen per spec; use last remNs */
                    }
                    TIUnit dateLargestUnit = (largestUnit <= TI_UNIT_DAY) ? largestUnit : TI_UNIT_DAY;
                    int64_t dateYears = 0, dateMonths = 0, dateWeeks = 0, dateDays = 0;
                    tiIsoCalendarDateUntil(y1, m1, d1, intY, intM, intDirect,
                                                dateLargestUnit,
                                                &dateYears, &dateMonths, &dateWeeks, &dateDays);
                    memset(&d, 0, sizeof(d));
                    d.years = dateYears;
                    d.months = dateMonths;
                    d.weeks = dateWeeks;
                    d.days = dateDays;
                    int sign = (remNs < 0) ? -1 : 1;
                    int64_t absNanoseconds = remNs >= 0 ? remNs : -remNs;
                    int64_t totalSeconds = absNanoseconds / 1000000000LL;
                    int64_t ns = absNanoseconds % 1000000000LL;
                    int64_t totalMinutes = totalSeconds / 60;
                    int64_t seconds = totalSeconds % 60;
                    int64_t totalHours = totalMinutes / 60;
                    int64_t minutes = totalMinutes % 60;
                    int64_t hours = totalHours;
                    d.hours = sign * hours;
                    d.minutes = sign * minutes;
                    d.seconds = sign * seconds;
                    d.milliseconds = sign * (ns / 1000000LL);
                    ns %= 1000000LL;
                    d.microseconds.int128Value = sign * (ns / 1000LL);
                    d.nanoseconds.int128Value = sign * (ns % 1000LL);
                }
            }
        } else {
            /* Non-ISO calendar: fallback to wall-clock PlainDateTime difference */
            if (largestUnit == TI_UNIT_YEAR || largestUnit == TI_UNIT_MONTH) {
                int sCalendarY, sCalendarM, sCalendarDirect;
                int oCalendarY, oCalendarM, oCalendarDirect;
                tiIsoToCalendarDate(s->calendar, y1, m1, d1, &sCalendarY, &sCalendarM, &sCalendarDirect);
                tiIsoToCalendarDate(s->calendar, y2, m2, d2, &oCalendarY, &oCalendarM, &oCalendarDirect);
                tiCalendarDatetimeDifference(s->calendar,
                    sCalendarY, sCalendarM, sCalendarDirect, h1, min1, sec1, ms1, us1, ns1,
                    oCalendarY, oCalendarM, oCalendarDirect, h2, min2, sec2, ms2, us2, ns2,
                    largestUnit, &d);
            } else {
                tiIsoDatetimeDifference(y1, m1, d1, h1, min1, sec1, ms1, us1, ns1,
                                            y2, m2, d2, h2, min2, sec2, ms2, us2, ns2,
                                            largestUnit, &d);
            }
        }
        if (smallestUnit != TI_UNIT_NANOSECOND || roundingIncrement != 1) {
            TIRoundingMode rm = isUntil ? roundingMode : tiNegateRoundingMode(roundingMode);
            if (tiRoundRelativeDurationIso(context,
                                                y1, m1, d1, h1, min1, sec1, ms1, us1, ns1,
                                                &d, largestUnit, smallestUnit, roundingIncrement,
                                                rm, TRUE, &d) < 0)
                return JS_EXCEPTION;
        }
        if (s->calendar != CAL_ISO8601 && s->calendar != CAL_GREGORY &&
            s->calendar != CAL_BUDDHIST && s->calendar != CAL_ROC && s->calendar != CAL_JAPANESE) {
            tiBalanceTimeDuration(&d, largestUnit);
        }
    } else {
        /* Time units: use instant difference */
        if (smallestUnit != TI_UNIT_NANOSECOND || roundingIncrement != 1) {
            jsInt128T unitNanoseconds = 1;
            switch (smallestUnit) {
            case TI_UNIT_HOUR:        unitNanoseconds = 3600000000000LL; break;
            case TI_UNIT_MINUTE:      unitNanoseconds = 60000000000LL; break;
            case TI_UNIT_SECOND:      unitNanoseconds = 1000000000LL; break;
            case TI_UNIT_MILLISECOND: unitNanoseconds = 1000000LL; break;
            case TI_UNIT_MICROSECOND: unitNanoseconds = 1000LL; break;
            case TI_UNIT_NANOSECOND:  unitNanoseconds = 1LL; break;
            default: break;
            }
            TIRoundingMode rm = isUntil ? roundingMode : tiNegateRoundingMode(roundingMode);
            diffNanoseconds = tiRoundToIncrement128(diffNanoseconds, unitNanoseconds * roundingIncrement, rm);
        }
        d.nanoseconds.int128Value = diffNanoseconds;
        tiBalanceTimeDuration(&d, largestUnit);
    }

    if (!isUntil) {
        d.years = -d.years;
        d.months = -d.months;
        d.weeks = -d.weeks;
        d.days = -d.days;
        d.hours = -d.hours;
        d.minutes = -d.minutes;
        d.seconds = -d.seconds;
        d.milliseconds = -d.milliseconds;
        jsInt128T us = d.microseconds.int128Value;
        d.microseconds.int128Value = -us;
        jsInt128T ns = d.nanoseconds.int128Value;
        d.nanoseconds.int128Value = -ns;
    }

    return jsCreateDuration(context, &d);
}

static JSValue jsZoneddatetimeRound(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    JSValue options;
    const char *unitString;
    int64_t unitNanoseconds, increment = 1;
    TIRoundingMode mode = ROUND_TRUNC;
    jsInt128T totalNanoseconds, roundedNanoseconds;
    JSTimeSpec result;
    
    if (!s)
        return JS_EXCEPTION;
    if (JS_IsUndefined(argumentValues[0]))
        return context->ThrowTypeError("round requires an options object");

    if (JS_IsString(argumentValues[0])) {
        TIUnit unit;
        size_t length;
        unitString = context->ToCStringLen(&length, argumentValues[0]);
        if (!unitString)
            return JS_EXCEPTION;
        unit = tiStringToUnit(unitString, length);
        context->FreeCString(unitString);
        if (unit == TI_UNIT_INVALID)
            return context->ThrowRangeError("invalid smallestUnit");
        unitNanoseconds = tiUnitToNanoseconds(unit);
        options = JS_NULL;
        mode = ROUND_HALF_EXPAND;
    } else if (JS_IsObject(argumentValues[0])) {
        TIUnit unit;
        options = context->DupValue(argumentValues[0]);
        
        if (tiGetRoundingIncrementOption(context, options, &increment) < 0) {
            context->FreeValue(options);
            return JS_EXCEPTION;
        }
        if (tiGetRoundingModeOption(context, options, &mode) < 0) {
            context->FreeValue(options);
            return JS_EXCEPTION;
        }
        
        if (tiParseUnitOption(context, options, CSTR("smallestUnit"), &unit, 0, (TIUnit)0) < 0) {
            context->FreeValue(options);
            return JS_EXCEPTION;
        }
        unitNanoseconds = tiUnitToNanoseconds(unit);
        
        context->FreeValue(options);
    } else {
        return context->ThrowTypeError("round requires an options object");
    }
    
    if (unitNanoseconds == 0)
        return context->ThrowRangeError("invalid smallestUnit");
    
    {
        int64_t maximum;
        int inclusive;
        switch (unitNanoseconds) {
        case 86400000000000LL: maximum = 1; inclusive = 1; break;
        case 3600000000000LL: maximum = 24; inclusive = 0; break;
        case 60000000000LL:   maximum = 60; inclusive = 0; break;
        case 1000000000LL:    maximum = 60; inclusive = 0; break;
        case 1000000LL:       maximum = 1000; inclusive = 0; break;
        case 1000LL:          maximum = 1000; inclusive = 0; break;
        case 1LL:             maximum = 1000; inclusive = 0; break;
        default:              maximum = 0; inclusive = 0; break;
        }
        if ((inclusive ? increment > maximum : increment >= maximum) || maximum % increment != 0) {
            return context->ThrowRangeError("roundingIncrement does not divide evenly into the unit");
        }
    }

    if (unitNanoseconds == 86400000000000LL) {
        /* Day rounding: use GetStartOfDay for day boundaries */
        int64_t offset_sec = 0;
        int64_t localSecond, dayNumber;
        int64_t startTodayUtc, startTomorrowUtc;
        int64_t dayLengthNanoseconds;
        int64_t diffNanoseconds;
        int timeZoneId = tiTimeZoneFindId(s->timeZone);
        if (timeZoneId >= 0) {
            offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, s->ts.secs);
        } else {
            int64_t offsetNanoseconds = 0;
            int returnValue = tiParseTemporalTimezoneString(s->timeZone, &offsetNanoseconds);
            if (returnValue != 0)
                return context->ThrowRangeError("unsupported time zone");
            offset_sec = (int)(offsetNanoseconds / 1000000000LL);
        }
        localSecond = s->ts.secs + offset_sec;
        dayNumber = floorDiv64(localSecond, 86400LL);
        if (timeZoneId >= 0) {
            startTodayUtc = tiGetStartOfDaySecond(timeZoneId, dayNumber * 86400LL);
            startTomorrowUtc = tiGetStartOfDaySecond(timeZoneId, (dayNumber + 1) * 86400LL);
        } else {
            startTodayUtc = dayNumber * 86400LL - offset_sec;
            startTomorrowUtc = (dayNumber + 1) * 86400LL - offset_sec;
        }
        {
            JSTimeSpec todayTs, tomorrowTs;
            todayTs.secs = startTodayUtc;
            todayTs.nsecs = 0;
            tomorrowTs.secs = startTomorrowUtc;
            tomorrowTs.nsecs = 0;
            if (!isValidEpochTimespec(&todayTs) || !isValidEpochTimespec(&tomorrowTs))
                return context->ThrowRangeError("outside representable range");
        }
        dayLengthNanoseconds = (startTomorrowUtc - startTodayUtc) * 1000000000LL;
        {
            jsInt128T instantNanoseconds = tiTimespecToNanoseconds(&s->ts);
            jsInt128T endNanoseconds = (jsInt128T)startTomorrowUtc * 1000000000LL;
            /* Handle the case where a transition starts after midnight and falls back
               to before midnight, and pieces of two calendar days are interleaved.
               https://github.com/tc39/proposal-temporal/issues/3312 */
            if (instantNanoseconds >= endNanoseconds) {
                instantNanoseconds = endNanoseconds - 1;
            }
            diffNanoseconds = (int64_t)(instantNanoseconds - (jsInt128T)startTodayUtc * 1000000000LL);
        }
        if (dayLengthNanoseconds > 0) {
            int64_t roundedDiff = tiRoundToIncrementAsIfPositive(diffNanoseconds, dayLengthNanoseconds, mode);
            roundedNanoseconds = (jsInt128T)startTodayUtc * 1000000000LL + roundedDiff;
        } else {
            roundedNanoseconds = tiTimespecToNanoseconds(&s->ts);
        }
    } else {
        /* Round in local time: apply offset, round, subtract offset */
        int64_t offsetNanoseconds = 0;
        {
            int returnValue = tiParseTemporalTimezoneString(s->timeZone, &offsetNanoseconds);
            if (returnValue == 0) {
                totalNanoseconds = tiTimespecToNanoseconds(&s->ts);
                totalNanoseconds += offsetNanoseconds;
                {
                    jsInt128T incrementNanoseconds = unitNanoseconds * increment;
                    roundedNanoseconds = tiRoundToIncrementAsIfPositive128(totalNanoseconds, incrementNanoseconds, mode);
                }
                roundedNanoseconds -= offsetNanoseconds;
            } else {
                totalNanoseconds = tiTimespecToNanoseconds(&s->ts);
                {
                    jsInt128T incrementNanoseconds = unitNanoseconds * increment;
                    roundedNanoseconds = tiRoundToIncrementAsIfPositive128(totalNanoseconds, incrementNanoseconds, mode);
                }
            }
        }
    }

    tiNanosecondsToTimespec(roundedNanoseconds, &result);

    return jsCreateZoneddatetime(context, &result, s->timeZone, s->calendar);
}

static JSValue js_zoneddatetime_withTimeZone(JSContext *context, JSValueConst thisValue,
                                               int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    JSZonedDateTimeData *t;
    JSValue object;
    const char *str;
    int64_t offsetNanoseconds;
    int returnValue;
    if (!s)
        return JS_EXCEPTION;
    if (!JS_IsString(argumentValues[0]))
        return context->ThrowTypeError("timeZone must be a string");
    str = context->ToCString(argumentValues[0]);
    if (!str)
        return JS_EXCEPTION;
    /* Validate timezone string */
    returnValue = tiParseTemporalTimezoneString(str, &offsetNanoseconds);
    if (returnValue < 0) {
        context->FreeCString(str);
        return context->ThrowRangeError("unsupported time zone");
    }
    t = (JSZonedDateTimeData*)jsMallocz(context, sizeof(*t));
    if (!t) {
        context->FreeCString(str);
        return JS_EXCEPTION;
    }
    *t = *s;
    {
        size_t length = strlen(str);
        const char *bracketOpen = strchr(str, '[');
        if (bracketOpen) {
            const char *bracketClose = strchr(bracketOpen, ']');
            if (bracketClose && bracketClose[1] == '\0') {
                int innerLength = (int)(bracketClose - bracketOpen - 1);
                if (innerLength > 0 && innerLength < (int)sizeof(t->timeZone)) {
                    memcpy(t->timeZone, bracketOpen + 1, (size_t)innerLength);
                    t->timeZone[innerLength] = '\0';
                }
            }
        } else {
            int isUtc = (length == 3 && (str[0] == 'U' || str[0] == 'u') &&
                          (str[1] == 'T' || str[1] == 't') &&
                          (str[2] == 'C' || str[2] == 'c'));
            int isIso = 0;
            if (strchr(str, ':') != NULL) {
                isIso = 1;
            } else {
                const char *p = str;
                while ((p = strchr(p, 'T')) != NULL) {
                    if (p > str && isdigit((unsigned char)p[-1]) && isdigit((unsigned char)p[1])) {
                        isIso = 1;
                        break;
                    }
                    p++;
                }
            }
            if (!isUtc && isIso && length > 1 && str[length - 1] == 'Z')
                isUtc = 1;
            if (!isUtc && !isIso && str[0] != '+' && str[0] != '-') {
                /* IANA name: preserve as-is */
                pstrcpy(t->timeZone, sizeof(t->timeZone), str);
            } else {
                tiFormatCanonicalTimezone(offsetNanoseconds, isUtc, t->timeZone, sizeof(t->timeZone));
            }
        }
        /* Canonicalize UTC */
        if (t->timeZone[0] == 'u' || t->timeZone[0] == 'U') {
            if ((t->timeZone[1] == 't' || t->timeZone[1] == 'T') &&
                (t->timeZone[2] == 'c' || t->timeZone[2] == 'C') && t->timeZone[3] == '\0')
                pstrcpy(t->timeZone, sizeof(t->timeZone), "UTC");
        }
    }
    context->FreeCString(str);
    object = context->NewObjectClass((int)jsZoneddatetimeClassId);
    if (JS_IsException(object)) {
        jsFree(context, t);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(object, t);
    return object;
}

static JSValue jsZoneddatetimeWith(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    int64_t year;
    int month, day, hour, minute, second, ms, us, ns;
    int hasYearProperty = 0;
    int hasMonthProperty = 0;
    int hasMonthCode = 0;
    int monthFromCode = 0;
    int mcHasL = 0;
    int overflowConstrain = 1;
    int64_t parsedOffsetNanoseconds = 0;
    int64_t originalOffsetSecond = 0;
    int offsetIndex = 3; /* default reject */
    int disIndex = 2; /* default compatible */
    JSTimeSpec ts;
    TIPreparedFields fields;
    if (!s)
        return JS_EXCEPTION;
    {
        int64_t offset_sec = 0;
        int timeZoneId = tiTimeZoneFindId(s->timeZone);
        if (timeZoneId >= 0) {
            offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, s->ts.secs);
        } else {
            int64_t offsetNanoseconds = 0;
            int returnValue = tiParseTemporalTimezoneString(s->timeZone, &offsetNanoseconds);
            if (returnValue < 0)
                return context->ThrowRangeError("invalid timeZone");
            offset_sec = offsetNanoseconds / 1000000000LL;
        }
        originalOffsetSecond = offset_sec;
        {
            int64_t localSecond = s->ts.secs + offset_sec;
            int localNanosecond = (int)s->ts.nsecs;
            if (localNanosecond < 0) {
                localSecond -= 1;
                localNanosecond += 1000000000;
            }
            tiEpochSecondToDate(localSecond, &year, &month, &day, &hour, &minute, &second);
            ms = localNanosecond / 1000000;
            us = (localNanosecond / 1000) % 1000;
            ns = localNanosecond % 1000;
        }
    }
    if (tiIsPartialTemporalObject(context, argumentValues[0]) < 0)
        return JS_EXCEPTION;
    if (tiPrepareCalendarFields(context, argumentValues[0],
                                    TI_FIELD_DAY | TI_FIELD_MONTH | TI_FIELD_MONTH_CODE |
                                    TI_FIELD_YEAR | TI_FIELD_HOUR | TI_FIELD_MINUTE |
                                    TI_FIELD_SECOND | TI_FIELD_MILLISECOND | TI_FIELD_MICROSECOND |
                                    TI_FIELD_NANOSECOND | TI_FIELD_OFFSET,
                                    0, 1, &fields, s->calendar) < 0)
        return JS_EXCEPTION;
    /* Convert current ISO date to calendar space */
    int calendarYear = (int)year, calendarMonth = month, calendarDay = day;
    int originalCalendarYear, originalCalendarMonth;
    tiIsoToCalendarDate(s->calendar, (int)year, month, day, &calendarYear, &calendarMonth, &calendarDay);
    originalCalendarYear = calendarYear;
    originalCalendarMonth = calendarMonth;

    /* Merge fields in calendar space */
    if (fields.presentMask & TI_FIELD_DAY) {
        calendarDay = fields.day;
    }
    if (fields.presentMask & TI_FIELD_HOUR) {
        hour = fields.hour;
    }
    if (fields.presentMask & TI_FIELD_MICROSECOND) {
        us = fields.microsecond;
    }
    if (fields.presentMask & TI_FIELD_MILLISECOND) {
        ms = fields.millisecond;
    }
    if (fields.presentMask & TI_FIELD_MINUTE) {
        minute = fields.minute;
    }
    if (fields.presentMask & TI_FIELD_MONTH) {
        hasMonthProperty = 1;
        calendarMonth = fields.month;
    }
    if (fields.presentMask & TI_FIELD_MONTH_CODE) {
        hasMonthCode = 1;
        monthFromCode = fields.monthFromCode;
        mcHasL = fields.monthCodeHasL;
    }
    if (fields.presentMask & TI_FIELD_NANOSECOND) {
        ns = fields.nanosecond;
    }
    if (fields.presentMask & TI_FIELD_OFFSET) {
        parsedOffsetNanoseconds = fields.offsetNanoseconds;
    } else {
        parsedOffsetNanoseconds = originalOffsetSecond * 1000000000LL;
    }
    if (fields.presentMask & TI_FIELD_SECOND) {
        second = fields.second;
    }
    if (fields.presentMask & TI_FIELD_YEAR) {
        hasYearProperty = 1;
        calendarYear = (int)fields.year;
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
                if (calendarYear != calendarYearFromEra)
                    return context->ThrowRangeError("year and era/eraYear must agree");
            } else {
                calendarYear = calendarYearFromEra;
            }
        }
    }
    /* Validate options type */
    if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
        return JS_EXCEPTION;
    if (argumentCount >= 2 && !JS_IsUndefined(argumentValues[1])) {
        static const CString disValues[] = { CSTR("earlier"), CSTR("later"), CSTR("compatible"), CSTR("reject") };
        static const CString offsetValues[] = { CSTR("use"), CSTR("ignore"), CSTR("prefer"), CSTR("reject") };
        disIndex = tiGetStringOption(context, argumentValues[1], CSTR("disambiguation"), disValues, 4, 2);
        if (disIndex < 0)
            return JS_EXCEPTION;
        offsetIndex = tiGetStringOption(context, argumentValues[1], CSTR("offset"), offsetValues, 4, 3);
        if (offsetIndex < 0)
            return JS_EXCEPTION;
        if (tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
            return JS_EXCEPTION;
    }
    /* monthCode processing */
    if (hasMonthCode) {
        if (s->calendar == CAL_ISO8601 || s->calendar == CAL_GREGORY) {
            if (monthFromCode < 1 || monthFromCode > 12 || mcHasL)
                return context->ThrowRangeError("monthCode is not valid for ISO 8601 calendar");
        } else {
            if (!tiCalendarValidateMonthCode(s->calendar, monthFromCode, mcHasL))
                return context->ThrowRangeError("monthCode is not valid for this calendar");
        }
    }
    {
        int resolvedMonth = 0;
        if (hasMonthCode)
            resolvedMonth = tiCalendarMonthCodeToMonth(s->calendar, calendarYear, monthFromCode, mcHasL);
        if (hasMonthProperty && hasMonthCode) {
            if (resolvedMonth >= 0 && calendarMonth != resolvedMonth)
                return context->ThrowRangeError("month and monthCode must agree");
        }
        if (hasMonthCode)
            calendarMonth = resolvedMonth;
    }
    /* If monthCode was preserved from source but year changed, re-resolve */
    if (!hasMonthCode && !hasMonthProperty && calendarYear != originalCalendarYear) {
        int originalMc, originalHasL;
        int resultMc, resultHasL;
        int resolvedMonth;
        tiCalendarMonthToMonthCode(s->calendar, originalCalendarYear, originalCalendarMonth, &originalMc, &originalHasL);
        resolvedMonth = tiCalendarMonthCodeToMonth(s->calendar, calendarYear, originalMc, originalHasL);
        if (resolvedMonth < 0) {
            if (!overflowConstrain)
                return context->ThrowRangeError("invalid ZonedDateTime date");
            resolvedMonth = tiCalendarMonthCodeToMonth(s->calendar, calendarYear, originalMc, 0);
        }
        calendarMonth = resolvedMonth;
        tiCalendarMonthToMonthCode(s->calendar, calendarYear, calendarMonth, &resultMc, &resultHasL);
        if (!overflowConstrain && (resultMc != originalMc || resultHasL != originalHasL))
            return context->ThrowRangeError("invalid ZonedDateTime date");
    }
    if (!overflowConstrain) {
        if (calendarMonth < 1 || calendarMonth > tiCalendarMonthsInYear(s->calendar, calendarYear))
            return context->ThrowRangeError("invalid month");
        if (calendarDay < 1 || calendarDay > tiCalendarDaysInMonth(s->calendar, calendarYear, calendarMonth))
            return context->ThrowRangeError("invalid day");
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
        if (calendarMonth > tiCalendarMonthsInYear(s->calendar, calendarYear))
            calendarMonth = tiCalendarMonthsInYear(s->calendar, calendarYear);
        else if (calendarMonth < 1) calendarMonth = 1;
        {
            int dim = tiCalendarDaysInMonth(s->calendar, calendarYear, calendarMonth);
            if (calendarDay > dim) calendarDay = dim;
            else if (calendarDay < 1) calendarDay = 1;
        }
        if (hour > 23) hour = 23; else if (hour < 0) hour = 0;
        if (minute > 59) minute = 59; else if (minute < 0) minute = 0;
        if (second > 59) second = 59; else if (second < 0) second = 0;
        if (ms > 999) ms = 999; else if (ms < 0) ms = 0;
        if (us > 999) us = 999; else if (us < 0) us = 0;
        if (ns > 999) ns = 999; else if (ns < 0) ns = 0;
    }
    {
        int isoYear, isoMonth, isoDay;
        tiCalendarDateToIso(s->calendar, calendarYear, calendarMonth, calendarDay, &isoYear, &isoMonth, &isoDay);
        year = isoYear;
        month = isoMonth;
        day = isoDay;
    }
    {
        int64_t days = plainDateTimeToOrdinalDays((int)year, month, day);
        int64_t localSecond = (days - 719162) * 86400LL + hour * 3600LL + minute * 60LL + second;
        int localNanosecond = ms * 1000000 + us * 1000 + ns;
        int timeZoneId = tiTimeZoneFindId(s->timeZone);
        if (timeZoneId >= 0) {
            if (offsetIndex == 0) { /* use */
                int64_t offset_sec = parsedOffsetNanoseconds / 1000000000LL;
                int offsetNanosecond = (int)(parsedOffsetNanoseconds % 1000000000LL);
                ts.secs = localSecond - offset_sec;
                {
                    int newNanosecond = localNanosecond - offsetNanosecond;
                    if (newNanosecond < 0) {
                        newNanosecond += 1000000000;
                        ts.secs -= 1;
                    } else if (newNanosecond >= 1000000000) {
                        newNanosecond -= 1000000000;
                        ts.secs += 1;
                    }
                    ts.nsecs = (uint32_t)newNanosecond;
                }
            } else if (offsetIndex == 1) { /* ignore */
                int64_t utcSecond;
                int offset_sec;
                if (tiTimeZoneLocalToUtc(timeZoneId, localSecond, disIndex, &utcSecond, &offset_sec) < 0)
                    return context->ThrowRangeError("multiple instants found");
                ts.secs = utcSecond;
                ts.nsecs = (uint32_t)localNanosecond;
            } else { /* prefer / reject */
                int64_t cand1Utc, cand2Utc;
                int cand1Off, cand2Off;
                if (tiTimeZoneLocalToUtc(timeZoneId, localSecond, 0, &cand1Utc, &cand1Off) < 0)
                    return context->ThrowRangeError("multiple instants found");
                if (tiTimeZoneLocalToUtc(timeZoneId, localSecond, 1, &cand2Utc, &cand2Off) < 0)
                    return context->ThrowRangeError("multiple instants found");
                {
                    int64_t cand1OffNanoseconds = (int64_t)cand1Off * 1000000000LL;
                    int64_t cand2OffNanoseconds = (int64_t)cand2Off * 1000000000LL;
                    int64_t utcSecond;
                    int offset_sec;
                    if (parsedOffsetNanoseconds == cand1OffNanoseconds) {
                        utcSecond = cand1Utc;
                        offset_sec = cand1Off;
                    } else if (parsedOffsetNanoseconds == cand2OffNanoseconds) {
                        utcSecond = cand2Utc;
                        offset_sec = cand2Off;
                    } else if (offsetIndex == 3) { /* reject: no match */
                        return context->ThrowRangeError("offset does not match time zone");
                    } else { /* prefer: fallback to disambiguation */
                        if (tiTimeZoneLocalToUtc(timeZoneId, localSecond, disIndex, &utcSecond, &offset_sec) < 0)
                            return context->ThrowRangeError("multiple instants found");
                    }
                    ts.secs = utcSecond;
                    ts.nsecs = (uint32_t)localNanosecond;
                }
            }
        } else {
            int64_t offsetNanoseconds = 0;
            int returnValue = tiParseTemporalTimezoneString(s->timeZone, &offsetNanoseconds);
            if (returnValue < 0)
                return context->ThrowRangeError("invalid timeZone");
            if (offsetIndex == 0)
                offsetNanoseconds = parsedOffsetNanoseconds;
            {
                int64_t offset_sec = offsetNanoseconds / 1000000000LL;
                int offsetNanosecond = (int)(offsetNanoseconds % 1000000000LL);
                ts.secs = localSecond - offset_sec;
                {
                    int newNanosecond = localNanosecond - offsetNanosecond;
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
    }
    return jsCreateZoneddatetime(context, &ts, s->timeZone, s->calendar);
}

static JSValue js_zoneddatetime_withPlainTime(JSContext *context, JSValueConst thisValue,
                                               int argumentCount, JSValueConst *argumentValues)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    int64_t year;
    int month, day;
    JSTimeSpec ts;
    JSPlainTimeData *pt;
    JSValue plainTimeValue;
    int has_plainTime = (argumentCount >= 1 && !JS_IsUndefined(argumentValues[0]));
    if (!s)
        return JS_EXCEPTION;
    /* Extract local ISO date from the ZDT */
    {
        int64_t offset_sec = 0;
        int timeZoneId = tiTimeZoneFindId(s->timeZone);
        if (timeZoneId >= 0) {
            offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, s->ts.secs);
        } else {
            int64_t offsetNanoseconds = 0;
            int returnValue = tiParseTemporalTimezoneString(s->timeZone, &offsetNanoseconds);
            if (returnValue < 0)
                return context->ThrowRangeError("invalid timeZone");
            offset_sec = offsetNanoseconds / 1000000000LL;
        }
        {
            int64_t localSecond = s->ts.secs + offset_sec;
            int h = 0, m = 0, sec = 0;
            tiEpochSecondToDate(localSecond, &year, &month, &day, &h, &m, &sec);
        }
    }
    /* Get time from argument, default to midnight */
    if (has_plainTime) {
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
        int64_t days = plainDateTimeToOrdinalDays((int)year, month, day);
        int64_t localSecond = (days - 719162) * 86400LL + pt->hour * 3600LL + pt->minute * 60LL + pt->second;
        int localNanosecond = pt->millisecond * 1000000 + pt->microsecond * 1000 + pt->nanosecond;
        int timeZoneId = tiTimeZoneFindId(s->timeZone);
        if (timeZoneId >= 0) {
            if (has_plainTime) {
                /* withPlainTime(plainTime): use compatible disambiguation */
                int64_t utcSecond;
                int offset_sec;
                if (tiTimeZoneLocalToUtc(timeZoneId, localSecond, 2, &utcSecond, &offset_sec) < 0)
                    return context->ThrowRangeError("multiple instants found");
                ts.secs = utcSecond;
                ts.nsecs = (uint32_t)localNanosecond;
            } else {
                /* withPlainTime(): use GetStartOfDay semantics */
                int64_t utcSecond = tiGetStartOfDaySecond(timeZoneId, localSecond);
                ts.secs = utcSecond;
                ts.nsecs = (uint32_t)localNanosecond;
            }
        } else {
            int64_t offsetNanoseconds = 0;
            int returnValue = tiParseTemporalTimezoneString(s->timeZone, &offsetNanoseconds);
            if (returnValue < 0)
                return context->ThrowRangeError("invalid timeZone");
            {
                int64_t offset_sec = offsetNanoseconds / 1000000000LL;
                int offsetNanosecond = (int)(offsetNanoseconds % 1000000000LL);
                ts.secs = localSecond - offset_sec;
                {
                    int newNanosecond = localNanosecond - offsetNanosecond;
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
    }
    context->FreeValue(plainTimeValue);
    return jsCreateZoneddatetime(context, &ts, s->timeZone, s->calendar);
}

/* equals */
static JSValue jsZoneddatetimeEquals(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    JSZonedDateTimeData *s, *other;
    JSValue otherValue;
    s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    otherValue = jsZoneddatetimeFrom(context, JS_UNDEFINED, 1, argumentValues);
    if (JS_IsException(otherValue))
        return JS_EXCEPTION;
    other = (JSZonedDateTimeData*)JS_GetOpaque(otherValue, jsZoneddatetimeClassId);
    if (!other) {
        context->FreeValue(otherValue);
        return context->NewBool(0);
    }
    if (s->ts.secs != other->ts.secs || s->ts.nsecs != other->ts.nsecs ||
        !tiTimezonesAreEqual(s->timeZone, other->timeZone) || s->calendar != other->calendar) {
        context->FreeValue(otherValue);
        return context->NewBool(0);
    }
    context->FreeValue(otherValue);
    return context->NewBool(1);
}

/* toString - minimal ISO format */
static JSValue js_zoneddatetime_toString(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues)
{
    JSZonedDateTimeData *s;
    char buffer[256];
    int position = 0;
    int64_t year, localSecond;
    int month, day, hour, minute, second;
    int fracMilliseconds, fracMicroseconds, fracNanoseconds;
    int64_t offsetNanoseconds = 0;
    int offset_sec;
    int calendarName = 0; /* 0=auto (no annotation for ISO), 1=always, 2=critical */
    int timeZoneName = 0; /* 0=auto, 1=never, 2=critical */
    int offsetOpt = 0;   /* 0=auto, 1=never */
    int precision_type = -1; /* -1=auto, 0=second, 1-9=digits, 10=minute, 11=second, 12=ms, 13=us, 14=ns */
    int fsdIsAuto = 1;
    int fsdValue = 0;
    TIUnit smallestUnit = TI_UNIT_INVALID;
    int has_smallestUnit = 0;
    TIRoundingMode roundingMode = ROUND_TRUNC;
    if (argumentCount >= 1 && tiValidateOptionsObject(context, argumentValues[0]) < 0)
        return JS_EXCEPTION;
    s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    /* Parse options first */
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
        /* Step 3: offset */
        {
            JSValue v = context->GetPropertyStr(argumentValues[0], CSTR("offset"));
            if (!JS_IsUndefined(v)) {
                size_t length;
                const char *str = context->ToCStringLen(&length, v);
                if (!str) {
                    context->FreeValue(v);
                    return JS_EXCEPTION;
                }
                if (length == strlen(str) && !strcmp(str, "never")) {
                    offsetOpt = 1;
                } else if (length == strlen(str) && !strcmp(str, "auto")) {
                    offsetOpt = 0;
                } else {
                    context->FreeCString(str);
                    context->FreeValue(v);
                    return context->ThrowRangeError("invalid offset");
                }
                context->FreeCString(str);
            }
            context->FreeValue(v);
        }
        /* Step 4: roundingMode */
        {
            TIRoundingMode mode;
            if (tiGetRoundingModeOptionDefault(context, argumentValues[0], &mode, ROUND_TRUNC) < 0)
                return JS_EXCEPTION;
            roundingMode = mode;
        }
        /* Step 5: smallestUnit */
        {
            TIUnit unit;
            if (tiParseUnitOption(context, argumentValues[0], CSTR("smallestUnit"), &unit, TI_UNIT_OPT_ALLOW_UNDEFINED, TI_UNIT_INVALID) < 0)
                return JS_EXCEPTION;
            if (unit != TI_UNIT_INVALID) {
                smallestUnit = unit;
                has_smallestUnit = 1;
            }
        }
        /* Step 6: timeZoneName */
        {
            JSValue v = context->GetPropertyStr(argumentValues[0], CSTR("timeZoneName"));
            if (!JS_IsUndefined(v)) {
                size_t length;
                const char *str = context->ToCStringLen(&length, v);
                if (!str) {
                    context->FreeValue(v);
                    return JS_EXCEPTION;
                }
                if (length == strlen(str) && !strcmp(str, "never")) {
                    timeZoneName = 1;
                } else if (length == strlen(str) && !strcmp(str, "auto")) {
                    timeZoneName = 0;
                } else if (length == strlen(str) && !strcmp(str, "critical")) {
                    timeZoneName = 2;
                } else {
                    context->FreeCString(str);
                    context->FreeValue(v);
                    return context->ThrowRangeError("invalid timeZoneName");
                }
                context->FreeCString(str);
            }
            context->FreeValue(v);
        }
    }
    /* Validation */
    if (has_smallestUnit && (smallestUnit == TI_UNIT_INVALID || smallestUnit < TI_UNIT_MINUTE || smallestUnit > TI_UNIT_NANOSECOND))
        return context->ThrowRangeError("invalid smallestUnit");
    /* Determine precision */
    if (has_smallestUnit) {
        precision_type = tiPrecisionFromSmallestUnit(smallestUnit);
    } else if (!fsdIsAuto) {
        precision_type = fsdValue;
    } else {
        precision_type = -1; /* auto */
    }
    /* Apply rounding to UTC instant, then compute local time */
    {
        jsInt128T totalNanoseconds = tiTimespecToNanoseconds(&s->ts);
        jsInt128T incrementNanoseconds = 1;
        int64_t roundedSecond;
        int roundedNanosecond;
        if (precision_type == 10)
            incrementNanoseconds = 60000000000LL;
        else if (precision_type == 11)
            incrementNanoseconds = 1000000000LL;
        else if (precision_type == 12)
            incrementNanoseconds = 1000000LL;
        else if (precision_type == 13)
            incrementNanoseconds = 1000LL;
        else if (precision_type == 14)
            incrementNanoseconds = 1LL;
        else if (precision_type == 0)
            incrementNanoseconds = 1000000000LL;
        else if (precision_type >= 1 && precision_type <= 9)
            incrementNanoseconds = (jsInt128T)pow(10, 9 - precision_type);
        if (incrementNanoseconds > 1 || precision_type == 0) {
            totalNanoseconds = tiRoundToIncrementAsIfPositive128(totalNanoseconds, incrementNanoseconds, roundingMode);
        }
        roundedSecond = (int64_t)(totalNanoseconds / 1000000000LL);
        roundedNanosecond = (int)(totalNanoseconds % 1000000000LL);
        if (roundedNanosecond < 0) {
            roundedNanosecond += 1000000000;
            roundedSecond--;
        }
        /* Compute offset at rounded UTC time */
        {
            int timeZoneId = tiTimeZoneFindId(s->timeZone);
            if (timeZoneId >= 0) {
                offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, roundedSecond);
            } else {
                int returnValue = tiParseTemporalTimezoneString(s->timeZone, &offsetNanoseconds);
                if (returnValue != 0)
                    return context->ThrowRangeError("unsupported time zone");
                offset_sec = (int)(offsetNanoseconds / 1000000000LL);
            }
        }
        localSecond = roundedSecond + offset_sec;
        /* Handle nanosecond carry */
        {
            int64_t nsec = roundedNanosecond;
            if (nsec < 0) {
                nsec += 1000000000LL;
                localSecond--;
            } else if (nsec >= 1000000000LL) {
                nsec -= 1000000000LL;
                localSecond++;
            }
            fracMilliseconds = (int)(nsec / 1000000);
            fracMicroseconds = (int)((nsec / 1000) % 1000);
            fracNanoseconds = (int)(nsec % 1000);
        }
        tiEpochSecondToDate(localSecond, &year, &month, &day, &hour, &minute, &second);
    }
    /* Format date */
    if (year < 0)
        position += snprintf(buffer + position, sizeof(buffer) - (size_t)position, "-%06d-%02d-%02d",
                        (int)(-year), month, day);
    else if (year >= 10000)
        position += snprintf(buffer + position, sizeof(buffer) - (size_t)position, "+%06d-%02d-%02d",
                        (int)year, month, day);
    else
        position += snprintf(buffer + position, sizeof(buffer) - (size_t)position, "%04d-%02d-%02d",
                        (int)year, month, day);
    /* Format time */
    if (precision_type == 10)
        position += snprintf(buffer + position, sizeof(buffer) - (size_t)position, "T%02d:%02d",
                        hour, minute);
    else
        position += snprintf(buffer + position, sizeof(buffer) - (size_t)position, "T%02d:%02d:%02d",
                        hour, minute, second);
    /* Format fractional seconds */
    if (precision_type == 10) {
        /* minute precision: truncate seconds */
    } else if (precision_type == 0) {
        /* second precision: no fractions */
    } else if (precision_type >= 1 && precision_type <= 9) {
        char frac[16];
        (void)snprintf(frac, sizeof(frac), "%09d",
                       fracMilliseconds * 1000000 + fracMicroseconds * 1000 + fracNanoseconds);
        frac[precision_type] = '\0';
        position += snprintf(buffer + position, sizeof(buffer) - (size_t)position, ".%s", frac);
    } else if (precision_type == -1 && (fracMilliseconds != 0 || fracMicroseconds != 0 || fracNanoseconds != 0)) {
        char frac[16];
        int fracLength = snprintf(frac, sizeof(frac), "%03d%03d%03d", fracMilliseconds, fracMicroseconds, fracNanoseconds);
        while (fracLength > 0 && frac[fracLength - 1] == '0')
            fracLength--;
        frac[fracLength] = '\0';
        if (fracLength > 0)
            position += snprintf(buffer + position, sizeof(buffer) - (size_t)position, ".%s", frac);
    } else if (precision_type >= 11) {
        int digits = 0;
        if (precision_type == 11) digits = 0;
        else if (precision_type == 12) digits = 3;
        else if (precision_type == 13) digits = 6;
        else if (precision_type == 14) digits = 9;
        if (digits > 0) {
            char format[8];
            snprintf(format, sizeof(format), "%%0%dd", digits);
            int fracValue = 0;
            if (digits == 3) fracValue = fracMilliseconds;
            else if (digits == 6) fracValue = fracMilliseconds * 1000 + fracMicroseconds;
            else if (digits == 9) fracValue = fracMilliseconds * 1000000 + fracMicroseconds * 1000 + fracNanoseconds;
            position += snprintf(buffer + position, sizeof(buffer) - (size_t)position, ".");
            position += snprintf(buffer + position, sizeof(buffer) - (size_t)position, format, fracValue);
        }
    }
    /* Format timezone offset */
    if (offsetOpt == 0) {
        int offsetMinimum = offset_sec / 60;
        /* Round to nearest minute (half-expand away from zero) */
        {
            int rem = offset_sec % 60;
            if (offset_sec >= 0) {
                if (rem >= 30) offsetMinimum++;
            } else {
                if (rem <= -30) offsetMinimum--;
            }
        }
        int offsetAbs = offsetMinimum >= 0 ? offsetMinimum : -offsetMinimum;
        int offsetH = offsetAbs / 60;
        int offsetM = offsetAbs % 60;
        position += snprintf(buffer + position, sizeof(buffer) - (size_t)position, "%c%02d:%02d",
                        offsetMinimum >= 0 ? '+' : '-', offsetH, offsetM);
    }
    /* Format timezone name */
    if (timeZoneName != 1) {
        if (timeZoneName == 2)
            position += snprintf(buffer + position, sizeof(buffer) - (size_t)position, "[!%s]", s->timeZone);
        else
            position += snprintf(buffer + position, sizeof(buffer) - (size_t)position, "[%s]", s->timeZone);
    }
    /* Calendar annotation */
    if (calendarName == 1 || calendarName == 2 || (calendarName == 0 && s->calendar != CAL_ISO8601)) {
        const char *calendarString = tiCalendarEnumToString(s->calendar);
        if (calendarString) {
            if (calendarName == 2)
                position += snprintf(buffer + position, sizeof(buffer) - (size_t)position, "[!u-ca=%s]", calendarString);
            else
                position += snprintf(buffer + position, sizeof(buffer) - (size_t)position, "[u-ca=%s]", calendarString);
        }
    }
    return context->NewString(CString::FromArray(buffer));
}

static JSValue js_zoneddatetime_toJSON(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    return js_zoneddatetime_toString(context, thisValue, 0, NULL);
}

static JSValue js_zoneddatetime_toLocaleString(JSContext *context, JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    JSValue constructor, dtf, method, returnValue;
    JSValue newArgumentValues[2];
    JSValue dateValue;
    if (!s)
        return JS_EXCEPTION;

    /* timeZone option is not allowed in toLocaleString for ZonedDateTime */
    if (argumentCount > 1 && JS_IsObject(argumentValues[1])) {
        JSAtom timeZoneAtom = context->NewAtom(CSTR("timeZone"));
        int hasTimeZone = context->HasProperty(argumentValues[1], timeZoneAtom);
        context->FreeAtom(timeZoneAtom);
        if (hasTimeZone > 0)
            return context->ThrowTypeError("timeZone option disallowed");
        if (hasTimeZone < 0)
            return JS_EXCEPTION;
    }

    constructor = context->GetContextValue(JS_INTL_CTOR_DATETIMEFORMAT);
    if (JS_IsNull(constructor) || JS_IsUndefined(constructor)) {
        context->FreeValue(constructor);
        return js_zoneddatetime_toString(context, thisValue, 0, NULL);
    }

    newArgumentValues[0] = argumentCount >= 1 ? context->DupValue(argumentValues[0]) : JS_UNDEFINED;
    if (argumentCount >= 2 && JS_IsObject(argumentValues[1])) {
        newArgumentValues[1] = context->DupValue(argumentValues[1]);
    } else if (argumentCount >= 2 && JS_IsUndefined(argumentValues[1])) {
        newArgumentValues[1] = context->NewObject();
    } else if (argumentCount >= 2) {
        /* Non-object, non-undefined options - let DateTimeFormat constructor throw */
        newArgumentValues[1] = context->DupValue(argumentValues[1]);
    } else {
        newArgumentValues[1] = context->NewObject();
    }
    if (JS_IsException(newArgumentValues[1])) {
        context->FreeValue(newArgumentValues[0]);
        context->FreeValue(constructor);
        return newArgumentValues[1];
    }

    if (JS_IsObject(newArgumentValues[1])) {
        const char *canonTimeZone = tiCanonicalizeTimezoneAlias(s->timeZone);
        JSValue timeZoneValue = context->NewString(CString::FromNul(canonTimeZone, CSTRING_MAX_LEN));
        int hasDate, hasTime;
        if (JS_IsException(timeZoneValue)) {
            context->FreeValue(newArgumentValues[0]);
            context->FreeValue(newArgumentValues[1]);
            context->FreeValue(constructor);
            return timeZoneValue;
        }
        context->SetPropertyStr(newArgumentValues[1], CSTR("timeZone"), timeZoneValue);
        {
            JSValue dsValue = context->GetPropertyStr(newArgumentValues[1], CSTR("dateStyle"));
            if (JS_IsException(dsValue)) {
                context->FreeValue(dsValue);
                context->FreeValue(newArgumentValues[0]);
                context->FreeValue(newArgumentValues[1]);
                context->FreeValue(constructor);
                return JS_EXCEPTION;
            }
            JSValue tsValue = context->GetPropertyStr(newArgumentValues[1], CSTR("timeStyle"));
            if (JS_IsException(tsValue)) {
                context->FreeValue(dsValue);
                context->FreeValue(tsValue);
                context->FreeValue(newArgumentValues[0]);
                context->FreeValue(newArgumentValues[1]);
                context->FreeValue(constructor);
                return JS_EXCEPTION;
            }
            BOOL hasDs = !JS_IsUndefined(dsValue);
            BOOL hasTs = !JS_IsUndefined(tsValue);
            context->FreeValue(dsValue);
            context->FreeValue(tsValue);
            hasDate = jsIntlOptionsHasDateFields(context, newArgumentValues[1]);
            hasTime = jsIntlOptionsHasTimeFields(context, newArgumentValues[1]);
            if (hasDate < 0 || hasTime < 0) {
                context->FreeValue(newArgumentValues[0]);
                context->FreeValue(newArgumentValues[1]);
                context->FreeValue(constructor);
                return JS_EXCEPTION;
            }
            if (!hasDs && !hasTs && !hasDate && !hasTime) {
                context->DefinePropertyValueStr(newArgumentValues[1], CSTR("year"),
                                           context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                context->DefinePropertyValueStr(newArgumentValues[1], CSTR("month"),
                                           context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                context->DefinePropertyValueStr(newArgumentValues[1], CSTR("day"),
                                           context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                context->DefinePropertyValueStr(newArgumentValues[1], CSTR("hour"),
                                           context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                context->DefinePropertyValueStr(newArgumentValues[1], CSTR("minute"),
                                           context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                context->DefinePropertyValueStr(newArgumentValues[1], CSTR("second"),
                                           context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
            }
            if (!hasDs && !hasTs) {
                JSAtom tznAtom = context->NewAtom(CSTR("timeZoneName"));
                int hasTzn = context->HasProperty(newArgumentValues[1], tznAtom);
                context->FreeAtom(tznAtom);
                if (hasTzn <= 0) {
                    context->DefinePropertyValueStr(newArgumentValues[1], CSTR("timeZoneName"),
                                               context->NewString(CSTR("short")), JS_PROP_C_W_E);
                }
            }
        }
    }

    dtf = context->CallConstructor(constructor, 2, newArgumentValues);
    context->FreeValue(constructor);
    context->FreeValue(newArgumentValues[0]);
    context->FreeValue(newArgumentValues[1]);
    if (JS_IsException(dtf))
        return dtf;

    /* Calendar mismatch check */
    {
        JSValue resolved = context->GetPropertyStr(dtf, CSTR("resolvedOptions"));
        if (!JS_IsException(resolved)) {
            JSValue opts = context->Call(resolved, dtf, 0, NULL);
            context->FreeValue(resolved);
            if (!JS_IsException(opts)) {
                JSValue dateTimeFormatCalendarValue = context->GetPropertyStr(opts, CSTR("calendar"));
                JSValue objectCalendarValue = context->GetPropertyStr(thisValue, CSTR("calendarId"));
                context->FreeValue(opts);
                if (!JS_IsException(dateTimeFormatCalendarValue) && !JS_IsException(objectCalendarValue)) {
                    const char *dateTimeFormatCalendar = context->ToCString(dateTimeFormatCalendarValue);
                    const char *objectCalendar = context->ToCString(objectCalendarValue);
                    if (dateTimeFormatCalendar && objectCalendar && strcmp(objectCalendar, "iso8601") != 0 &&
                        strcmp(dateTimeFormatCalendar, "iso8601") != 0 && strcmp(objectCalendar, dateTimeFormatCalendar) != 0) {
                        context->FreeCString(dateTimeFormatCalendar);
                        context->FreeCString(objectCalendar);
                        context->FreeValue(dateTimeFormatCalendarValue);
                        context->FreeValue(objectCalendarValue);
                        context->FreeValue(dtf);
                        return context->ThrowRangeError("calendar mismatch");
                    }
                    context->FreeCString(dateTimeFormatCalendar);
                    context->FreeCString(objectCalendar);
                }
                context->FreeValue(dateTimeFormatCalendarValue);
                context->FreeValue(objectCalendarValue);
            }
        }
    }

    /* Format as epoch milliseconds to avoid dtf_check_temporal_overlap rejection */
    dateValue = context->NewFloat64(timespecToMilliseconds(&s->ts));
    if (JS_IsException(dateValue)) {
        context->FreeValue(dtf);
        return dateValue;
    }

    method = context->GetPropertyStr(dtf, CSTR("format"));
    if (JS_IsException(method)) {
        context->FreeValue(dtf);
        context->FreeValue(dateValue);
        return method;
    }

    returnValue = context->Call(method, dtf, 1, &dateValue);
    context->FreeValue(method);
    context->FreeValue(dtf);
    context->FreeValue(dateValue);
    return returnValue;
}

static JSValue js_zoneddatetime_valueOf(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    (void)thisValue;
    return context->ThrowTypeError("cannot compare Temporal.ZonedDateTime with < or >");
}

/* toInstant */
static JSValue js_zoneddatetime_toInstant(JSContext *context, JSValueConst thisValue,
                                           int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    return jsCreateInstant(context, &s->ts);
}

static JSValue jsZoneddatetimeAddSubtract(JSContext *context, JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues, int isAdd)
{
    JSZonedDateTimeData *s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    JSDurationData d = {0};
    int64_t year64;
    int year;
    int month, day, hour, minute, second, ms, us, ns;
    int overflowConstrain = 1;
    JSTimeSpec ts;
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
    /* Validate duration fields fit in int before casting */
    if ((int64_t)(int)d.years != d.years ||
        (int64_t)(int)d.months != d.months ||
        (int64_t)(int)d.weeks != d.weeks ||
        (int64_t)(int)d.days != d.days)
        return context->ThrowRangeError("duration out of range");
    /* Time-only path: exact instant arithmetic (AddInstant) per spec */
    if (d.years == 0 && d.months == 0 && d.weeks == 0 && d.days == 0) {
        jsInt128T totalNanoseconds = tiTimespecToNanoseconds(&s->ts);
        totalNanoseconds += sign * tiDurationTimeFieldsToNanoseconds(&d);
        tiNanosecondsToTimespec(totalNanoseconds, &ts);
    } else {
        /* Date+time path per spec AddZonedDateTime */
        /* Get local ISO date/time from the UTC instant */
        {
            int64_t localSecond = s->ts.secs;
            int localNanosecond = (int)s->ts.nsecs;
            zonedDateTimeApplyTimezoneOffset(context, s, &localSecond, &localNanosecond);
            tiEpochSecondToDate(localSecond, &year64, &month, &day, &hour, &minute, &second);
            ms = (int)(localNanosecond / 1000000);
            us = (int)((localNanosecond / 1000) % 1000);
            ns = (int)(localNanosecond % 1000);
        }
        year = (int)year64;
        /* Add date part in calendar space */
        {
            int calendarY = year, calendarM = month, calendarDirect = day;
            int originalMc = 0, originalHasL = 0;
            tiIsoToCalendarDate(s->calendar, year, month, day, &calendarY, &calendarM, &calendarDirect);
            year = calendarY; month = calendarM; day = calendarDirect;
            tiCalendarMonthToMonthCode(s->calendar, year, month, &originalMc, &originalHasL);
            year += sign * (int)d.years;
            month = tiCalendarMonthCodeToMonth(s->calendar, year, originalMc, originalHasL);
            if (month < 0) {
                if (!overflowConstrain)
                    return context->ThrowRangeError("invalid ZonedDateTime");
                month = tiCalendarMonthCodeToMonth(s->calendar, year, originalMc, 0);
            } else if (!overflowConstrain) {
                int resultMc, resultHasL;
                tiCalendarMonthToMonthCode(s->calendar, year, month, &resultMc, &resultHasL);
                if (resultMc != originalMc || resultHasL != originalHasL)
                    return context->ThrowRangeError("invalid ZonedDateTime");
            }
            month += sign * (int)d.months;
            plainDateTimeBalanceMonthCalendar(&year, &month, s->calendar);
            {
                int dim = tiCalendarDaysInMonth(s->calendar, year, month);
                if (day > dim) {
                    if (!overflowConstrain)
                        return context->ThrowRangeError("invalid ZonedDateTime");
                    day = dim;
                }
            }
            day += sign * (int)(d.weeks * 7 + d.days);
            plainDateTimeBalanceDateCalendar(&year, &month, &day, s->calendar);
            {
                int isoY, isoM, isoDirect;
                tiCalendarDateToIso(s->calendar, year, month, day, &isoY, &isoM, &isoDirect);
                year = isoY; month = isoM; day = isoDirect;
            }
        }
        /* Combine new date with original local time */
        {
            int64_t days = plainDateTimeToOrdinalDays(year, month, day);
            ts.secs = (days - 719162) * 86400LL + hour * 3600LL + minute * 60LL + second;
            ts.nsecs = (uint32_t)(ms * 1000000 + us * 1000 + ns);
        }
        /* Convert local back to UTC with compatible disambiguation */
        {
            int timeZoneId = tiTimeZoneFindId(s->timeZone);
            if (timeZoneId >= 0) {
                int64_t utcSecond;
                int offset_sec;
                if (tiTimeZoneLocalToUtc(timeZoneId, ts.secs, 2, &utcSecond, &offset_sec) < 0)
                    return context->ThrowRangeError("multiple instants found");
                ts.secs = utcSecond;
            } else {
                int64_t offsetNanoseconds = 0;
                int ret2 = tiParseTemporalTimezoneString(s->timeZone, &offsetNanoseconds);
                if (ret2 == 0) {
                    int64_t offset_sec = offsetNanoseconds / 1000000000LL;
                    int offsetNanosecond = (int)(offsetNanoseconds % 1000000000LL);
                    ts.secs -= offset_sec;
                    {
                        int newNanosecond = (int)ts.nsecs - offsetNanosecond;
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
        }
        /* Add time part using exact instant arithmetic (AddInstant) */
        {
            jsInt128T totalNanoseconds = tiTimespecToNanoseconds(&ts);
            totalNanoseconds += sign * tiDurationTimeFieldsToNanoseconds(&d);
            tiNanosecondsToTimespec(totalNanoseconds, &ts);
        }
    }
    return jsCreateZoneddatetime(context, &ts, s->timeZone, s->calendar);
}

JSValue jsZoneddatetimeAdd(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    return jsZoneddatetimeAddSubtract(context, thisValue, argumentCount, argumentValues, 1);
}

/* toPlainDateTime */
static JSValue js_zoneddatetime_toPlainDateTime(JSContext *context, JSValueConst thisValue,
                                                 int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    JSZonedDateTimeData *s;
    int64_t year;
    int month, day, hour, minute, second;
    int ms, us, ns;
    s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    {
        int64_t epochSecond = s->ts.secs;
        int epochNanosecond = (int)s->ts.nsecs;
        zonedDateTimeApplyTimezoneOffset(context, s, &epochSecond, &epochNanosecond);
        tiEpochSecondToDate(epochSecond, &year, &month, &day, &hour, &minute, &second);
        ms = epochNanosecond / 1000000;
        us = (epochNanosecond % 1000000) / 1000;
        ns = epochNanosecond % 1000;
    }
    return jsCreatePlaindatetimeWithCalendar(context, (int)year, month, day, hour, minute, second, ms, us, ns, s->calendar);
}

/* toPlainDate */
static JSValue js_zoneddatetime_toPlainDate(JSContext *context, JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    JSZonedDateTimeData *s;
    int64_t year;
    int month, day, hour, minute, second;
    s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    {
        int64_t epochSecond = s->ts.secs;
        int epochNanosecond = (int)s->ts.nsecs;
        zonedDateTimeApplyTimezoneOffset(context, s, &epochSecond, &epochNanosecond);
        tiEpochSecondToDate(epochSecond, &year, &month, &day, &hour, &minute, &second);
    }
    return jsCreatePlaindateWithCalendar(context, (int)year, month, day, s->calendar);
}

/* toPlainTime */
static JSValue js_zoneddatetime_toPlainTime(JSContext *context, JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    JSZonedDateTimeData *s;
    int64_t year;
    int month, day, hour, minute, second;
    int ms, us, ns;
    s = (JSZonedDateTimeData*)context->GetOpaque2(thisValue, jsZoneddatetimeClassId);
    if (!s)
        return JS_EXCEPTION;
    {
        int64_t epochSecond = s->ts.secs;
        int epochNanosecond = (int)s->ts.nsecs;
        zonedDateTimeApplyTimezoneOffset(context, s, &epochSecond, &epochNanosecond);
        tiEpochSecondToDate(epochSecond, &year, &month, &day, &hour, &minute, &second);
        ms = epochNanosecond / 1000000;
        us = (epochNanosecond % 1000000) / 1000;
        ns = epochNanosecond % 1000;
    }
    {
        JSPlainTimeData t = {hour, minute, second, ms, us, ns};
        return jsCreatePlaintime(context, &t);
    }
}

/* Temporal.ZonedDateTime.from */
JSValue jsZoneddatetimeFrom(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    if (JS_IsObject(argumentValues[0])) {
        JSZonedDateTimeData *s = (JSZonedDateTimeData*)JS_GetOpaque(argumentValues[0], jsZoneddatetimeClassId);
        if (s) {
            int overflowDummy = 1;
            if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                return JS_EXCEPTION;
            if (argumentCount >= 2) {
                static const CString disValues[] = { CSTR("earlier"), CSTR("later"), CSTR("compatible"), CSTR("reject") };
                if (tiGetStringOption(context, argumentValues[1], CSTR("disambiguation"), disValues, 4, 2) < 0)
                    return JS_EXCEPTION;
                static const CString offsetValues[] = { CSTR("use"), CSTR("ignore"), CSTR("prefer"), CSTR("reject") };
                if (tiGetStringOption(context, argumentValues[1], CSTR("offset"), offsetValues, 4, 3) < 0)
                    return JS_EXCEPTION;
            }
            if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowDummy) < 0)
                return JS_EXCEPTION;
            return jsCreateZoneddatetime(context, &s->ts, s->timeZone, s->calendar);
        }
        /* Property bag */
        {
            TIPreparedFields fields;
            int year = 0, month = 0, day = 0;
            int monthFromCode = 0;
            int mcHasL = 0;
            int hour = 0, minute = 0, second = 0, ms = 0, us = 0, ns = 0;
            int hasYear = 0, hasMonth = 0, hasMonthCode = 0, hasDay = 0;
            int hasTimeZone = 0;
            int hasOffsetProperty = 0;
            int64_t propertyOffsetNanoseconds = 0;
            int isIsoCalendar = 1;
            char timeZone[TI_TIMEZONE_BUF_SIZE] = "UTC";
            CalendarType calendar = CAL_ISO8601;
            JSTimeSpec ts;

            if (tiResolveCalendarFromObject(context, argumentValues[0], &calendar) < 0)
                return JS_EXCEPTION;
            if (calendar != CAL_ISO8601 && calendar != CAL_GREGORY)
                isIsoCalendar = 0;

            if (tiPrepareCalendarFields(context, argumentValues[0],
                                            TI_FIELD_DAY | TI_FIELD_MONTH | TI_FIELD_MONTH_CODE |
                                            TI_FIELD_YEAR | TI_FIELD_HOUR | TI_FIELD_MINUTE |
                                            TI_FIELD_SECOND | TI_FIELD_MILLISECOND | TI_FIELD_MICROSECOND |
                                            TI_FIELD_NANOSECOND | TI_FIELD_OFFSET | TI_FIELD_TIMEZONE,
                                            0, 0, &fields, calendar) < 0)
                return JS_EXCEPTION;

            /* Merge fields */
            if (fields.presentMask & TI_FIELD_DAY) {
                day = fields.day;
                hasDay = 1;
            }
            if (fields.presentMask & TI_FIELD_HOUR) hour = fields.hour;
            if (fields.presentMask & TI_FIELD_MICROSECOND) us = fields.microsecond;
            if (fields.presentMask & TI_FIELD_MILLISECOND) ms = fields.millisecond;
            if (fields.presentMask & TI_FIELD_MINUTE) minute = fields.minute;
            if (fields.presentMask & TI_FIELD_MONTH) {
                month = fields.month;
                hasMonth = 1;
            }
            if (fields.presentMask & TI_FIELD_MONTH_CODE) {
                monthFromCode = fields.monthFromCode;
                mcHasL = fields.monthCodeHasL;
                hasMonthCode = 1;
            }
            if (fields.presentMask & TI_FIELD_NANOSECOND) ns = fields.nanosecond;
            if (fields.presentMask & TI_FIELD_OFFSET) {
                propertyOffsetNanoseconds = fields.offsetNanoseconds;
                hasOffsetProperty = 1;
            }
            if (fields.presentMask & TI_FIELD_SECOND) second = fields.second;
            if (fields.presentMask & TI_FIELD_YEAR) {
                year = (int)fields.year;
                hasYear = 1;
            }

            /* Handle timezone */
            if (fields.presentMask & TI_FIELD_TIMEZONE) {
                if (fields.time_zone[0]) {
                    const char *tz = fields.time_zone;
                    const char *bracketOpen = strchr(tz, '[');
                    if (bracketOpen) {
                        const char *bracketClose = strchr(bracketOpen, ']');
                        if (bracketClose && bracketClose[1] == '\0') {
                            int innerLength = (int)(bracketClose - bracketOpen - 1);
                            if (innerLength > 0 && innerLength < (int)sizeof(timeZone)) {
                                memcpy(timeZone, bracketOpen + 1, (size_t)innerLength);
                                timeZone[innerLength] = '\0';
                                ;
                            }
                        }
                    } else {
                        size_t timeZoneLength = strlen(tz);
                        int isUtc = (timeZoneLength == 3 && (tz[0] == 'U' || tz[0] == 'u') &&
                                      (tz[1] == 'T' || tz[1] == 't') &&
                                      (tz[2] == 'C' || tz[2] == 'c'));
                        if (!isUtc && timeZoneLength > 0 && tz[timeZoneLength - 1] == 'Z')
                            isUtc = 1;
                        {
                            int64_t offsetNanoseconds = 0;
                            int returnValue = tiParseTemporalTimezoneString(tz, &offsetNanoseconds);
                            if (returnValue == 0) {
                                if (tiTimeZoneFindId(tz) >= 0) {
                                    /* Known IANA timezone name - preserve it */
                                    pstrcpy(timeZone, sizeof(timeZone), tz);
                                } else {
                                    tiFormatCanonicalTimezone(offsetNanoseconds, isUtc, timeZone, sizeof(timeZone));
                                }
                            }
                        }
                    }
                    /* Canonicalize UTC */
                    if (timeZone[0] == 'u' || timeZone[0] == 'U') {
                        if ((timeZone[1] == 't' || timeZone[1] == 'T') &&
                            (timeZone[2] == 'c' || timeZone[2] == 'C') && timeZone[3] == '\0')
                            pstrcpy(timeZone, sizeof(timeZone), "UTC");
                    }
                    hasTimeZone = 1;
                } else {
                    JSValue timeZoneV = context->GetPropertyStr(argumentValues[0], CSTR("timeZone"));
                    if (JS_IsException(timeZoneV)) {
                        context->FreeValue(timeZoneV);
                        return JS_EXCEPTION;
                    }
                    if (!JS_IsUndefined(timeZoneV)) {
                        JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(timeZoneV, jsZoneddatetimeClassId);
                        if (zdt) {
                            pstrcpy(timeZone, sizeof(timeZone), zdt->timeZone);
                            hasTimeZone = 1;
                        }
                        context->FreeValue(timeZoneV);
                    }
                }
            }

            /* era/eraYear handling */
            if (tiCalendarRequiresEra(calendar) && (fields.presentMask & (TI_FIELD_ERA | TI_FIELD_ERA_YEAR))) {
                if (!(fields.presentMask & TI_FIELD_ERA) || !(fields.presentMask & TI_FIELD_ERA_YEAR))
                    return context->ThrowTypeError("era and eraYear must both be present");
                {
                    int calendarYearFromEra;
                    if (fields.era == TI_ERA_UNKNOWN || tiCalendarEraToCalendarYear(calendar, fields.era, (int)fields.eraYear, &calendarYearFromEra) < 0)
                        return context->ThrowRangeError("invalid era");
                    if (hasYear) {
                        if (year != calendarYearFromEra)
                            return context->ThrowRangeError("year and era/eraYear must agree");
                    } else {
                        year = calendarYearFromEra;
                        hasYear = 1;
                    }
                }
            }

            if (!hasTimeZone)
                return context->ThrowTypeError("missing timeZone");
            {
                int overflowConstrain = 1;
                int offsetIndex = 3; /* default reject */
                /* Validate options before algorithmic validation */
                if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
                    return JS_EXCEPTION;
                int disIndex = 2; /* default compatible */
                if (argumentCount >= 2) {
                    static const CString disValues[] = { CSTR("earlier"), CSTR("later"), CSTR("compatible"), CSTR("reject") };
                    disIndex = tiGetStringOption(context, argumentValues[1], CSTR("disambiguation"), disValues, 4, 2);
                    if (disIndex < 0)
                        return JS_EXCEPTION;
                    static const CString offsetValues[] = { CSTR("use"), CSTR("ignore"), CSTR("prefer"), CSTR("reject") };
                    offsetIndex = tiGetStringOption(context, argumentValues[1], CSTR("offset"), offsetValues, 4, 3);
                    if (offsetIndex < 0)
                        return JS_EXCEPTION;
                }
                if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
                    return JS_EXCEPTION;
                if (!hasYear || !hasDay || (!hasMonth && !hasMonthCode))
                    return context->ThrowTypeError("missing required property");
                {
                    int resolvedMonth = 0;
                    if (hasMonthCode)
                        resolvedMonth = tiCalendarMonthCodeToMonth(calendar, year, monthFromCode, mcHasL);
                    if (hasMonth && hasMonthCode && month != resolvedMonth)
                        return context->ThrowRangeError("monthCode and month conflict");
                    if (hasMonthCode && !hasMonth)
                        month = resolvedMonth;
                }
                /* Validate monthCode suitability */
                if (hasMonthCode) {
                    if (isIsoCalendar) {
                        if (month < 1 || month > 12 || mcHasL)
                            return context->ThrowRangeError("invalid monthCode");
                    } else {
                        if (!tiCalendarValidateMonthCode(calendar, monthFromCode, mcHasL))
                            return context->ThrowRangeError("invalid monthCode");
                    }
                }
                if (day < 1)
                    return context->ThrowRangeError("invalid day");
                if (month < 1)
                    return context->ThrowRangeError("invalid month");
                if (hour < 0 || minute < 0 || second < 0 ||
                    ms < 0 || us < 0 || ns < 0)
                    return context->ThrowRangeError("invalid time");
                /* Apply overflow handling for month and day in calendar space */
                if (calendar != CAL_ISO8601 && calendar != CAL_GREGORY) {
                    int maximumMonth = tiCalendarMonthsInYear(calendar, year);
                    if (month > maximumMonth) {
                        if (!overflowConstrain)
                            return context->ThrowRangeError("invalid ZonedDateTime");
                        month = maximumMonth;
                    }
                    {
                        int dim = tiCalendarDaysInMonth(calendar, year, month);
                        if (day > dim) {
                            if (!overflowConstrain)
                                return context->ThrowRangeError("invalid ZonedDateTime");
                            day = dim;
                        }
                    }
                    {
                        int isoYear, isoMonth, isoDay;
                        tiCalendarDateToIso(calendar, year, month, day, &isoYear, &isoMonth, &isoDay);
                        year = isoYear; month = isoMonth; day = isoDay;
                    }
                } else {
                    int dim;
                    if (month > 12) {
                        if (!overflowConstrain)
                            return context->ThrowRangeError("invalid ZonedDateTime");
                        month = 12;
                    }
                    dim = plainDateDaysInMonth(year, month);
                    if (day > dim) {
                        if (!overflowConstrain)
                            return context->ThrowRangeError("invalid ZonedDateTime");
                        day = dim;
                    }
                }
                int64_t days = plainDateTimeToOrdinalDays(year, month, day);
                ts.secs = (days - 719162) * 86400LL + hour * 3600LL + minute * 60LL + second;
                ts.nsecs = (uint32_t)(ms * 1000000 + us * 1000 + ns);
                /* Adjust for timezone offset: UTC = local - offset */
                {
                    int64_t computedOffsetNanoseconds = 0;
                    int64_t localSecond = ts.secs;
                    int timeZoneId = tiTimeZoneFindId(timeZone);
                    if (timeZoneId >= 0) {
                        int64_t utcSecond;
                        int offset_sec;
                        if (offsetIndex == 2 && hasOffsetProperty) {
                            /* prefer: check both candidates for matching offset */
                            int64_t cand1Utc, cand2Utc;
                            int cand1Off, cand2Off;
                            if (tiTimeZoneLocalToUtc(timeZoneId, localSecond, 0, &cand1Utc, &cand1Off) < 0)
                                return context->ThrowRangeError("multiple instants found");
                            if (tiTimeZoneLocalToUtc(timeZoneId, localSecond, 1, &cand2Utc, &cand2Off) < 0)
                                return context->ThrowRangeError("multiple instants found");
                            {
                                int64_t cand1OffNanoseconds = (int64_t)cand1Off * 1000000000LL;
                                int64_t cand2OffNanoseconds = (int64_t)cand2Off * 1000000000LL;
                                if (propertyOffsetNanoseconds == cand1OffNanoseconds) {
                                    utcSecond = cand1Utc;
                                    offset_sec = cand1Off;
                                } else if (propertyOffsetNanoseconds == cand2OffNanoseconds) {
                                    utcSecond = cand2Utc;
                                    offset_sec = cand2Off;
                                } else {
                                    if (tiTimeZoneLocalToUtc(timeZoneId, localSecond, disIndex, &utcSecond, &offset_sec) < 0)
                                        return context->ThrowRangeError("multiple instants found");
                                }
                            }
                        } else {
                            if (tiTimeZoneLocalToUtc(timeZoneId, localSecond, disIndex, &utcSecond, &offset_sec) < 0)
                                return context->ThrowRangeError("multiple instants found");
                        }
                        ts.secs = utcSecond;
                        computedOffsetNanoseconds = (int64_t)offset_sec * 1000000000LL;
                    } else {
                        int64_t offsetNanoseconds = 0;
                        int ret2 = tiParseTemporalTimezoneString(timeZone, &offsetNanoseconds);
                        if (ret2 == 0) {
                            int64_t offset_sec = offsetNanoseconds / 1000000000LL;
                            int offsetNanosecond = (int)(offsetNanoseconds % 1000000000LL);
                            ts.secs -= offset_sec;
                            {
                                int newNanosecond = (int)ts.nsecs - offsetNanosecond;
                                if (newNanosecond < 0) {
                                    newNanosecond += 1000000000;
                                    ts.secs -= 1;
                                } else if (newNanosecond >= 1000000000) {
                                    newNanosecond -= 1000000000;
                                    ts.secs += 1;
                                }
                                ts.nsecs = (uint32_t)newNanosecond;
                            }
                            computedOffsetNanoseconds = offsetNanoseconds;
                        }
                    }
                    if (hasOffsetProperty) {
                        if (offsetIndex == 0) { /* use */
                            /* Use the property bag offset, overriding loop result */
                            int64_t offset_sec = propertyOffsetNanoseconds / 1000000000LL;
                            int offsetNanosecond = (int)(propertyOffsetNanoseconds % 1000000000LL);
                            ts.secs = localSecond - offset_sec;
                            {
                                int newNanosecond = (int)(ms * 1000000 + us * 1000 + ns) - offsetNanosecond;
                                if (newNanosecond < 0) {
                                    newNanosecond += 1000000000;
                                    ts.secs -= 1;
                                } else if (newNanosecond >= 1000000000) {
                                    newNanosecond -= 1000000000;
                                    ts.secs += 1;
                                }
                                ts.nsecs = (uint32_t)newNanosecond;
                            }
                        } else if (offsetIndex == 3) { /* reject */
                            if (computedOffsetNanoseconds != propertyOffsetNanoseconds)
                                return context->ThrowRangeError("offset does not match time zone");
                        }
                    }
                }
                return jsCreateZoneddatetime(context, &ts, timeZone, calendar);
            }
        }
    }
    if (JS_IsString(argumentValues[0])) {
        /* Parse ISO string using shared parser */
        const char *str = context->ToCString(argumentValues[0]);
        TISODateTimeParseResult r;
        char timeZone[TI_TIMEZONE_BUF_SIZE] = "UTC";
        JSTimeSpec ts;
        int overflowConstrain = 1;
        int offsetIndex = 3; /* default reject */
        int64_t timeZoneOffsetNanoseconds = 0;
        int hasComputedUtc = 0;
        if (!str)
            return JS_EXCEPTION;
        if (tiParseIsoDatetimeString(context, str, &r, TI_PARSE_DEFAULT) < 0) {
            context->FreeCString(str);
            return context->ThrowRangeError("invalid ZonedDateTime string");
        }
        context->FreeCString(str);
        /* ZonedDateTime strings must have a bracket timezone annotation */
        if (!r.hasTimeZoneAnnotation)
            return context->ThrowRangeError("invalid ZonedDateTime string");
        /* ZonedDateTime must have date */
        if (!r.hasDate)
            return context->ThrowRangeError("invalid ZonedDateTime string");
        /* UTC designator or prefix offset requires time component */
        if ((r.hasUtc || r.hasTimeZoneOffset) && !r.hasTime)
            return context->ThrowRangeError("invalid ZonedDateTime string");
        pstrcpy(timeZone, sizeof(timeZone), r.timeZoneAnnotation);
        /* Canonicalize UTC */
        if (timeZone[0] == 'u' || timeZone[0] == 'U') {
            if ((timeZone[1] == 't' || timeZone[1] == 'T') &&
                (timeZone[2] == 'c' || timeZone[2] == 'C') && timeZone[3] == '\0')
                pstrcpy(timeZone, sizeof(timeZone), "UTC");
        }
        /* Read options in spec order: disambiguation, offset, overflow */
        int disIndex = 2; /* default compatible */
        if (argumentCount >= 2 && tiValidateOptionsObject(context, argumentValues[1]) < 0)
            return JS_EXCEPTION;
        if (argumentCount >= 2) {
            static const CString disValues[] = { CSTR("earlier"), CSTR("later"), CSTR("compatible"), CSTR("reject") };
            disIndex = tiGetStringOption(context, argumentValues[1], CSTR("disambiguation"), disValues, 4, 2);
            if (disIndex < 0)
                return JS_EXCEPTION;
            static const CString offsetValues[] = { CSTR("use"), CSTR("ignore"), CSTR("prefer"), CSTR("reject") };
            offsetIndex = tiGetStringOption(context, argumentValues[1], CSTR("offset"), offsetValues, 4, 3);
            if (offsetIndex < 0)
                return JS_EXCEPTION;
        }
        if (argumentCount >= 2 && tiGetOverflowOption(context, argumentValues[1], &overflowConstrain) < 0)
            return JS_EXCEPTION;
        /* Compute epoch seconds from parsed fields */
        {
            int64_t days = plainDateTimeToOrdinalDays(r.year, r.month, r.day);
            {
                /* CheckISODaysRange: validate local date if needed */
                int checkLocal = r.hasUtc;
                if (!checkLocal && (offsetIndex == 2 || offsetIndex == 3))
                    checkLocal = 1;
                if (checkLocal) {
                    int64_t epochDays = days - 719162;
                    if (epochDays < -100000000LL || epochDays > 100000000LL)
                        return context->ThrowRangeError("invalid ZonedDateTime string");
                }
            }
            ts.secs = (days - 719162) * 86400LL + r.hour * 3600LL + r.minute * 60LL + r.second;
            ts.nsecs = (uint32_t)(r.millisecond * 1000000 + r.microsecond * 1000 + r.nanosecond);
        }
        /* Determine timezone offset to subtract */
        {
            int64_t prefixOffsetNanoseconds = 0;
            int64_t timezoneOffsetNanoseconds = 0;
            int hasTimezoneOffset = 0;
            int timeZoneId = -1;

            if (r.hasTimeZoneOffset) {
                prefixOffsetNanoseconds = (int64_t)r.timeZoneOffsetSeconds * 1000000000LL + r.timeZoneOffsetNanoseconds;
            }

            /* Compute timezone offset from bracket annotation */
            {
                size_t timeZoneLength = strlen(timeZone);
                if ((timeZone[0] == '+' || timeZone[0] == '-') &&
                    (timeZoneLength == 3 || timeZoneLength == 5 || (timeZoneLength == 6 && timeZone[3] == ':'))) {
                    int timeZoneSign = (timeZone[0] == '-') ? -1 : 1;
                    int timeZoneHour = (timeZone[1] - '0') * 10 + (timeZone[2] - '0');
                    int timeZoneMinute = 0;
                    if (timeZoneLength == 5)
                        timeZoneMinute = (timeZone[3] - '0') * 10 + (timeZone[4] - '0');
                    else if (timeZoneLength == 6)
                        timeZoneMinute = (timeZone[4] - '0') * 10 + (timeZone[5] - '0');
                    timezoneOffsetNanoseconds = timeZoneSign * ((int64_t)timeZoneHour * 3600 + timeZoneMinute * 60) * 1000000000LL;
                    hasTimezoneOffset = 1;
                }
            }

            timeZoneId = tiTimeZoneFindId(timeZone);

            {
                int isFixedOrUtc = hasTimezoneOffset || strcmp(timeZone, "UTC") == 0;
                if (r.hasUtc) {
                    timeZoneOffsetNanoseconds = 0;
                } else if (r.hasTimeZoneOffset) {
                    /* Both prefix offset and bracket timezone present */
                    if (timeZoneId >= 0) {
                        /* For reject and prefer-match-check, compute offset using
                           prefix as a rough guess. For ignore/prefer-mismatch, use
                           ti_tz_local_to_utc with disambiguation. */
                        int64_t guessSecond = ts.secs - prefixOffsetNanoseconds / 1000000000LL;
                        int offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, guessSecond);
                        int64_t computedOffsetNanoseconds = (int64_t)offset_sec * 1000000000LL;
                        /* Check for ambiguous local time near transitions (e.g. Pacific/Niue).
                           Only when an earlier candidate has an offset within 60 seconds
                           of the prefix offset (minute-rounded match). */
                        if (!r.timeZoneOffsetHasSeconds) {
                            int previousOffsetSecond = tiTimeZonePreviousOffsetAtSecond(timeZoneId, guessSecond);
                            int64_t previousOffsetNanoseconds = (int64_t)previousOffsetSecond * 1000000000LL;
                            int64_t diff = prefixOffsetNanoseconds - previousOffsetNanoseconds;
                            if (diff < 0) diff = -diff;
                            if (diff < 60 * 1000000000LL) {
                                int64_t cand1 = ts.secs - computedOffsetNanoseconds / 1000000000LL;
                                int64_t cand2 = ts.secs - previousOffsetNanoseconds / 1000000000LL;
                                if (cand2 < cand1 &&
                                    tiTimeZoneOffsetAtSecond(timeZoneId, cand2) == previousOffsetSecond &&
                                    tiTimeZoneOffsetAtSecond(timeZoneId, cand1) == offset_sec) {
                                    computedOffsetNanoseconds = previousOffsetNanoseconds;
                                }
                            }
                        }
                        if (offsetIndex == 3) { /* reject */
                            if (r.timeZoneOffsetHasSeconds) {
                                if (prefixOffsetNanoseconds != computedOffsetNanoseconds)
                                    return context->ThrowRangeError("offset does not match time zone");
                                timeZoneOffsetNanoseconds = prefixOffsetNanoseconds;
                            } else {
                                int64_t diffNanoseconds = prefixOffsetNanoseconds - computedOffsetNanoseconds;
                                if (diffNanoseconds < 0)
                                    diffNanoseconds = -diffNanoseconds;
                                if (diffNanoseconds >= 60 * 1000000000LL)
                                    return context->ThrowRangeError("offset does not match time zone");
                                timeZoneOffsetNanoseconds = computedOffsetNanoseconds;
                            }
                        } else if (offsetIndex == 0) { /* use */
                            timeZoneOffsetNanoseconds = prefixOffsetNanoseconds;
                        } else if (offsetIndex == 1) { /* ignore */
                            int64_t utcSecond;
                            int actOffsetSecond;
                            if (tiTimeZoneLocalToUtc(timeZoneId, ts.secs, disIndex, &utcSecond, &actOffsetSecond) < 0)
                                return context->ThrowRangeError("multiple instants found");
                            ts.secs = utcSecond;
                            timeZoneOffsetNanoseconds = (int64_t)actOffsetSecond * 1000000000LL;
                            hasComputedUtc = 1;
                        } else { /* prefer */
                            /* prefer only uses the prefix offset when it exactly
                               matches the computed offset. Minute-rounded offsets
                               that are within 60s but not exact are treated like ignore. */
                            if (prefixOffsetNanoseconds == computedOffsetNanoseconds) {
                                timeZoneOffsetNanoseconds = prefixOffsetNanoseconds;
                            } else {
                                int64_t utcSecond;
                                int actOffsetSecond;
                                if (tiTimeZoneLocalToUtc(timeZoneId, ts.secs, disIndex, &utcSecond, &actOffsetSecond) < 0)
                                    return context->ThrowRangeError("multiple instants found");
                                ts.secs = utcSecond;
                                timeZoneOffsetNanoseconds = (int64_t)actOffsetSecond * 1000000000LL;
                                hasComputedUtc = 1;
                            }
                        }
                    } else if (!isFixedOrUtc) {
                        /* Unsupported IANA timezone: can't verify agreement, use prefix offset */
                        timeZoneOffsetNanoseconds = prefixOffsetNanoseconds;
                    } else if (offsetIndex == 3) { /* reject */
                        if (prefixOffsetNanoseconds != timezoneOffsetNanoseconds)
                            return context->ThrowRangeError("offset does not match time zone");
                        timeZoneOffsetNanoseconds = prefixOffsetNanoseconds;
                    } else if (offsetIndex == 0) { /* use */
                        timeZoneOffsetNanoseconds = prefixOffsetNanoseconds;
                    } else if (offsetIndex == 1) { /* ignore */
                        timeZoneOffsetNanoseconds = hasTimezoneOffset ? timezoneOffsetNanoseconds : 0;
                    } else { /* prefer */
                        if (prefixOffsetNanoseconds == timezoneOffsetNanoseconds)
                            timeZoneOffsetNanoseconds = prefixOffsetNanoseconds;
                        else
                            timeZoneOffsetNanoseconds = hasTimezoneOffset ? timezoneOffsetNanoseconds : 0;
                    }
                } else {
                    /* Only bracket timezone (no prefix offset) */
                    if (timeZoneId >= 0) {
                        if (!r.hasTime) {
                            /* Date-only string: use GetStartOfDay semantics */
                            int64_t utcSecond = tiGetStartOfDaySecond(timeZoneId, ts.secs);
                            if (utcSecond == INT64_MIN)
                                return context->ThrowRangeError("multiple instants found");
                            ts.secs = utcSecond;
                            timeZoneOffsetNanoseconds = (int64_t)tiTimeZoneOffsetAtSecond(timeZoneId, utcSecond) * 1000000000LL;
                            hasComputedUtc = 1;
                        } else {
                            int64_t utcSecond;
                            int offset_sec;
                            if (tiTimeZoneLocalToUtc(timeZoneId, ts.secs, disIndex, &utcSecond, &offset_sec) < 0)
                                return context->ThrowRangeError("multiple instants found");
                            ts.secs = utcSecond;
                            timeZoneOffsetNanoseconds = (int64_t)offset_sec * 1000000000LL;
                            hasComputedUtc = 1;
                        }
                    } else {
                        timeZoneOffsetNanoseconds = hasTimezoneOffset ? timezoneOffsetNanoseconds : 0;
                    }
                }
            }
        }
        /* Apply offset: UTC = local - offset */
        if (!hasComputedUtc) {
            int64_t offset_sec = timeZoneOffsetNanoseconds / 1000000000LL;
            int offsetNanosecond = (int)(timeZoneOffsetNanoseconds % 1000000000LL);
            ts.secs -= offset_sec;
            {
                int newNanosecond = (int)ts.nsecs - offsetNanosecond;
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
        {
            CalendarType cal = r.hasCalendar ? r.calendar : CAL_ISO8601;
            if (cal == CAL_UNKNOWN)
                return context->ThrowRangeError("invalid calendar ID");
            return jsCreateZoneddatetime(context, &ts, timeZone, cal);
        }
    }
    return context->ThrowTypeError("unsupported argument type for Temporal.ZonedDateTime.from");
}

static const JSCFunctionListEntry jsZoneddatetimePrototypeFunctions[] = {
    JS_CGETSET_DEF("epochNanoseconds", js_zoneddatetime_get_epochNanoseconds, NULL),
    JS_CGETSET_DEF("epochMilliseconds", js_zoneddatetime_get_epochMilliseconds, NULL),
    JS_CGETSET_DEF("timeZoneId", js_zoneddatetime_get_timeZoneId, NULL),
    JS_CGETSET_DEF("calendarId", js_zoneddatetime_get_calendarId, NULL),
    JS_CGETSET_DEF("year", jsZoneddatetimeGetYear, NULL),
    JS_CGETSET_DEF("month", jsZoneddatetimeGetMonth, NULL),
    JS_CGETSET_DEF("day", jsZoneddatetimeGetDay, NULL),
    JS_CGETSET_DEF("hour", jsZoneddatetimeGetHour, NULL),
    JS_CGETSET_DEF("minute", jsZoneddatetimeGetMinute, NULL),
    JS_CGETSET_DEF("second", jsZoneddatetimeGetSecond, NULL),
    JS_CGETSET_DEF("millisecond", jsZoneddatetimeGetMillisecond, NULL),
    JS_CGETSET_DEF("microsecond", jsZoneddatetimeGetMicrosecond, NULL),
    JS_CGETSET_DEF("nanosecond", jsZoneddatetimeGetNanosecond, NULL),
    JS_CGETSET_DEF("offset", jsZoneddatetimeGetOffset, NULL),
    JS_CGETSET_DEF("offsetNanoseconds", js_zoneddatetime_get_offsetNanoseconds, NULL),
    JS_CGETSET_DEF("era", jsZoneddatetimeGetEra, NULL),
    JS_CGETSET_DEF("eraYear", js_zoneddatetime_get_eraYear, NULL),
    JS_CGETSET_DEF("monthCode", js_zoneddatetime_get_monthCode, NULL),
    JS_CGETSET_DEF("inLeapYear", js_zoneddatetime_get_inLeapYear, NULL),
    JS_CGETSET_DEF("daysInYear", js_zoneddatetime_get_daysInYear, NULL),
    JS_CGETSET_DEF("daysInWeek", js_zoneddatetime_get_daysInWeek, NULL),
    JS_CGETSET_DEF("monthsInYear", js_zoneddatetime_get_monthsInYear, NULL),
    JS_CGETSET_DEF("hoursInDay", js_zoneddatetime_get_hoursInDay, NULL),
    JS_CGETSET_DEF("weekOfYear", js_zoneddatetime_get_weekOfYear, NULL),
    JS_CGETSET_DEF("yearOfWeek", js_zoneddatetime_get_yearOfWeek, NULL),
    JS_CGETSET_DEF("daysInMonth", js_zoneddatetime_get_daysInMonth, NULL),
    JS_CGETSET_DEF("dayOfYear", js_zoneddatetime_get_dayOfYear, NULL),
    JS_CGETSET_DEF("dayOfWeek", js_zoneddatetime_get_dayOfWeek, NULL),
    JS_CFUNC_MAGIC_DEF("add", 1, jsZoneddatetimeAddSubtract, 1),
    JS_CFUNC_MAGIC_DEF("subtract", 1, jsZoneddatetimeAddSubtract, 0),
    JS_CFUNC_DEF("round", 1, jsZoneddatetimeRound),
    JS_CFUNC_MAGIC_DEF("until", 1, jsZoneddatetimeDifference, 1),
    JS_CFUNC_MAGIC_DEF("since", 1, jsZoneddatetimeDifference, 0),
    JS_CFUNC_DEF("startOfDay", 0, js_zoneddatetime_startOfDay),
    JS_CFUNC_DEF("getTimeZoneTransition", 1, js_zoneddatetime_getTimeZoneTransition),
    JS_CFUNC_DEF("equals", 1, jsZoneddatetimeEquals),
    JS_CFUNC_DEF("with", 1, jsZoneddatetimeWith),
    JS_CFUNC_DEF("withCalendar", 1, js_zoneddatetime_withCalendar),
    JS_CFUNC_DEF("withPlainTime", 0, js_zoneddatetime_withPlainTime),
    JS_CFUNC_DEF("withTimeZone", 1, js_zoneddatetime_withTimeZone),
    JS_CFUNC_DEF("toString", 0, js_zoneddatetime_toString),
    JS_CFUNC_DEF("toJSON", 0, js_zoneddatetime_toJSON),
    JS_CFUNC_DEF("toLocaleString", 0, js_zoneddatetime_toLocaleString),
    JS_CFUNC_DEF("valueOf", 0, js_zoneddatetime_valueOf),
    JS_CFUNC_DEF("toInstant", 0, js_zoneddatetime_toInstant),
    JS_CFUNC_DEF("toPlainDateTime", 0, js_zoneddatetime_toPlainDateTime),
    JS_CFUNC_DEF("toPlainDate", 0, js_zoneddatetime_toPlainDate),
    JS_CFUNC_DEF("toPlainTime", 0, js_zoneddatetime_toPlainTime),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Temporal.ZonedDateTime", JS_PROP_CONFIGURABLE),
};

static const JSCFunctionListEntry jsZoneddatetimeStaticFunctions[] = {
    JS_CFUNC_DEF("from", 1, jsZoneddatetimeFrom),
    JS_CFUNC_DEF("compare", 2, jsZoneddatetimeCompare),
};

int jsAddZoneddatetime(JSContext *context, JSValue temporalObject)
{
    JSValue constructor;
    
    JS_NewClassID(&jsZoneddatetimeClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsZoneddatetimeClassId, &jsZoneddatetimeClass);
    
    constructor = context->NewCConstructor((int)jsZoneddatetimeClassId, CSTR("ZonedDateTime"),
                               (JSCFunction *)jsZoneddatetimeConstructor, 2,
                               JS_CFUNC_constructor, 0,
                               JS_UNDEFINED,
                               jsZoneddatetimeStaticFunctions, countof(jsZoneddatetimeStaticFunctions),
                               jsZoneddatetimePrototypeFunctions, countof(jsZoneddatetimePrototypeFunctions),
                               JS_NEW_CTOR_NO_GLOBAL);
    if (JS_IsException(constructor))
        return -1;
    if (context->DefinePropertyValueStr(temporalObject, CSTR("ZonedDateTime"), constructor,
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
        return -1;
    return 0;
}
