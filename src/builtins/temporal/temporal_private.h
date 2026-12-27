/*
 * QuickJS Temporal implementation - private header
 */

#ifndef TEMPORAL_PRIVATE_H
#define TEMPORAL_PRIVATE_H

#include "internal.h"
#include "timezone.h"

/* 128-bit integer type: __int128 on 64-bit, _BitInt(128) on 32-bit */
#ifdef __SIZEOF_INT128__
typedef __int128 jsInt128T;
typedef unsigned __int128 jsUint128T;
#else
typedef _BitInt(128) jsInt128T;
typedef unsigned _BitInt(128) jsUint128T;
#endif

/* Temporal limits */
#define INSTANT_MAX_SECS 8640000000000LL

/* JSTimeSpec is used by Intl.DurationFormat and Temporal */
typedef struct JSTimeSpec {
    int64_t secs;
    uint32_t nsecs;
} JSTimeSpec;

JSValue tiTimespecToBigint(JSContext *context, const JSTimeSpec *ts);
int tiBigintToTimespec(JSContext *context, JSValueConst value, JSTimeSpec *ts);

int tiIsPartialTemporalObject(JSContext *context, JSValueConst object);



static inline int tiValidateOptionsObject(JSContext *context, JSValueConst v)
{
    if (!JS_IsUndefined(v) && !JS_IsObject(v)) {
        context->ThrowTypeError("options must be an object");
        return -1;
    }
    return 0;
}

#include "calendar.h"

/* PlainTime data */
typedef struct JSPlainTimeData {
    int hour;
    int minute;
    int second;
    int millisecond;
    int microsecond;
    int nanosecond;
} JSPlainTimeData;

/* PlainDateTime data */
typedef struct JSPlainDateTimeData {
    int year;
    int month;
    int day;
    int hour;
    int minute;
    int second;
    int millisecond;
    int microsecond;
    int nanosecond;
    CalendarType calendar;
} JSPlainDateTimeData;

/* Packed js_int128_t wrapper for use in structs that must be 8-byte aligned */
typedef struct __attribute__((packed)) JSPackedInt128 {
    jsInt128T int128Value;
} JSPackedInt128;

/* Duration data (shared with Instant arithmetic) */
typedef struct JSDurationData {
    int64_t years;
    int64_t months;
    int64_t weeks;
    int64_t days;
    int64_t hours;
    int64_t minutes;
    int64_t seconds;
    int64_t milliseconds;
    JSPackedInt128 microseconds;
    JSPackedInt128 nanoseconds;
} JSDurationData;

typedef enum {
    TI_UNIT_AUTO = -102,
    TI_UNIT_INVALID = -100,
    TI_UNIT_YEAR = -4,
    TI_UNIT_MONTH = -3,
    TI_UNIT_WEEK = -2,
    TI_UNIT_DAY = -1,
    TI_UNIT_HOUR = 0,
    TI_UNIT_MINUTE = 1,
    TI_UNIT_SECOND = 2,
    TI_UNIT_MILLISECOND = 3,
    TI_UNIT_MICROSECOND = 4,
    TI_UNIT_NANOSECOND = 5,
} TIUnit;

#define TI_UNIT_OPT_ALLOW_UNDEFINED 1
#define TI_UNIT_OPT_ALLOW_AUTO      2

/* Instant data */
typedef struct {
    JSTimeSpec ts;
} JSInstantData;

/* ZonedDateTime data */
typedef struct {
    JSTimeSpec ts;
    char timeZone[TI_TIMEZONE_BUF_SIZE];
    CalendarType calendar;
} JSZonedDateTimeData;

/* PlainDate data */
typedef struct {
    int year;
    int month;
    int day;
    CalendarType calendar;
} JSPlainDateData;

/* PlainMonthDay data (stores ISO date) */
typedef struct {
    int isoYear;
    int isoMonth;
    int isoDay;
    CalendarType calendar;
} JSPlainMonthDayData;

