/*
 * QuickJS Temporal calendar implementation - private header
 */

#ifndef TEMPORAL_CALENDAR_H
#define TEMPORAL_CALENDAR_H

#include "quickjs.h"
#include "util/cutils.h"

#define TI_TIMEZONE_BUF_SIZE 128

/* Calendar type enum */
typedef enum {
    CAL_UNKNOWN = -1,
    CAL_BUDDHIST = 0,
    CAL_CHINESE,
    CAL_COPTIC,
    CAL_DANGI,
    CAL_ETHIOAA,
    CAL_ETHIOPIC,
    CAL_GREGORY,
    CAL_HEBREW,
    CAL_INDIAN,
    CAL_ISLAMIC_CIVIL,
    CAL_ISLAMIC_TBLA,
    CAL_ISLAMIC_UMALQURA,
    CAL_ISO8601,
    CAL_JAPANESE,
    CAL_PERSIAN,
    CAL_ROC,
    CAL_COUNT,
} CalendarType;

/* Era enum */
typedef enum {
    TI_ERA_UNKNOWN = 0,
    TI_ERA_CE,
    TI_ERA_BCE,
    TI_ERA_BE,
    TI_ERA_AM,
    TI_ERA_AA,
    TI_ERA_SHAKA,
    TI_ERA_AP,
    TI_ERA_AH,
    TI_ERA_BH,
    TI_ERA_ROC,
    TI_ERA_BROC,
    TI_ERA_MEIJI,
    TI_ERA_TAISHO,
    TI_ERA_SHOWA,
    TI_ERA_HEISEI,
    TI_ERA_REIWA,
} TIEra;

/* Calendar names array (order matches CalendarType enum) */
extern const CString tiCalendarNames[];

/* Calendar string <-> enum conversions */
CalendarType tiCalendarStringToEnum(const char *str);
const char *tiCalendarEnumToString(CalendarType cal);
CString tiCalendarName(CalendarType cal);

/* ISO month days table */
extern const int tiIsoMonthDays[];

/* Related Gregorian year for Chinese/Dangi dates */
int tiChineseRelatedYear(CalendarType cal, int isoYear, int isoMonth, int isoDay);

/* Calendar date conversion */
int tiCalendarDateToIso(CalendarType cal, int calendarYear, int calendarMonth, int calendarDay,
                             int *isoYear, int *isoMonth, int *isoDay);
int tiIsoToCalendarDate(CalendarType cal, int isoYear, int isoMonth, int isoDay,
                             int *calendarYear, int *calendarMonth, int *calendarDay);

/* Era functions */
int tiCalendarRequiresEra(CalendarType cal);
void tiCalendarEraAndEraYear(CalendarType cal, int isoYear, int isoMonth, int isoDay,
                                   int calendarYear, TIEra *era, int *eraYear);
TIEra tiStringToEra(const char *era);
const char *tiEraToString(TIEra era);
CString tiEraName(TIEra era);
int tiCalendarValidateMonthCode(CalendarType cal, int monthFromCode, int hasL);
int tiCalendarEraToIsoYear(CalendarType cal, TIEra era, int eraYear, int *isoYear);
int tiCalendarEraToCalendarYear(CalendarType cal, TIEra era, int eraYear, int *calendarYear);
int tiCalendarMonthdayIsoReferenceDate(CalendarType cal, int month, int hasL, int day,
                                             int overflowConstrain, int overflowYear,
                                             int *isoYear, int *isoMonth, int *isoDay);

/* Calendar property functions */
int tiCalendarIsLeapYear(CalendarType cal, int year);
int tiCalendarDaysInYear(CalendarType cal, int year);
int tiCalendarMonthsInYear(CalendarType cal, int year);
int tiCalendarDaysInMonth(CalendarType cal, int year, int month);
int tiCalendarDayOfYear(CalendarType cal, int year, int month, int day);
int tiCalendarMonthCodeToMonth(CalendarType cal, int year, int monthCode, int hasL);
void tiCalendarMonthToMonthCode(CalendarType cal, int year, int month,
                                      int *outMonthCode, int *outHasL);

/* Calendar date arithmetic */
void tiCalendarDateUntil(CalendarType cal, int oneYear, int oneMonth, int oneDay,
                             int twoYear, int twoMonth, int twoDay,
                             int largestUnit,
                             int64_t *outYears, int64_t *outMonths,
                             int64_t *outWeeks, int64_t *outDays);
void tiCalendarDateUntilWithMonthcode(CalendarType cal,
    int oneYear, int oneMonth, int oneDay,
    int oneMc, int oneHasMc, int oneHasL,
    int twoYear, int twoMonth, int twoDay,
    int twoMc, int twoHasMc, int twoHasL,
    int largestUnit,
    int64_t *outYears, int64_t *outMonths,
    int64_t *outWeeks, int64_t *outDays);
/* Calendar balancing helpers */
void plainDateTimeBalanceMonthCalendar(int *year, int *month, CalendarType cal);
void plainDateTimeBalanceDateCalendar(int *year, int *month, int *day, CalendarType cal);

#endif /* TEMPORAL_CALENDAR_H */