static inline void plainMonthDayGetCalendarDate(JSPlainMonthDayData *s, int *calendarYear, int *calendarMonth, int *calendarDay)
{
    tiIsoToCalendarDate(s->calendar, s->isoYear, s->isoMonth, s->isoDay, calendarYear, calendarMonth, calendarDay);
}

/* PlainYearMonth data (stores ISO date) */
typedef struct {
    int isoYear;
    int isoMonth;
    int isoDay;
    CalendarType calendar;
} JSPlainYearMonthData;

static inline void plainYearMonthGetCalendarDate(JSPlainYearMonthData *s, int *calendarYear, int *calendarMonth, int *calendarDay)
{
    tiIsoToCalendarDate(s->calendar, s->isoYear, s->isoMonth, s->isoDay, calendarYear, calendarMonth, calendarDay);
}

/* Forward declarations */
extern JSClassID jsPlaindateClassId;
extern JSClassID jsPlaintimeClassId;
extern JSClassID jsPlaindatetimeClassId;
extern JSClassID jsZoneddatetimeClassId;
extern JSClassID jsPlainmonthdayClassId;
extern JSClassID jsPlainyearmonthClassId;
extern JSClassID jsInstantClassId;
JSValue jsCreateZoneddatetime(JSContext *context, const JSTimeSpec *ts,
                                const char *timeZone, CalendarType calendar);
JSValue jsZoneddatetimeFrom(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues);
JSValue jsCreateInstant(JSContext *context, const JSTimeSpec *ts);
JSValue jsCreatePlaintime(JSContext *context, const JSPlainTimeData *t);
JSValue jsCreatePlaindate(JSContext *context, int year, int month, int day);
JSValue jsCreatePlaindateWithCalendar(JSContext *context, int year, int month, int day, CalendarType calendar);
JSValue jsCreatePlaindatetime(JSContext *context, int year, int month, int day,
                                 int hour, int minute, int second,
                                 int millisecond, int microsecond, int nanosecond);
JSValue jsCreatePlaindatetimeWithCalendar(JSContext *context, int year, int month, int day,
                                                int hour, int minute, int second,
                                                int millisecond, int microsecond, int nanosecond,
                                                CalendarType calendar);
int plainDateTimeIsWithinLimits(int year, int month, int day,
                                 int hour, int minute, int second,
                                 int millisecond, int microsecond, int nanosecond);
JSValue jsCreatePlainyearmonthWithCalendar(JSContext *context, int year, int month, int referenceISODay, CalendarType calendar);
JSValue jsCreatePlainmonthdayWithCalendar(JSContext *context, int isoYear, int isoMonth, int isoDay, CalendarType calendar);
int jsToTemporalDuration(JSContext *context, JSValueConst item, JSDurationData *out);
int durationHasMixedSigns(const JSDurationData *d);
int durationIsOutOfRange(const JSDurationData *d);
typedef enum {
    ROUND_CEIL,
    ROUND_FLOOR,
    ROUND_EXPAND,
    ROUND_TRUNC,
    ROUND_HALF_CEIL,
    ROUND_HALF_FLOOR,
    ROUND_HALF_EXPAND,
    ROUND_HALF_TRUNC,
    ROUND_HALF_EVEN,
} TIRoundingMode;

TIUnit tiStringToUnit(const char *str, size_t length);
int64_t tiRoundToIncrementAsIfPositive(int64_t x, int64_t increment, TIRoundingMode mode);
int64_t tiRoundToIncrement(int64_t x, int64_t increment, TIRoundingMode mode);
jsInt128T tiRoundToIncrement128(jsInt128T x, jsInt128T increment, TIRoundingMode mode);
jsInt128T tiRoundToIncrementAsIfPositive128(jsInt128T x, jsInt128T increment, TIRoundingMode mode);
int tiParseRoundingMode(JSContext *context, JSValueConst value, TIRoundingMode *out);

/* Moved from temporal_private.h inline functions */
int tiIsMinusZeroYear(const char *str);
int tiIsMinusZero(JSValueConst v);
void tiFormatCanonicalTimezone(int64_t offsetNanoseconds, int isUtc, char *out, size_t out_size);
void tiAppendCalendarAnnotation(char *buffer, int buf_size, CalendarType cal, int calendarName);
int tiCanonicalizeTimezoneIdentifier(const char *str, int64_t offsetNanoseconds, char *out, size_t out_size);
int tiValidateConstructorCalendar(JSContext *context, JSValueConst v, CalendarType *out);
int tiValidateTimezoneIdentifier(JSContext *context, JSValueConst v, const char **outString);
int isValidEpochTimespec(const JSTimeSpec *ts);

static inline jsInt128T tiSecondNanosecondToNanoseconds(int64_t secs, uint32_t nsecs)
{
    return (jsInt128T)secs * 1000000000LL + nsecs;
}

static inline jsInt128T tiTimespecToNanoseconds(const JSTimeSpec *ts)
{
    return tiSecondNanosecondToNanoseconds(ts->secs, ts->nsecs);
}

static inline jsInt128T tiDurationTimeFieldsToNanoseconds(const JSDurationData *d)
{
    return (jsInt128T)d->hours * 3600000000000LL
         + (jsInt128T)d->minutes * 60000000000LL
         + (jsInt128T)d->seconds * 1000000000LL
         + (jsInt128T)d->milliseconds * 1000000LL
         + d->microseconds.int128Value * 1000LL
         + d->nanoseconds.int128Value;
}

static inline void tiNanosecondsToTimespec(jsInt128T ns, JSTimeSpec *ts)
{
    int32_t nsecs;
    ts->secs = (int64_t)(ns / 1000000000LL);
    nsecs = ns % 1000000000LL;
    if (nsecs < 0) {
        nsecs += 1000000000;
        ts->secs -= 1;
    }
    ts->nsecs = nsecs;
}



JSValue tiGetMonthCode(JSContext *context, CalendarType cal, int year, int month);
static inline CalendarType tiCalendarStringToEnumWithAliases(const char *str)
{
    return tiCalendarStringToEnum(str);
}
static inline int tiCalendarEnforcesMonthMonthcodeAgreement(CalendarType cal)
{
    /* Hebrew, Chinese, and Dangi calendars allow month and monthCode to disagree
       because month numbers shift in leap years */
    return cal != CAL_HEBREW && cal != CAL_CHINESE && cal != CAL_DANGI;
}

int64_t tiUnitToNanoseconds(TIUnit unit);
/* Parse a unit option (smallestUnit, largestUnit, unit) from an options object.
   Returns 0 on success, -1 on error (exception thrown).
   flags: bitwise OR of TI_UNIT_OPT_ALLOW_UNDEFINED and/or TI_UNIT_OPT_ALLOW_AUTO.
   If ALLOW_UNDEFINED is set and the property is undefined, *out = default_unit.
   If ALLOW_AUTO is set and the value is "auto", *out = TI_UNIT_AUTO.
   Otherwise throws RangeError for undefined or invalid strings. */
int tiParseUnitOption(JSContext *context, JSValueConst options, CString property,
                          TIUnit *out, int flags, TIUnit defaultUnit);
int tiGetRoundingIncrementOption(JSContext *context, JSValueConst options, int64_t *out);
int tiGetRoundingModeOptionDefault(JSContext *context, JSValueConst options, TIRoundingMode *out, int defaultMode);
int tiGetRoundingModeOption(JSContext *context, JSValueConst options, TIRoundingMode *out);
int tiGetCalendarNameOption(JSContext *context, JSValueConst options, int *out);
int tiGetFractionalSecondDigitsOption(JSContext *context, JSValueConst options, int *out);
TIRoundingMode tiNegateRoundingMode(TIRoundingMode mode);

/* Map smallestUnit to precision_type used by toString methods.
   Returns: 10=minute, 11=second, 12=ms, 13=us, 14=ns, -1 for invalid. */
static inline int tiPrecisionFromSmallestUnit(TIUnit unit)
{
    switch (unit) {
    case TI_UNIT_MINUTE: return 10;
    case TI_UNIT_SECOND: return 11;
    case TI_UNIT_MILLISECOND: return 12;
    case TI_UNIT_MICROSECOND: return 13;
    case TI_UNIT_NANOSECOND: return 14;
    default: return -1;
    }
}

/* Create a Temporal object respecting newTarget's prototype per spec */

/* JSTimeSpec helpers for Temporal */


static inline double timespecToMilliseconds(const JSTimeSpec *ts)
{
    return (double)ts->secs * 1000.0 + (double)ts->nsecs / 1000000.0;
}


void tiEpochSecondToDate(int64_t epochSecond, int64_t *year, int *month, int *day,
                           int *hour, int *minute, int *second);
void tiZoneddatetimeToLocal(const char *timeZone, int64_t epochSecond, int epochNanosecond,
                                int64_t *outYear, int *outMonth, int *outDay,
                                int *outHour, int *outMinute, int *outSecond,
                                int *outMilliseconds, int *outMicroseconds, int *outNanoseconds);

static inline int64_t floorDiv64(int64_t a, uint64_t b)
{
    int64_t bi = (int64_t)b;
    if (a >= 0)
        return a / bi;
    else
        return (a - bi + 1) / bi;
}

static inline int64_t floorDivrem64(int64_t *propertySlot, int64_t a, uint64_t b)
{
    int64_t bi = (int64_t)b;
    int64_t q = a / bi;
    int64_t r = a % bi;
    if (r < 0) {
        q--;
        r += bi;
    }
    *propertySlot = r;
    return q;
}

static inline int32_t floorDiv32(int32_t a, uint32_t b)
{
    int32_t bi = (int32_t)b;
    if (a >= 0)
        return a / bi;
    else
        return (a - bi + 1) / bi;
}



int64_t plainDateTimeToOrdinalDays(int year, int month, int day);
int plainDateDaysInMonth(int year, int month);
int plainDateIsValidDate(int year, int month, int day);
int plainDateIsLeapYear(int year);
int plainDateDayOfYear(int year, int month, int day);
void plainDateTimeFromOrdinalDays(int64_t ordinal, int *year, int *month, int *day);
int tiIsDateWithinIsoLimits(int year, int month, int day);
void tiIsoCalendarDateUntil(int oneYear, int oneMonth, int oneDay,
                                 int twoYear, int twoMonth, int twoDay,
                                 TIUnit largestUnit,
                                 int64_t *outYears, int64_t *outMonths,
                                 int64_t *outWeeks, int64_t *outDays);
int tiIsoCalendarDateAdd(int year, int month, int day,
                              int64_t years, int64_t months, int64_t weeks, int64_t days,
                              int *outYear, int *outMonth, int *outDay);
int tiIsoDatetimeAddDuration(
    int year, int month, int day,
    int hour, int minute, int second, int ms, int us, int ns,
    int64_t dyears, int64_t dmonths, int64_t dweeks, int64_t ddays,
    int64_t dhours, int64_t dminutes, int64_t dseconds,
    int64_t dms, jsInt128T dus, jsInt128T dns,
    int *outYear, int *outMonth, int *outDay,
    int *outHour, int *outMinute, int *outSecond,
    int *outMilliseconds, int *outMicroseconds, int *outNanoseconds);
int tiCalendarDatetimeDifference(
    CalendarType cal,
    int y1, int m1, int d1, int h1, int min1, int s1, int ms1, int us1, int ns1,
    int y2, int m2, int d2, int h2, int min2, int s2, int ms2, int us2, int ns2,
    TIUnit largestUnit,
    JSDurationData *out);

int tiIsoDatetimeDifference(
    int y1, int m1, int d1, int h1, int min1, int s1, int ms1, int us1, int ns1,
    int y2, int m2, int d2, int h2, int min2, int s2, int ms2, int us2, int ns2,
    TIUnit largestUnit,
    JSDurationData *out);
int tiRoundRelativeDurationIso(
    JSContext *context,
    int relativeYear, int relativeMonth, int relativeDay,
    int relativeHour, int relativeMinute, int relativeSecond,
    int relativeMilliseconds, int relativeMicroseconds, int relativeNanoseconds,
    const JSDurationData *duration,
    TIUnit largestUnit, TIUnit smallestUnit,
    int64_t increment, TIRoundingMode roundingMode,
    BOOL has_timeZone,
    JSDurationData *out);

void tiBalanceTimeDuration(JSDurationData *d, TIUnit largestUnit);
int tiRoundIsoDateDuration(JSContext *context,
                                int originYear, int originMonth, int originDay,
                                int destinationYear, int destinationMonth, int destinationDay,
                                int64_t relativeTimeNanoseconds, int64_t destinationTimeNanoseconds,
                                int64_t years, int64_t months, int64_t weeks, int64_t days,
                                TIUnit largestUnit, TIUnit smallestUnit,
                                int64_t increment, TIRoundingMode roundingMode,
                                int doBubble,
                                BOOL has_timeZone,
                                int64_t *outYears, int64_t *outMonths,
                                int64_t *outWeeks, int64_t *outDays);

/* ZonedDateTime functions */
JSValue jsZoneddatetimeAdd(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues);
int tiZoneddatetimeAddDurationIso(const char *timeZone, CalendarType calendar,
                                       JSTimeSpec origin, JSDurationData *duration,
                                       int overflowConstrain, JSTimeSpec *out);
int tiZoneddatetimeDifferenceIso(const char *timeZone, CalendarType calendar,
                                     JSTimeSpec start, JSTimeSpec end,
                                     TIUnit largestUnit, JSDurationData *out);

/* Instant functions */
int jsAddInstant(JSContext *context, JSValue temporalObject);

/* Duration functions */
int jsAddDuration(JSContext *context, JSValue temporalObject);
int jsParseDurationString(JSContext *context, const char *str, JSDurationData *out);
JSValue jsCreateDuration(JSContext *context, const JSDurationData *d);

/* PlainTime functions */
int jsAddPlaintime(JSContext *context, JSValue temporalObject);
JSValue jsPlaintimeFrom(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues);

/* Now functions */
int jsAddNow(JSContext *context, JSValue temporalObject);

/* PlainDate functions */
int jsAddPlaindate(JSContext *context, JSValue temporalObject);

/* PlainDateTime functions */
int jsAddPlaindatetime(JSContext *context, JSValue temporalObject);

/* PlainYearMonth functions */
int jsAddPlainyearmonth(JSContext *context, JSValue temporalObject);

/* PlainMonthDay functions */
int jsAddPlainmonthday(JSContext *context, JSValue temporalObject);

/* ZonedDateTime functions */
int jsAddZoneddatetime(JSContext *context, JSValue temporalObject);
int jsZoneddatetimeGetTimespec(JSContext *context, JSValueConst value, JSTimeSpec *ts);

/* TimeZone string parsing */
int tiParseTemporalTimezoneString(const char *str, int64_t *offsetNanoseconds);
void tiGetDefaultTimezone(char *buffer, size_t buf_size);
int tiGetStringOption(JSContext *context, JSValueConst options, CString property,
                          const CString *validValues, int num_values, int defaultIndex);
int tiGetOverflowOption(JSContext *context, JSValueConst options, int *overflowConstrain);

/* Calendar Fields Record - like PrepareCalendarFields from the spec */
#define TI_FIELD_YEAR        (1U << 0)
#define TI_FIELD_MONTH       (1U << 1)
#define TI_FIELD_MONTH_CODE  (1U << 2)
#define TI_FIELD_DAY         (1U << 3)
#define TI_FIELD_HOUR        (1U << 4)
#define TI_FIELD_MINUTE      (1U << 5)
#define TI_FIELD_SECOND      (1U << 6)
#define TI_FIELD_MILLISECOND (1U << 7)
#define TI_FIELD_MICROSECOND (1U << 8)
#define TI_FIELD_NANOSECOND  (1U << 9)
#define TI_FIELD_OFFSET      (1U << 10)
#define TI_FIELD_TIMEZONE    (1U << 11)
#define TI_FIELD_CALENDAR    (1U << 12)
#define TI_FIELD_ERA         (1U << 13)
#define TI_FIELD_ERA_YEAR    (1U << 14)

typedef struct {
    /* Integer fields */
    int64_t year;
    int month, day;
    int hour, minute, second;
    int millisecond, microsecond, nanosecond;
    int64_t eraYear;
    /* Derived from monthCode */
    int monthFromCode;
    int monthCodeHasL;
    /* Parsed offset in nanoseconds */
    int64_t offsetNanoseconds;
    /* Time zone identifier */
    char time_zone[TI_TIMEZONE_BUF_SIZE];
    /* Era enum (for non-ISO calendars) */
    TIEra era;
    /* Presence and calendar info */
    uint32_t presentMask;
    CalendarType calendar;
} TIPreparedFields;

int tiResolveDateFromFields(JSContext *context, TIPreparedFields *fields, int overflowConstrain,
                                 int *year, int *month, int *day, BOOL requireDay);
int tiResolveCalendarValue(JSContext *context, JSValue calendarV, CalendarType *out);
int tiResolveCalendarFromObject(JSContext *context, JSValueConst object, CalendarType *out);
int tiPrepareCalendarFields(JSContext *context, JSValueConst object,
                                uint32_t fieldMask, uint32_t requiredMask,
                                int partial, TIPreparedFields *out,
                                CalendarType calendar);

/* Helpers to create Temporal objects from prepared fields without JS calls */
JSValue tiCreatePlaindateFromFields(JSContext *context, TIPreparedFields *fields,
                                         int overflowConstrain);
JSValue tiCreateZoneddatetimeFromFields(JSContext *context, TIPreparedFields *fields,
                                             int overflowConstrain, JSValueConst options);



typedef struct TISODateTimeParseResult {
    int hasDate;
    int hasYearmonth;
    int hasMonthday;
    int year, month, day;
    int hasTime;
    int hour, minute, second;
    int millisecond, microsecond, nanosecond;
    int hasUtc;
    int hasTimeZoneOffset;
    int timeZoneOffsetSeconds;
    int timeZoneOffsetNanoseconds;
    int timeZoneOffsetHasSeconds;
    int hasCalendar;
    CalendarType calendar;
    int calendarCritical;
    int hasUnknownCritical;
    int hasTimeZoneAnnotation;
    char timeZoneAnnotation[64];
} TISODateTimeParseResult;

#define TI_PARSE_DEFAULT        0
#define TI_PARSE_PLAIN_TIME     1  /* Reject Z, require time, reject ambiguous date-like strings without T prefix */
#define TI_PARSE_PLAIN_MONTHDAY 2  /* Accept --MM-DD, MM-DD, MMDD; reject time/Z/offset without full date */

int tiParseIsoDatetimeString(JSContext *context, const char *str, TISODateTimeParseResult *out, int flags);

/* Helper for Temporal.prototype.toLocaleString using Intl.DateTimeFormat.
   Falls back to toString_func if Intl is not available. */
JSValue ti_temporal_toLocaleString(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues,
                                    int defaultMode,
                                    JSValue (*toString_func)(JSContext *, JSValueConst, int, JSValueConst *));

#endif /* TEMPORAL_PRIVATE_H */
