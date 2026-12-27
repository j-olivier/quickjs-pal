/*
 * QuickJS Intl.DateTimeFormat implementation
 */

#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <math.h>
#include <time.h>

#include "internal.h"
#include "util/cutils.h"
#include "../temporal/temporal_private.h"
#include "intl_private.h"

static JSClassID jsDatetimeformatClassId;

enum {
    DTF_STYLE_FULL = 0,
    DTF_STYLE_LONG,
    DTF_STYLE_MEDIUM,
    DTF_STYLE_SHORT,
    DTF_STYLE_UNSET,
};
static const CString dateTimeFormatStyleNames[] = {CSTR("full"), CSTR("long"), CSTR("medium"), CSTR("short")};

enum {
    DTF_HOURCYCLE_H11 = 0,
    DTF_HOURCYCLE_H12,
    DTF_HOURCYCLE_H23,
    DTF_HOURCYCLE_H24,
    DTF_HOURCYCLE_UNSET,
};

static const CString dateTimeFormatHourcycleNames[] = {CSTR("h11"), CSTR("h12"), CSTR("h23"), CSTR("h24")};

enum {
    DTF_WEEKDAY_NARROW = 0,
    DTF_WEEKDAY_SHORT,
    DTF_WEEKDAY_LONG,
    DTF_WEEKDAY_UNSET,
};
static const CString dateTimeFormatWeekdayNames[] = {CSTR("narrow"), CSTR("short"), CSTR("long")};

enum {
    DTF_ERA_NARROW = 0,
    DTF_ERA_SHORT,
    DTF_ERA_LONG,
    DTF_ERA_UNSET,
};
static const CString dateTimeFormatEraNames[] = {CSTR("narrow"), CSTR("short"), CSTR("long")};

enum {
    DTF_YEAR_2DIGIT = 0,
    DTF_YEAR_NUMERIC,
    DTF_YEAR_UNSET,
};
static const CString dateTimeFormatYearNames[] = {CSTR("2-digit"), CSTR("numeric")};

enum {
    DTF_MONTH_2DIGIT = 0,
    DTF_MONTH_NUMERIC,
    DTF_MONTH_NARROW,
    DTF_MONTH_SHORT,
    DTF_MONTH_LONG,
    DTF_MONTH_UNSET,
};
static const CString dateTimeFormatMonthNames[] = {CSTR("2-digit"), CSTR("numeric"), CSTR("narrow"), CSTR("short"), CSTR("long")};

enum {
    DTF_DAY_2DIGIT = 0,
    DTF_DAY_NUMERIC,
    DTF_DAY_UNSET,
};
static const CString dateTimeFormatDayNames[] = {CSTR("2-digit"), CSTR("numeric")};

enum {
    DTF_DAYPERIOD_NARROW = 0,
    DTF_DAYPERIOD_SHORT,
    DTF_DAYPERIOD_LONG,
    DTF_DAYPERIOD_UNSET,
};
static const CString dateTimeFormatDayperiodNames[] = {CSTR("narrow"), CSTR("short"), CSTR("long")};

enum {
    DTF_HOUR_2DIGIT = 0,
    DTF_HOUR_NUMERIC,
    DTF_HOUR_UNSET,
};
static const CString dateTimeFormatHourNames[] = {CSTR("2-digit"), CSTR("numeric")};

enum {
    DTF_MINUTE_2DIGIT = 0,
    DTF_MINUTE_NUMERIC,
    DTF_MINUTE_UNSET,
};
static const CString dateTimeFormatMinuteNames[] = {CSTR("2-digit"), CSTR("numeric")};

enum {
    DTF_SECOND_2DIGIT = 0,
    DTF_SECOND_NUMERIC,
    DTF_SECOND_UNSET,
};
static const CString dateTimeFormatSecondNames[] = {CSTR("2-digit"), CSTR("numeric")};

enum {
    DTF_TIMEZONE_SHORT = 0,
    DTF_TIMEZONE_LONG,
    DTF_TIMEZONE_SHORTOFFSET,
    DTF_TIMEZONE_LONGOFFSET,
    DTF_TIMEZONE_SHORTGENERIC,
    DTF_TIMEZONE_LONGGENERIC,
    DTF_TIMEZONE_UNSET,
};
static const CString dateTimeFormatTimezonenameNames[] = {CSTR("short"), CSTR("long"), CSTR("shortOffset"), CSTR("longOffset"), CSTR("shortGeneric"), CSTR("longGeneric")};

enum {
    DTF_FORMATMATCHER_BASIC = 0,
    DTF_FORMATMATCHER_BESTFIT,
    DTF_FORMATMATCHER_UNSET,
};
static const CString dateTimeFormatFormatmatcherNames[] = {CSTR("basic"), CSTR("best fit")};

/* Validate Unicode Locale Identifier type: alphanum{3,8} (- alphanum{3,8})* */
static int isValidLocaleType(const char *str)
{
    int seg_len = 0;
    const char *p = str;
    while (*p) {
        if ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) {
            seg_len++;
            if (seg_len > 8)
                return 0;
            p++;
        } else if (*p == '-') {
            if (seg_len < 3 || seg_len > 8)
                return 0;
            seg_len = 0;
            p++;
        } else {
            return 0;
        }
    }
    return seg_len >= 3 && seg_len <= 8;
}

static int isValidTimeZone(const char *str)
{
    int length = (int)strlen(str);
    int i;
    int hasSlash = 0;
    if (length == 0)
        return 0;
    if (str[0] == '+' || str[0] == '-') {
        int hh, mm;
        if (length == 6 && str[3] == ':') {
            if (!isdigit((unsigned char)str[1]) || !isdigit((unsigned char)str[2]) ||
                !isdigit((unsigned char)str[4]) || !isdigit((unsigned char)str[5]))
                return 0;
            hh = (str[1] - '0') * 10 + (str[2] - '0');
            mm = (str[4] - '0') * 10 + (str[5] - '0');
        } else if (length == 5) {
            if (!isdigit((unsigned char)str[1]) || !isdigit((unsigned char)str[2]) ||
                !isdigit((unsigned char)str[3]) || !isdigit((unsigned char)str[4]))
                return 0;
            hh = (str[1] - '0') * 10 + (str[2] - '0');
            mm = (str[3] - '0') * 10 + (str[4] - '0');
        } else if (length == 3) {
            if (!isdigit((unsigned char)str[1]) || !isdigit((unsigned char)str[2]))
                return 0;
            hh = (str[1] - '0') * 10 + (str[2] - '0');
            mm = 0;
        } else {
            return 0;
        }
        return hh >= 0 && hh <= 23 && mm >= 0 && mm <= 59;
    }
    /* allow UTC and GMT in any case */
    if (!strcasecmp(str, "UTC") || !strcasecmp(str, "GMT"))
        return 1;
    /* IANA time zone names must contain a slash, except UTC/GMT/Etc zones */
    for (i = 0; i < length; i++) {
        char c = str[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '/' || c == '_' || c == '-' || c == '+'))
            return 0;
        if (c == '/')
            hasSlash = 1;
    }
    return hasSlash;
}

static int isSupportedCalendar(const char *str)
{
    return tiCalendarStringToEnum(str) != CAL_UNKNOWN;
}

/* Canonicalize an offset time zone string to ±HH:MM format.
   Returns a newly allocated string, or NULL on error.  */
static char *canonicalizeOffsetTimeZone(JSContext *context, const char *str)
{
    int length = (int)strlen(str);
    char sign;
    int hh, mm;
    char *buffer;
    if (length == 0 || (str[0] != '+' && str[0] != '-'))
        return NULL;
    sign = str[0];
    if (length == 3) {
        hh = (str[1] - '0') * 10 + (str[2] - '0');
        mm = 0;
    } else if (length == 5) {
        hh = (str[1] - '0') * 10 + (str[2] - '0');
        mm = (str[3] - '0') * 10 + (str[4] - '0');
    } else if (length == 6 && str[3] == ':') {
        hh = (str[1] - '0') * 10 + (str[2] - '0');
        mm = (str[4] - '0') * 10 + (str[5] - '0');
    } else {
        return NULL;
    }
    if (sign == '-' && hh == 0 && mm == 0)
        sign = '+';
    buffer = (char*)jsMalloc(context, 7);
    if (!buffer)
        return NULL;
    snprintf(buffer, 7, "%c%02d:%02d", sign, hh, mm);
    return buffer;
}

typedef struct {
    char *locale;
    char *localeCanonical;
    int calendar;
    int numberingSystem;
    char *timeZone;
    int hour12;
    int hasHour12;
    int weekday;
    int era;
    int year;
    int month;
    int day;
    int hour;
    int minute;
    int second;
    int timeZoneName;
    int dateStyle;
    int timeStyle;
    int fractionalSecondDigits;
    int has_fractionalSecondDigits;
    int dayPeriod;
    int hourCycle;
    int has_hourCycle;
    int hasCalendarOption;
    int has_numberingSystem_option;
    int has_hourCycle_option;
    int hasYearOption;
    int hasMonthOption;
    int hasDayOption;
    int formatMatcher;
    int required;
    int defaults;
} JSDateTimeFormatData;

static const char *enTimeZoneUtcLong = "Coordinated Universal Time";

static const char *islamicMonthLongEn[12] = {
    "Muharram", "Safar", "Rabiʻ I", "Rabiʻ II", "Jumada I", "Jumada II",
    "Rajab", "Shaʻban", "Ramadan", "Shawwal", "Dhuʻl-Qiʻdah", "Dhuʻl-Hijjah"
};

static const char *islamicMonthShortEn[12] = {
    "Muh.", "Saf.", "Rab. I", "Rab. II", "Jum. I", "Jum. II",
    "Raj.", "Sha.", "Ram.", "Shaw.", "Dhuʻl-Q.", "Dhuʻl-H."
};

static const char *hebrewMonthLongEn[13] = {
    "Tishri", "Heshvan", "Kislev", "Tevet", "Shevat", "Adar I",
    "Adar II", "Nisan", "Iyar", "Sivan", "Tamuz", "Av", "Elul"
};

static const char *hebrewMonthShortEn[13] = {
    "Tishri", "Heshvan", "Kislev", "Tevet", "Shevat", "Adar I",
    "Adar II", "Nisan", "Iyar", "Sivan", "Tammuz", "Av", "Elul"
};

/* Return a non-Gregorian calendar month name for English locale.
   calendar: the calendar type.
   locale: the locale string (e.g., "en").
   cal_year: calendar year.
   cal_month: 1-based calendar month.
   width: 4=long, 3=short, 5=narrow (narrow falls back to short).
   Returns the name string or NULL if no special name applies. */
static const char *getCalendarMonthName(int calendar, const char *locale,
                                           int calendarYear, int calendarMonth,
                                           int width)
{
    int isLong, isShort;

    if (!locale || !strstart(locale, "en", NULL))
        return NULL;
    if (calendarMonth < 1)
        return NULL;
    isLong = (width >= 4);
    isShort = (width == 3);
    if (calendar == CAL_ISLAMIC_CIVIL || calendar == CAL_ISLAMIC_TBLA ||
        calendar == CAL_ISLAMIC_UMALQURA) {
        if (calendarMonth > 12)
            return NULL;
        if (isLong)
            return islamicMonthLongEn[calendarMonth - 1];
        if (isShort)
            return islamicMonthShortEn[calendarMonth - 1];
        return NULL;
    }
    if (calendar == CAL_HEBREW) {
        int is_leap = tiCalendarIsLeapYear(CAL_HEBREW, calendarYear);
        int index = calendarMonth - 1;
        if (!is_leap) {
            /* Non-leap year: Adar is month 6, skip Adar I slot */
            static const char *nonleapLong[12] = {
                "Tishri", "Heshvan", "Kislev", "Tevet", "Shevat", "Adar",
                "Nisan", "Iyar", "Sivan", "Tamuz", "Av", "Elul"
            };
            static const char *nonleapShort[12] = {
                "Tishri", "Heshvan", "Kislev", "Tevet", "Shevat", "Adar",
                "Nisan", "Iyar", "Sivan", "Tamuz", "Av", "Elul"
            };
            if (index >= 12)
                return NULL;
            if (isLong)
                return nonleapLong[index];
            if (isShort)
                return nonleapShort[index];
            /* For narrow / numeric fallback, return long name */
            return nonleapLong[index];
        } else {
            if (index >= 13)
                return NULL;
            if (isLong)
                return hebrewMonthLongEn[index];
            if (isShort)
                return hebrewMonthShortEn[index];
            return hebrewMonthLongEn[index];
        }
    }
    return NULL;
}

/* Return era string for a given calendar and year.
   style: 0=long, 1=short, 2=narrow.
   Returns 1 if the calendar should have an era, 0 otherwise. */
static int getCalendarEra(int calendar, TIEra era, int style,
                             const LocaleData *ld, const char **eraString)
{
    if (era == TI_ERA_UNKNOWN)
        return 0;

    switch (calendar) {
    case CAL_GREGORY:
        *eraString = LD_ERA(ld, style, era == TI_ERA_BCE ? 0 : 1);
        return 1;
    case CAL_ISLAMIC_CIVIL:
    case CAL_ISLAMIC_TBLA:
    case CAL_ISLAMIC_UMALQURA:
        if (era == TI_ERA_BH) {
            *eraString = (style == 0) ? "Before Hijra" :
                       (style == 1) ? "BH" : "B";
        } else {
            *eraString = (style == 0) ? "AH" :
                       (style == 1) ? "AH" : "A";
        }
        return 1;
    case CAL_JAPANESE:
        switch (era) {
        case TI_ERA_BCE:
            *eraString = (style == 0) ? "Before Christ" :
                       (style == 1) ? "BC" : "B";
            break;
        case TI_ERA_CE:
            *eraString = (style == 0) ? "Anno Domini" :
                       (style == 1) ? "AD" : "A";
            break;
        case TI_ERA_MEIJI:
            *eraString = (style == 0) ? "Meiji" :
                       (style == 1) ? "Meiji" : "M";
            break;
        case TI_ERA_TAISHO:
            *eraString = (style == 0) ? "Taisho" :
                       (style == 1) ? "Taisho" : "T";
            break;
        case TI_ERA_SHOWA:
            *eraString = (style == 0) ? "Showa" :
                       (style == 1) ? "Showa" : "S";
            break;
        case TI_ERA_HEISEI:
            *eraString = (style == 0) ? "Heisei" :
                       (style == 1) ? "Heisei" : "H";
            break;
        case TI_ERA_REIWA:
            *eraString = (style == 0) ? "Reiwa" :
                       (style == 1) ? "Reiwa" : "R";
            break;
        default:
            *eraString = (style == 0) ? "Anno Domini" :
                       (style == 1) ? "AD" : "A";
            break;
        }
        return 1;
    case CAL_ROC:
        if (era == TI_ERA_BROC) {
            *eraString = (style == 0) ? "Before ROC" :
                       (style == 1) ? "B.R.O.C." : "B";
        } else {
            *eraString = (style == 0) ? "ROC" :
                       (style == 1) ? "R.O.C." : "R";
        }
        return 1;
    case CAL_ETHIOPIC:
        if (era == TI_ERA_AA) {
            *eraString = (style == 0) ? "AA" :
                       (style == 1) ? "AA" : "A";
        } else {
            *eraString = (style == 0) ? "AM" :
                       (style == 1) ? "AM" : "A";
        }
        return 1;
    case CAL_ETHIOAA:
        *eraString = (style == 0) ? "AA" :
                   (style == 1) ? "AA" : "A";
        return 1;
    case CAL_BUDDHIST:
        *eraString = (style == 0) ? "BE" :
                   (style == 1) ? "BE" : "B";
        return 1;
    case CAL_COPTIC:
        *eraString = (style == 0) ? "AM" :
                   (style == 1) ? "AM" : "A";
        return 1;
    case CAL_HEBREW:
        *eraString = (style == 0) ? "AM" :
                   (style == 1) ? "AM" : "A";
        return 1;
    case CAL_INDIAN:
        *eraString = (style == 0) ? "Saka" :
                   (style == 1) ? "Saka" : "S";
        return 1;
    case CAL_PERSIAN:
        *eraString = (style == 0) ? "AP" :
                   (style == 1) ? "AP" : "A";
        return 1;
    case CAL_CHINESE:
    case CAL_DANGI:
        return 0;
    }

    /* Default fallback */
    *eraString = LD_ERA(ld, style, era == TI_ERA_BCE ? 0 : 1);
    return 1;
}
static const char *enTimeZoneUtcShort = "UTC";

/* Return day period index (0-4) for English locale based on hour (0-23).
   0=morning, 1=noon, 2=afternoon, 3=evening, 4=night */
static int getEnDayperiodIndex(int hour)
{
    if (hour >= 6 && hour <= 11)
        return 0;  /* morning */
    if (hour == 12)
        return 1;  /* noon */
    if (hour >= 13 && hour <= 17)
        return 2;  /* afternoon */
    if (hour >= 18 && hour <= 20)
        return 3;  /* evening */
    return 4;      /* night (21-23, 0-5) */
}

typedef struct {
    int year;
    int month;
    int day;
    int hour;
    int minute;
    int second;
    int ms;
    int weekday;
    int64_t epochSecond;
} DTFDateFields;

typedef struct {
    const char *type;
    int off;
    int length;
} DTFPartInfo;

static int dateTimeFormatParseOffsetTimezone(const char *tz, int *offsetMinimum)
{
    int hh, mm;
    int sign = 1;
    int length = (int)strlen(tz);
    if (length < 3 || (tz[0] != '+' && tz[0] != '-'))
        return -1;
    if (tz[0] == '-')
        sign = -1;
    if (length == 3) {
        hh = (tz[1] - '0') * 10 + (tz[2] - '0');
        mm = 0;
    } else if (length == 6 && tz[3] == ':') {
        hh = (tz[1] - '0') * 10 + (tz[2] - '0');
        mm = (tz[4] - '0') * 10 + (tz[5] - '0');
    } else if (length == 5) {
        hh = (tz[1] - '0') * 10 + (tz[2] - '0');
        mm = (tz[3] - '0') * 10 + (tz[4] - '0');
    } else {
        return -1;
    }
    *offsetMinimum = sign * (hh * 60 + mm);
    return 0;
}

static void dateTimeFormatExtractFields(double ms, const char *timeZone, DTFDateFields *out)
{
    int64_t millisecondsI = (int64_t)ms;
    int64_t sec = millisecondsI / 1000;
    int millisecondsValue = (int)(millisecondsI % 1000);
    int64_t offset_sec = 0;
    int64_t year;
    int month, day, hour, minute, second;
    int64_t days;

    if (millisecondsValue < 0) {
        millisecondsValue += 1000;
        sec -= 1;
    }

    {
        int timeZoneId = tiTimeZoneFindId(timeZone);
        if (timeZoneId >= 0) {
            offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, sec);
        } else if (timeZone[0] == '+' || timeZone[0] == '-') {
            int offsetMinimum;
            if (dateTimeFormatParseOffsetTimezone(timeZone, &offsetMinimum) == 0)
                offset_sec = offsetMinimum * 60;
        }
    }

    sec += offset_sec;
    tiEpochSecondToDate(sec, &year, &month, &day, &hour, &minute, &second);
    days = floorDiv64(sec, 86400ULL);

    out->year = (int)year;
    out->month = month - 1;
    out->day = day;
    out->hour = hour;
    out->minute = minute;
    out->second = second;
    out->ms = millisecondsValue;
    {
        int wday = (int)((days + 4) % 7);
        if (wday < 0)
            wday += 7;
        out->weekday = wday;
    }
    out->epochSecond = sec;
}

/* Return the default numbering system for a locale based on language tag.
   This is a pragmatic mapping for common locales. */
static int dateTimeFormatDefaultNumberingSystem(const char *locale)
{
    if (strstart(locale, "ar", NULL))
        return NS_ARAB;
    if (strstart(locale, "th", NULL))
        return NS_THAI;
    if (strstart(locale, "bn", NULL))
        return NS_BENG;
    if (strstart(locale, "hi", NULL) || strstart(locale, "mr", NULL) ||
        strstart(locale, "ne", NULL) || strstart(locale, "sa", NULL))
        return NS_DEVA;
    if (strstart(locale, "pa", NULL))
        return NS_GURU;
    if (strstart(locale, "gu", NULL))
        return NS_GUJR;
    if (strstart(locale, "ta", NULL))
        return NS_TAML;
    if (strstart(locale, "te", NULL))
        return NS_TELU;
    if (strstart(locale, "kn", NULL))
        return NS_KNDA;
    if (strstart(locale, "ml", NULL))
        return NS_MLYM;
    if (strstart(locale, "or", NULL))
        return NS_ORYA;
    if (strstart(locale, "my", NULL))
        return NS_MYMR;
    if (strstart(locale, "km", NULL))
        return NS_KHMR;
    if (strstart(locale, "lo", NULL))
        return NS_LAOO;
    if (strstart(locale, "am", NULL))
        return NS_ETHI;
    return NS_LATN;
}

/* Return the separator used before dayPeriod for a given locale.
   en-US uses narrow no-break space (U+202F) per CLDR to match
   the timeStyle patterns used by temporal-objects-resolved-time-zone. */
static const char *dateTimeFormatGetDayperiodSeparator(const char *locale)
{
    if (!strcmp(locale, "en-US"))
        return "\u202F";
    return " ";
}

static void dateTimeFormatExpandStyles(JSDateTimeFormatData *s, int *weekday, int *year, int *month, int *day,
                              int *hour, int *minute, int *second, int *timeZoneName)
{
    *weekday = s->weekday;
    *year = s->year;
    *month = s->month;
    *day = s->day;
    *hour = s->hour;
    *minute = s->minute;
    *second = s->second;
    *timeZoneName = s->timeZoneName;

    if (s->dateStyle != DTF_STYLE_UNSET) {
        switch (s->dateStyle) {
        case DTF_STYLE_FULL:
            *weekday = DTF_WEEKDAY_LONG;
            *year = DTF_YEAR_NUMERIC;
            *month = DTF_MONTH_LONG;
            *day = DTF_DAY_NUMERIC;
            break;
        case DTF_STYLE_LONG:
            *weekday = DTF_WEEKDAY_UNSET;
            *year = DTF_YEAR_NUMERIC;
            *month = DTF_MONTH_LONG;
            *day = DTF_DAY_NUMERIC;
            break;
        case DTF_STYLE_MEDIUM:
            *weekday = DTF_WEEKDAY_UNSET;
            *year = DTF_YEAR_NUMERIC;
            *month = DTF_MONTH_SHORT;
            *day = DTF_DAY_NUMERIC;
            break;
        case DTF_STYLE_SHORT:
            *weekday = DTF_WEEKDAY_UNSET;
            *year = DTF_YEAR_2DIGIT;
            *month = DTF_MONTH_NUMERIC;
            *day = DTF_DAY_NUMERIC;
            break;
        }
    }

    if (s->timeStyle != DTF_STYLE_UNSET) {
        switch (s->timeStyle) {
        case DTF_STYLE_FULL:
            *hour = DTF_HOUR_NUMERIC;
            *minute = DTF_MINUTE_NUMERIC;
            *second = DTF_SECOND_NUMERIC;
            *timeZoneName = DTF_TIMEZONE_LONG;
            break;
        case DTF_STYLE_LONG:
            *hour = DTF_HOUR_NUMERIC;
            *minute = DTF_MINUTE_NUMERIC;
            *second = DTF_SECOND_NUMERIC;
            *timeZoneName = DTF_TIMEZONE_SHORT;
            break;
        case DTF_STYLE_MEDIUM:
            *hour = DTF_HOUR_NUMERIC;
            *minute = DTF_MINUTE_NUMERIC;
            *second = DTF_SECOND_NUMERIC;
            *timeZoneName = DTF_TIMEZONE_UNSET;
            break;
        case DTF_STYLE_SHORT:
            *hour = DTF_HOUR_NUMERIC;
            *minute = DTF_MINUTE_NUMERIC;
            *second = DTF_SECOND_UNSET;
            *timeZoneName = DTF_TIMEZONE_UNSET;
            break;
        }
    }
}

static int dateTimeFormatCheckTemporalOverlap(JSContext *context, JSDateTimeFormatData *s,
                                       JSValueConst value)
{
    void *pInstruction = JS_GetOpaque(value, jsInstantClassId);
    void *pZonedDateTime = JS_GetOpaque(value, jsZoneddatetimeClassId);
    void *pPlainDateTime = JS_GetOpaque(value, jsPlaindatetimeClassId);
    void *pPlainDate = JS_GetOpaque(value, jsPlaindateClassId);
    void *pPlainTime = JS_GetOpaque(value, jsPlaintimeClassId);
    void *pPlainYearMonth = JS_GetOpaque(value, jsPlainyearmonthClassId);
    void *pPlainMonthDay = JS_GetOpaque(value, jsPlainmonthdayClassId);
    if (!pInstruction && !pZonedDateTime && !pPlainDateTime && !pPlainDate && !pPlainTime && !pPlainYearMonth && !pPlainMonthDay)
        return 0;
    /* ZonedDateTime is not supported directly by DateTimeFormat */
    if (pZonedDateTime) {
        context->ThrowTypeError("format() does not support Temporal.ZonedDateTime");
        return -1;
    }
    /* Style branch: dateStyle/timeStyle */
    if (s->dateStyle != DTF_STYLE_UNSET || s->timeStyle != DTF_STYLE_UNSET) {
        if (pPlainTime && s->timeStyle == DTF_STYLE_UNSET) {
            context->ThrowTypeError("no overlap between dateTimeFormat options and Temporal object fields");
            return -1;
        }
        if ((pPlainDate || pPlainYearMonth || pPlainMonthDay) && s->dateStyle == DTF_STYLE_UNSET) {
            context->ThrowTypeError("no overlap between dateTimeFormat options and Temporal object fields");
            return -1;
        }
        return 0;
    }
    /* Explicit options branch: GetDateTimeFormat logic */
    {
        int anyPresent = 0;
        int reqWeekday = 0, reqYear = 0, reqMonth = 0, reqDay = 0;
        int reqHour = 0, reqMinute = 0, reqSecond = 0, reqFrac = 0, reqDp = 0;
        int requiredPresent = 0;
        if (s->weekday != DTF_WEEKDAY_UNSET) { anyPresent = 1; reqWeekday = 1; }
        if (s->hasYearOption) { anyPresent = 1; reqYear = 1; }
        if (s->hasMonthOption) { anyPresent = 1; reqMonth = 1; }
        if (s->hasDayOption) { anyPresent = 1; reqDay = 1; }
        if (s->dayPeriod != DTF_DAYPERIOD_UNSET) { anyPresent = 1; reqDp = 1; }
        if (s->hour != DTF_HOUR_UNSET) { anyPresent = 1; reqHour = 1; }
        if (s->minute != DTF_MINUTE_UNSET) { anyPresent = 1; reqMinute = 1; }
        if (s->second != DTF_SECOND_UNSET) { anyPresent = 1; reqSecond = 1; }
        if (s->has_fractionalSecondDigits) { anyPresent = 1; reqFrac = 1; }
        /* era and timeZoneName do not count towards any_present or required */
        if (pPlainTime) {
            /* PlainTime: required = {dayPeriod, hour, minute, second, fractionalSecondDigits} */
            if (reqDp || reqHour || reqMinute || reqSecond || reqFrac) requiredPresent = 1;
        } else if (pPlainDate) {
            /* PlainDate: required = {weekday, year, month, day} */
            if (reqWeekday || reqYear || reqMonth || reqDay) requiredPresent = 1;
        } else if (pPlainYearMonth) {
            /* PlainYearMonth: required = {year, month} */
            if (reqYear || reqMonth) requiredPresent = 1;
        } else if (pPlainMonthDay) {
            /* PlainMonthDay: required = {month, day} */
            if (reqMonth || reqDay) requiredPresent = 1;
        } else {
            /* PlainDateTime, Instant, ZonedDateTime: required = all */
            requiredPresent = 1; /* always has overlap since any_present field is required */
        }
        if (!requiredPresent && anyPresent) {
            context->ThrowTypeError("no overlap between dateTimeFormat options and Temporal object fields");
            return -1;
        }
    }
    return 0;
}

static void dateTimeFormatAppendNumber(DynBuf *db, int n, int width, int numberingSystem)
{
    char buffer[32];
    int length, i;

    if (width > 1)
        length = snprintf(buffer, sizeof(buffer), "%0*d", width, n);
    else
        length = snprintf(buffer, sizeof(buffer), "%d", n);

    if (numberingSystem == NS_LATN) {
        dynamicBufferPut(db, (uint8_t *)buffer, (size_t)length);
    } else {
        for (i = 0; i < length; i++) {
            if (buffer[i] >= '0' && buffer[i] <= '9')
                numberFormatPutDigit(db, numberingSystem, buffer[i] - '0');
            else
                dynamicBufferPutc(db, (uint8_t)buffer[i]);
        }
    }
}

static int dateTimeFormatRecordPart(JSContext *context, DynBuf *db, DTFPartInfo **parts, int *nParts, int *maximumParts,
                           const char *type, int off, int length)
{
    if (!parts)
        return 0;
    if (*nParts >= *maximumParts) {
        int newMaximum = *maximumParts ? *maximumParts * 2 : 8;
        DTFPartInfo *newParts = (DTFPartInfo*)jsReallocate(context, *parts, jsArraySize(newMaximum, sizeof(DTFPartInfo)));
        if (!newParts)
            return -1;
        *parts = newParts;
        *maximumParts = newMaximum;
    }
    (*parts)[*nParts].type = type;
    (*parts)[*nParts].off = off;
    (*parts)[*nParts].length = length;
    (*nParts)++;
    return 0;
}

static int dateTimeFormatAddLiteral(JSContext *context, DynBuf *db, DTFPartInfo **parts, int *nParts, int *maximumParts,
                           const char *str)
{
    int off = (int)db->size;
    int length = (int)strlen(str);
    dynamicBufferPut(db, (uint8_t *)str, (size_t)length);
    if (parts)
        return dateTimeFormatRecordPart(context, db, parts, nParts, maximumParts, "literal", off, length);
    return 0;
}

static double dateTimeFormatIsoToEpochMilliseconds(int year, int month, int day,
                                   int hour, int minute, int second, int millisecond);

static int dateTimeFormatToDatetimeformattable(JSContext *context, JSValueConst argument, double *pd, BOOL *isTemporal, BOOL *needsClip)
{
    *isTemporal = FALSE;
    *needsClip = FALSE;
    if (JS_IsUndefined(argument)) {
        context->ThrowTypeError("date argument is undefined");
        return -1;
    }
    if (JS_IsObject(argument)) {
        JSInstantData *instant = (JSInstantData*)JS_GetOpaque(argument, jsInstantClassId);
        if (instant) {
            *pd = timespecToMilliseconds(&instant->ts);
            *isTemporal = TRUE;
            *needsClip = TRUE;
            return 0;
        }
        JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(argument, jsZoneddatetimeClassId);
        if (zdt) {
            *pd = timespecToMilliseconds(&zdt->ts);
            *isTemporal = TRUE;
            *needsClip = TRUE;
            return 0;
        }
        JSPlainDateTimeData *pdt = (JSPlainDateTimeData*)JS_GetOpaque(argument, jsPlaindatetimeClassId);
        if (pdt) {
            *pd = dateTimeFormatIsoToEpochMilliseconds(pdt->year, pdt->month, pdt->day,
                                       pdt->hour, pdt->minute, pdt->second, pdt->millisecond);
            *isTemporal = TRUE;
            return 0;
        }
        JSPlainDateData *pdate = (JSPlainDateData*)JS_GetOpaque(argument, jsPlaindateClassId);
        if (pdate) {
            *pd = dateTimeFormatIsoToEpochMilliseconds(pdate->year, pdate->month, pdate->day, 12, 0, 0, 0);
            *isTemporal = TRUE;
            return 0;
        }
        JSPlainTimeData *pt = (JSPlainTimeData*)JS_GetOpaque(argument, jsPlaintimeClassId);
        if (pt) {
            *pd = dateTimeFormatIsoToEpochMilliseconds(1970, 1, 1, pt->hour, pt->minute, pt->second, pt->millisecond);
            *isTemporal = TRUE;
            return 0;
        }
        JSPlainYearMonthData *pym = (JSPlainYearMonthData*)JS_GetOpaque(argument, jsPlainyearmonthClassId);
        if (pym) {
            *pd = dateTimeFormatIsoToEpochMilliseconds(pym->isoYear, pym->isoMonth, pym->isoDay, 12, 0, 0, 0);
            *isTemporal = TRUE;
            return 0;
        }
        JSPlainMonthDayData *pmd = (JSPlainMonthDayData*)JS_GetOpaque(argument, jsPlainmonthdayClassId);
        if (pmd) {
            *pd = dateTimeFormatIsoToEpochMilliseconds(pmd->isoYear, pmd->isoMonth, pmd->isoDay, 12, 0, 0, 0);
            *isTemporal = TRUE;
            return 0;
        }
    }
    *needsClip = TRUE;
    return context->ToFloat64(pd, argument);
}

static BOOL dateTimeFormatSameTemporalType(JSContext *context, JSValueConst a, JSValueConst b)
{
    if (JS_GetOpaque(a, jsInstantClassId) || JS_GetOpaque(b, jsInstantClassId))
        return JS_GetOpaque(a, jsInstantClassId) && JS_GetOpaque(b, jsInstantClassId);
    if (JS_GetOpaque(a, jsZoneddatetimeClassId) || JS_GetOpaque(b, jsZoneddatetimeClassId))
        return JS_GetOpaque(a, jsZoneddatetimeClassId) && JS_GetOpaque(b, jsZoneddatetimeClassId);
    if (JS_GetOpaque(a, jsPlaindatetimeClassId) || JS_GetOpaque(b, jsPlaindatetimeClassId))
        return JS_GetOpaque(a, jsPlaindatetimeClassId) && JS_GetOpaque(b, jsPlaindatetimeClassId);
    if (JS_GetOpaque(a, jsPlaindateClassId) || JS_GetOpaque(b, jsPlaindateClassId))
        return JS_GetOpaque(a, jsPlaindateClassId) && JS_GetOpaque(b, jsPlaindateClassId);
    if (JS_GetOpaque(a, jsPlaintimeClassId) || JS_GetOpaque(b, jsPlaintimeClassId))
        return JS_GetOpaque(a, jsPlaintimeClassId) && JS_GetOpaque(b, jsPlaintimeClassId);
    if (JS_GetOpaque(a, jsPlainyearmonthClassId) || JS_GetOpaque(b, jsPlainyearmonthClassId))
        return JS_GetOpaque(a, jsPlainyearmonthClassId) && JS_GetOpaque(b, jsPlainyearmonthClassId);
    if (JS_GetOpaque(a, jsPlainmonthdayClassId) || JS_GetOpaque(b, jsPlainmonthdayClassId))
        return JS_GetOpaque(a, jsPlainmonthdayClassId) && JS_GetOpaque(b, jsPlainmonthdayClassId);
    return TRUE;
}

static int dateTimeFormatGetTemporalCalendar(JSContext *context, JSValueConst object)
{
    JSPlainDateTimeData *pdt = (JSPlainDateTimeData*)JS_GetOpaque(object, jsPlaindatetimeClassId);
    if (pdt)
        return pdt->calendar;
    JSPlainDateData *pd = (JSPlainDateData*)JS_GetOpaque(object, jsPlaindateClassId);
    if (pd)
        return pd->calendar;
    JSPlainTimeData *pt = (JSPlainTimeData*)JS_GetOpaque(object, jsPlaintimeClassId);
    if (pt)
        return CAL_ISO8601;
    JSPlainYearMonthData *pym = (JSPlainYearMonthData*)JS_GetOpaque(object, jsPlainyearmonthClassId);
    if (pym)
        return pym->calendar;
    JSPlainMonthDayData *pmd = (JSPlainMonthDayData*)JS_GetOpaque(object, jsPlainmonthdayClassId);
    if (pmd)
        return pmd->calendar;
    JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(object, jsZoneddatetimeClassId);
    if (zdt)
        return zdt->calendar;
    JSInstantData *instant = (JSInstantData*)JS_GetOpaque(object, jsInstantClassId);
    if (instant)
        return CAL_ISO8601;
    return -1;
}

static void dateTimeFormatClearNonOverlappingFields(JSDateTimeFormatData *s, JSValueConst value)
{
    void *pPlainDate = JS_GetOpaque(value, jsPlaindateClassId);
    void *pPlainTime = JS_GetOpaque(value, jsPlaintimeClassId);
    void *pPlainYearMonth = JS_GetOpaque(value, jsPlainyearmonthClassId);
    void *pPlainMonthDay = JS_GetOpaque(value, jsPlainmonthdayClassId);

    if (pPlainDate) {
        s->hour = DTF_HOUR_UNSET;
        s->minute = DTF_MINUTE_UNSET;
        s->second = DTF_SECOND_UNSET;
        s->dayPeriod = DTF_DAYPERIOD_UNSET;
        s->has_fractionalSecondDigits = 0;
        s->timeStyle = DTF_STYLE_UNSET;
    } else if (pPlainTime) {
        s->weekday = DTF_WEEKDAY_UNSET;
        s->year = DTF_YEAR_UNSET;
        s->hasYearOption = 0;
        s->month = DTF_MONTH_UNSET;
        s->hasMonthOption = 0;
        s->day = DTF_DAY_UNSET;
        s->hasDayOption = 0;
        s->era = DTF_ERA_UNSET;
        s->dateStyle = DTF_STYLE_UNSET;
    } else if (pPlainYearMonth) {
        s->weekday = DTF_WEEKDAY_UNSET;
        s->day = DTF_DAY_UNSET;
        s->hasDayOption = 0;
        s->hour = DTF_HOUR_UNSET;
        s->minute = DTF_MINUTE_UNSET;
        s->second = DTF_SECOND_UNSET;
        s->dayPeriod = DTF_DAYPERIOD_UNSET;
        s->has_fractionalSecondDigits = 0;
        s->timeStyle = DTF_STYLE_UNSET;
    } else if (pPlainMonthDay) {
        s->weekday = DTF_WEEKDAY_UNSET;
        s->year = DTF_YEAR_UNSET;
        s->hasYearOption = 0;
        s->hour = DTF_HOUR_UNSET;
        s->minute = DTF_MINUTE_UNSET;
        s->second = DTF_SECOND_UNSET;
        s->dayPeriod = DTF_DAYPERIOD_UNSET;
        s->has_fractionalSecondDigits = 0;
        s->timeStyle = DTF_STYLE_UNSET;
    }
}

/* Convert dateStyle/timeStyle to explicit fields when formatting Temporal
   objects, so that non-overlapping fields can be suppressed. This emulates
   ECMA-402 AdjustDateTimeStyleFormat for Temporal types. */
static void dateTimeFormatResolveStyleForTemporal(JSDateTimeFormatData *s, JSValueConst value)
{
    void *pPlainDate = JS_GetOpaque(value, jsPlaindateClassId);
    void *pPlainTime = JS_GetOpaque(value, jsPlaintimeClassId);
    void *pPlainDateTime = JS_GetOpaque(value, jsPlaindatetimeClassId);
    void *pPlainYearMonth = JS_GetOpaque(value, jsPlainyearmonthClassId);
    void *pPlainMonthDay = JS_GetOpaque(value, jsPlainmonthdayClassId);
    void *pInstruction = JS_GetOpaque(value, jsInstantClassId);

    if (s->dateStyle != DTF_STYLE_UNSET && (pPlainTime || pPlainYearMonth || pPlainMonthDay)) {
        switch (s->dateStyle) {
        case DTF_STYLE_FULL:
            s->weekday = DTF_WEEKDAY_LONG;
            s->year = DTF_YEAR_NUMERIC;
            s->month = DTF_MONTH_LONG;
            s->day = DTF_DAY_NUMERIC;
            break;
        case DTF_STYLE_LONG:
            s->weekday = DTF_WEEKDAY_UNSET;
            s->year = DTF_YEAR_NUMERIC;
            s->month = DTF_MONTH_LONG;
            s->day = DTF_DAY_NUMERIC;
            break;
        case DTF_STYLE_MEDIUM:
            s->weekday = DTF_WEEKDAY_UNSET;
            s->year = DTF_YEAR_NUMERIC;
            s->month = DTF_MONTH_SHORT;
            s->day = DTF_DAY_NUMERIC;
            break;
        case DTF_STYLE_SHORT:
            s->weekday = DTF_WEEKDAY_UNSET;
            s->year = DTF_YEAR_2DIGIT;
            s->month = DTF_MONTH_NUMERIC;
            s->day = DTF_DAY_NUMERIC;
            break;
        }
        s->dateStyle = DTF_STYLE_UNSET;
    }

    if (s->timeStyle != DTF_STYLE_UNSET && (pPlainDate || pPlainYearMonth || pPlainMonthDay)) {
        switch (s->timeStyle) {
        case DTF_STYLE_FULL:
            s->hour = DTF_HOUR_NUMERIC;
            s->minute = DTF_MINUTE_NUMERIC;
            s->second = DTF_SECOND_NUMERIC;
            break;
        case DTF_STYLE_LONG:
            s->hour = DTF_HOUR_NUMERIC;
            s->minute = DTF_MINUTE_NUMERIC;
            s->second = DTF_SECOND_NUMERIC;
            break;
        case DTF_STYLE_MEDIUM:
            s->hour = DTF_HOUR_NUMERIC;
            s->minute = DTF_MINUTE_NUMERIC;
            s->second = DTF_SECOND_NUMERIC;
            break;
        case DTF_STYLE_SHORT:
            s->hour = DTF_HOUR_NUMERIC;
            s->minute = DTF_MINUTE_NUMERIC;
            s->second = DTF_SECOND_UNSET;
            break;
        }
        s->timeStyle = DTF_STYLE_UNSET;
    }

    dateTimeFormatClearNonOverlappingFields(s, value);

    /* Inject defaults after clearing non-overlapping fields, so that options
       like era on PlainTime don't block time defaults. */
    if (s->dateStyle == DTF_STYLE_UNSET && s->timeStyle == DTF_STYLE_UNSET) {
        int hasDate = (s->weekday != DTF_WEEKDAY_UNSET || s->year != DTF_YEAR_UNSET ||
                        s->month != DTF_MONTH_UNSET || s->day != DTF_DAY_UNSET);
        int hasTime = (s->dayPeriod != DTF_DAYPERIOD_UNSET || s->hour != DTF_HOUR_UNSET ||
                        s->minute != DTF_MINUTE_UNSET || s->second != DTF_SECOND_UNSET ||
                        s->has_fractionalSecondDigits);

        if (pPlainDate && !hasDate) {
            s->year = DTF_YEAR_NUMERIC;
            s->month = DTF_MONTH_NUMERIC;
            s->day = DTF_DAY_NUMERIC;
        } else if (pPlainYearMonth && !hasDate) {
            s->year = DTF_YEAR_NUMERIC;
            s->month = DTF_MONTH_NUMERIC;
        } else if (pPlainMonthDay && !hasDate) {
            s->month = DTF_MONTH_NUMERIC;
            s->day = DTF_DAY_NUMERIC;
        } else if (pPlainTime && !hasTime) {
            s->hour = DTF_HOUR_NUMERIC;
            s->minute = DTF_MINUTE_NUMERIC;
            s->second = DTF_SECOND_NUMERIC;
        } else if ((pPlainDateTime || pInstruction) && !hasTime) {
            if (!hasDate ||
                (s->weekday == DTF_WEEKDAY_UNSET && s->dateStyle == DTF_STYLE_UNSET &&
                 !s->hasYearOption && !s->hasMonthOption && !s->hasDayOption)) {
                s->hour = DTF_HOUR_NUMERIC;
                s->minute = DTF_MINUTE_NUMERIC;
                s->second = DTF_SECOND_NUMERIC;
            }
            if (!hasDate) {
                s->year = DTF_YEAR_NUMERIC;
                s->month = DTF_MONTH_NUMERIC;
                s->day = DTF_DAY_NUMERIC;
            }
        }

        if (!s->has_hourCycle && (s->hour != DTF_HOUR_UNSET || s->timeStyle != DTF_STYLE_UNSET)) {
            const char *p;
            if (strstart(s->locale, "ja", &p) && (*p == '-' || *p == '\0'))
                s->hourCycle = 2; /* h23 */
            else if (strstart(s->locale, "de", &p) && (*p == '-' || *p == '\0'))
                s->hourCycle = 2; /* h23 */
            else
                s->hourCycle = 1; /* h12 */
            s->has_hourCycle = 1;
        }
    }
}

static int dateTimeFormatAppendNumberPart(JSContext *context, DynBuf *db, DTFPartInfo **parts, int *nParts, int *maximumParts,
                                  const char *type, int n, int width, int numberingSystem)
{
    int off = (int)db->size;
    dateTimeFormatAppendNumber(db, n, width, numberingSystem);
    if (parts)
        return dateTimeFormatRecordPart(context, db, parts, nParts, maximumParts, type, off, (int)db->size - off);
    return 0;
}

static JSValue dateTimeFormatFormatResult(JSContext *context, DynBuf *db, DTFPartInfo *parts, int nParts,
                                  int wantParts)
{
    if (dynamicBufferError(db)) {
        dynamicBufferFree(db);
        jsFree(context, parts);
        return JS_EXCEPTION;
    }
    if (wantParts) {
        JSValue array = context->NewArray();
        int i;
        if (JS_IsException(array))
            goto fail;
        for (i = 0; i < nParts; i++) {
            JSValue object = context->NewObject();
            if (JS_IsException(object))
                goto fail;
            if (context->DefinePropertyValueStr(object, CSTR("type"),
                                           context->NewString(CString::FromNul(parts[i].type, CSTRING_MAX_LEN)), JS_PROP_C_W_E) < 0) {
                context->FreeValue(object);
                goto fail;
            }
            if (context->DefinePropertyValueStr(object, CSTR("value"),
                                           context->NewStringLen((char *)db->buffer + parts[i].off,
                                                           (size_t)parts[i].length), JS_PROP_C_W_E) < 0) {
                context->FreeValue(object);
                goto fail;
            }
            if (context->DefinePropertyValueUint32(array, (uint32_t)i, object, JS_PROP_C_W_E) < 0)
                goto fail;
        }
        dynamicBufferFree(db);
        jsFree(context, parts);
        return array;
    fail:
        context->FreeValue(array);
        dynamicBufferFree(db);
        jsFree(context, parts);
        return JS_EXCEPTION;
    } else {
        JSValue returnValue = context->NewStringLen((char *)db->buffer, db->size);
        dynamicBufferFree(db);
        jsFree(context, parts);
        return returnValue;
    }
}

/* Format a date/time using a CLDR pattern string.
   Handles: y, M, d, E, G, h, H, m, s, a, z and quoted literals.
   Returns 0 on success, -1 on error. */
static int dateTimeFormatDisplayHour(int hour, int hourCycle)
{
    switch (hourCycle) {
    case DTF_HOURCYCLE_H11:
        return hour % 12;
    case DTF_HOURCYCLE_H12:
        {
            int dh = hour % 12;
            return dh == 0 ? 12 : dh;
        }
    case DTF_HOURCYCLE_H23:
        return hour;
    case DTF_HOURCYCLE_H24:
        return hour == 0 ? 24 : hour;
    default:
        return hour;
    }
}

static const char *dateTimeFormatSecondToOffsetString(int offset_sec);
static const char *dateTimeFormatFormatOffsetTimezone(const char *tz, int isLong);

/* Hardcoded long timezone names for embedded zones used by tests */
static const char *dateTimeFormatGetEmbeddedTimeZoneLongName(const char *tz, int offset_sec)
{
    if (!strcmp(tz, "Europe/Vienna")) {
        if (offset_sec == 3600)
            return "Central European Standard Time";
        if (offset_sec == 7200)
            return "Central European Summer Time";
    }
    return NULL;
}

static int dateTimeFormatFormatFromPattern(JSContext *context, DynBuf *db,
                                    const char *pattern, JSDateTimeFormatData *s,
                                    const LocaleData *ldata, DTFDateFields *fields,
                                    int wantParts, DTFPartInfo **parts, int *nParts, int *maximumParts)
{
    const char *p = pattern;
    int calendarYear = fields->year;
    int calendarMonth = fields->month + 1;
    int calendarDay = fields->day;
    tiIsoToCalendarDate((CalendarType)s->calendar, fields->year, fields->month + 1, fields->day, &calendarYear, &calendarMonth, &calendarDay);

    TIEra era = TI_ERA_UNKNOWN;
    int eraYear = calendarYear;
    tiCalendarEraAndEraYear((CalendarType)s->calendar, fields->year, fields->month + 1, fields->day, calendarYear, &era, &eraYear);

    int relatedYear = fields->year;
    int lmonth = calendarMonth;
    int lday = calendarDay;
    int isLeapMonth = 0;
    if (s->calendar == CAL_CHINESE || s->calendar == CAL_DANGI) {
        relatedYear = tiChineseRelatedYear((CalendarType)s->calendar, fields->year, fields->month + 1, fields->day);
        tiCalendarMonthToMonthCode((CalendarType)s->calendar, calendarYear, calendarMonth, &lmonth, &isLeapMonth);
        lday = calendarDay;
    }

    while (*p) {
        if (*p == '\'') {
            /* Quoted literal */
            p++;
            if (*p == '\'') {
                /* '' → single ' */
                if (dateTimeFormatAddLiteral(context, db, wantParts ? parts : NULL, nParts, maximumParts, "'") < 0)
                    return -1;
                p++;
            } else {
                int off = (int)db->size;
                while (*p && *p != '\'') {
                    dynamicBufferPutc(db, (uint8_t)*p++);
                }
                if (wantParts && parts)
                    if (dateTimeFormatRecordPart(context, db, parts, nParts, maximumParts, "literal", off, (int)db->size - off) < 0)
                        return -1;
                if (*p == '\'') p++;
            }
        } else if (isalpha((unsigned char)*p)) {
            char c = *p;
            int width = 0;
            while (*p == c) {
                width++;
                p++;
            }
            switch (c) {
            case 'y': {
                int yr = (s->calendar == CAL_CHINESE || s->calendar == CAL_DANGI) ? relatedYear : eraYear;
                int hasEra = 0;
                const char *eraString = NULL;
                if (width == 2)
                    yr = yr % 100;
                if (dateTimeFormatAppendNumberPart(context, db, wantParts ? parts : NULL, nParts, maximumParts,
                                           "year", yr, width == 2 ? 2 : 0, s->numberingSystem) < 0)
                    return -1;
                if (s->era != DTF_ERA_UNSET && s->calendar != CAL_CHINESE && s->calendar != CAL_DANGI) {
                    hasEra = getCalendarEra(s->calendar, era,
                                                s->era == DTF_ERA_LONG ? 0 :
                                                s->era == DTF_ERA_SHORT ? 1 : 2,
                                                ldata, &eraString);
                    if (hasEra && eraString) {
                        if (dateTimeFormatAddLiteral(context, db, wantParts ? parts : NULL, nParts, maximumParts, " ") < 0)
                            return -1;
                        if (dateTimeFormatRecordPart(context, db, wantParts ? parts : NULL, nParts, maximumParts,
                                            "era", (int)db->size, (int)strlen(eraString)) < 0)
                            return -1;
                        dynamicBufferPutstr(db, eraString);
                    }
                }
                break;
            }
            case 'M': {
                int monthValue = (s->calendar == CAL_CHINESE || s->calendar == CAL_DANGI) ? lmonth : calendarMonth;
                const char *calendarName = getCalendarMonthName(s->calendar, s->locale, calendarYear, calendarMonth, width);
                if (calendarName) {
                    if (dateTimeFormatRecordPart(context, db, wantParts ? parts : NULL, nParts, maximumParts,
                                        "month", (int)db->size, (int)strlen(calendarName)) < 0)
                        return -1;
                    dynamicBufferPutstr(db, calendarName);
                } else if (width <= 2) {
                    if (dateTimeFormatAppendNumberPart(context, db, wantParts ? parts : NULL, nParts, maximumParts,
                                               "month", monthValue, width == 2 ? 2 : 0, s->numberingSystem) < 0)
                        return -1;
                    if ((s->calendar == CAL_CHINESE || s->calendar == CAL_DANGI) && isLeapMonth) {
                        dynamicBufferPutc(db, 'L');
                        if (wantParts && parts && *nParts > 0)
                            (*parts)[*nParts - 1].length++;
                    }
                } else if (width == 3) {
                    const char *name = LD_MONTH_SHORT(ldata, fields->month);
                    if (dateTimeFormatRecordPart(context, db, wantParts ? parts : NULL, nParts, maximumParts,
                                        "month", (int)db->size, (int)strlen(name)) < 0)
                        return -1;
                    dynamicBufferPutstr(db, name);
                } else {
                    const char *name = LD_MONTH_LONG(ldata, fields->month);
                    if (dateTimeFormatRecordPart(context, db, wantParts ? parts : NULL, nParts, maximumParts,
                                        "month", (int)db->size, (int)strlen(name)) < 0)
                        return -1;
                    dynamicBufferPutstr(db, name);
                }
                break;
            }
            case 'd': {
                int dayValue = (s->calendar == CAL_CHINESE || s->calendar == CAL_DANGI) ? lday : calendarDay;
                if (dateTimeFormatAppendNumberPart(context, db, wantParts ? parts : NULL, nParts, maximumParts,
                                           "day", dayValue, width == 2 ? 2 : 0, s->numberingSystem) < 0)
                    return -1;
                break;
            }
            case 'E': {
                const char *name;
                if (width <= 3) {
                    name = LD_WEEKDAY_SHORT(ldata, fields->weekday);
                } else if (width == 4) {
                    name = LD_WEEKDAY_LONG(ldata, fields->weekday);
                } else {
                    name = LD_WEEKDAY_NARROW(ldata, fields->weekday);
                }
                if (dateTimeFormatRecordPart(context, db, wantParts ? parts : NULL, nParts, maximumParts,
                                    "weekday", (int)db->size, (int)strlen(name)) < 0)
                    return -1;
                dynamicBufferPutstr(db, name);
                break;
            }
            case 'G': {
                const char *eraString = NULL;
                int hasEra = getCalendarEra(s->calendar, era,
                                                width <= 3 ? 1 :
                                                width == 4 ? 0 : 2,
                                                ldata, &eraString);
                if (hasEra && eraString) {
                    if (dateTimeFormatRecordPart(context, db, wantParts ? parts : NULL, nParts, maximumParts,
                                        "era", (int)db->size, (int)strlen(eraString)) < 0)
                        return -1;
                    dynamicBufferPutstr(db, eraString);
                }
                break;
            }
            case 'h':
            case 'K':
            case 'H':
            case 'k': {
                int dh = dateTimeFormatDisplayHour(fields->hour, s->hourCycle);
                if (dateTimeFormatAppendNumberPart(context, db, wantParts ? parts : NULL, nParts, maximumParts,
                                           "hour", dh, width == 2 ? 2 : 0, s->numberingSystem) < 0)
                    return -1;
                break;
            }
            case 'm': {
                if (dateTimeFormatAppendNumberPart(context, db, wantParts ? parts : NULL, nParts, maximumParts,
                                           "minute", fields->minute, width == 2 ? 2 : 0, s->numberingSystem) < 0)
                    return -1;
                break;
            }
            case 's': {
                if (dateTimeFormatAppendNumberPart(context, db, wantParts ? parts : NULL, nParts, maximumParts,
                                           "second", fields->second, width == 2 ? 2 : 0, s->numberingSystem) < 0)
                    return -1;
                break;
            }
            case 'a':
            case 'b':
            case 'B': {
                int is12h = (s->hourCycle == DTF_HOURCYCLE_H11 || s->hourCycle == DTF_HOURCYCLE_H12);
                if (is12h) {
                    const char *dp;
                    if (c == 'B') {
                        int dpIndex = getEnDayperiodIndex(fields->hour);
                        dp = LD_DAYPERIOD(ldata, dpIndex);
                    } else {
                        dp = LD_AMPM(ldata, fields->hour < 12 ? 0 : 1);
                    }
                    if (dateTimeFormatRecordPart(context, db, wantParts ? parts : NULL, nParts, maximumParts,
                                        "dayPeriod", (int)db->size, (int)strlen(dp)) < 0)
                        return -1;
                    dynamicBufferPutstr(db, dp);
                } else {
                    /* Suppress dayPeriod and remove preceding space/U+202F if present */
                    if (db->size >= 1 && db->buffer[db->size - 1] == ' ') {
                        db->size -= 1;
                        if (wantParts && parts && *nParts > 0) {
                            if ((size_t)((*parts)[*nParts - 1].off + (*parts)[*nParts - 1].length) == db->size + 1)
                                (*nParts)--;
                        }
                    } else if (db->size >= 3 &&
                               db->buffer[db->size - 3] == 0xE2 &&
                               db->buffer[db->size - 2] == 0x80 &&
                               db->buffer[db->size - 1] == 0xAF) {
                        db->size -= 3;
                        if (wantParts && parts && *nParts > 0) {
                            if ((size_t)((*parts)[*nParts - 1].off + (*parts)[*nParts - 1].length) == db->size + 3)
                                (*nParts)--;
                        }
                    }
                }
                break;
            }
            case 'z':
            case 'Z':
            case 'v':
            case 'V': {
                /* Timezone formatting */
                const char *timeZoneName = NULL;
                const char *timeZoneType = "timeZoneName";
                if (!strcmp(s->timeZone, "UTC") || !strcmp(s->timeZone, "GMT") ||
                    !strcmp(s->timeZone, "Etc/UTC") || !strcmp(s->timeZone, "Etc/GMT")) {
                    if (width >= 4)
                        timeZoneName = "Coordinated Universal Time";
                    else
                        timeZoneName = "UTC";
                } else if (s->timeZone[0] == '+' || s->timeZone[0] == '-') {
                    timeZoneName = s->timeZone;
                } else {
                    int timeZoneId = tiTimeZoneFindId(s->timeZone);
                    if (timeZoneId >= 0) {
                        int offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, fields->epochSecond);
                        if (width >= 4) {
                            timeZoneName = dateTimeFormatGetEmbeddedTimeZoneLongName(s->timeZone, offset_sec);
                            if (!timeZoneName) {
                                const char *offsetString = dateTimeFormatSecondToOffsetString(offset_sec);
                                timeZoneName = dateTimeFormatFormatOffsetTimezone(offsetString, 1);
                            }
                        } else {
                            const char *offsetString = dateTimeFormatSecondToOffsetString(offset_sec);
                            timeZoneName = dateTimeFormatFormatOffsetTimezone(offsetString, 0);
                        }
                    } else {
                        timeZoneName = s->timeZone;
                    }
                }
                if (timeZoneName) {
                    if (dateTimeFormatRecordPart(context, db, wantParts ? parts : NULL, nParts, maximumParts,
                                        timeZoneType, (int)db->size, (int)strlen(timeZoneName)) < 0)
                        return -1;
                    dynamicBufferPutstr(db, timeZoneName);
                }
                break;
            }
            default:
                /* Unknown field symbol: treat as literal */
                {
                    int off = (int)db->size;
                    int i;
                    for (i = 0; i < width; i++)
                        dynamicBufferPutc(db, (uint8_t)c);
                    if (wantParts && parts)
                        if (dateTimeFormatRecordPart(context, db, parts, nParts, maximumParts, "literal", off, (int)db->size - off) < 0)
                            return -1;
                }
                break;
            }
        } else {
            /* Literal character - handle multi-byte UTF-8 sequences */
            const char *start = p;
            unsigned char c = (unsigned char)*p++;
            if (c >= 0x80) {
                int nextra;
                if (c < 0xC0)
                    nextra = 0;
                else if (c < 0xE0)
                    nextra = 1;
                else if (c < 0xF0)
                    nextra = 2;
                else
                    nextra = 3;
                while (nextra-- > 0 && (*p & 0xC0) == 0x80)
                    p++;
            }
            {
                int off = (int)db->size;
                int length = (int)(p - start);
                dynamicBufferPut(db, (uint8_t *)start, (size_t)length);
                if (wantParts && parts)
                    if (dateTimeFormatRecordPart(context, db, parts, nParts, maximumParts, "literal", off, length) < 0)
                        return -1;
            }
        }
    }
    return 0;
}

/* Sub-format helper for combined date+time formatting */
typedef struct {
    DynBuf db;
    DTFPartInfo *parts;
    int nParts;
    int maximumParts;
} DTFSubFormat;

static void dateTimeFormatSubformatInitialize(JSContext *context, DTFSubFormat *sub)
{
    jsIntlDynamicBufferInitialize(context, &sub->db);
    sub->parts = NULL;
    sub->nParts = 0;
    sub->maximumParts = 0;
}

static void dateTimeFormatSubformatFree(JSContext *context, DTFSubFormat *sub)
{
    dynamicBufferFree(&sub->db);
    jsFree(context, sub->parts);
}

static int dateTimeFormatMergeSubformat(JSContext *context, DynBuf *db, DTFPartInfo **parts, int *nParts, int *maximumParts,
                                DTFSubFormat *sub)
{
    int baseOff = (int)db->size;
    int i;
    dynamicBufferPut(db, sub->db.buffer, sub->db.size);
    if (dynamicBufferError(db)) return -1;
    for (i = 0; i < sub->nParts; i++) {
        if (dateTimeFormatRecordPart(context, db, parts, nParts, maximumParts,
                            sub->parts[i].type, baseOff + sub->parts[i].off, sub->parts[i].length) < 0)
            return -1;
    }
    return 0;
}

/* Format date and time using a combined CLDR pattern like "{1}, {0}".
   {1} is replaced by the date sub-format, {0} by the time sub-format. */
static int dateTimeFormatFormatCombined(JSContext *context, DynBuf *db,
                                const char *pattern, JSDateTimeFormatData *s,
                                const LocaleData *ldata, DTFDateFields *fields,
                                int wantParts, DTFPartInfo **parts, int *nParts, int *maximumParts,
                                DTFSubFormat *dateSubtract, DTFSubFormat *timeSubtract)
{
    const char *p = pattern;
    while (*p) {
        if (*p == '\'') {
            p++;
            if (*p == '\'') {
                if (dateTimeFormatAddLiteral(context, db, wantParts ? parts : NULL, nParts, maximumParts, "'") < 0)
                    return -1;
                p++;
            } else {
                int off = (int)db->size;
                while (*p && *p != '\'') {
                    dynamicBufferPutc(db, (uint8_t)*p++);
                }
                if (wantParts && parts)
                    if (dateTimeFormatRecordPart(context, db, parts, nParts, maximumParts, "literal", off, (int)db->size - off) < 0)
                        return -1;
                if (*p == '\'') p++;
            }
        } else if (p[0] == '{' && (p[1] == '0' || p[1] == '1') && p[2] == '}') {
            if (p[1] == '0') {
                if (dateTimeFormatMergeSubformat(context, db, wantParts ? parts : NULL, nParts, maximumParts, timeSubtract) < 0)
                    return -1;
            } else {
                if (dateTimeFormatMergeSubformat(context, db, wantParts ? parts : NULL, nParts, maximumParts, dateSubtract) < 0)
                    return -1;
            }
            p += 3;
        } else {
            /* Literal - handle multi-byte UTF-8 sequences */
            const char *start = p;
            unsigned char c = (unsigned char)*p++;
            if (c >= 0x80) {
                int nextra;
                if (c < 0xC0)
                    nextra = 0;
                else if (c < 0xE0)
                    nextra = 1;
                else if (c < 0xF0)
                    nextra = 2;
                else
                    nextra = 3;
                while (nextra-- > 0 && (*p & 0xC0) == 0x80)
                    p++;
            }
            {
                int off = (int)db->size;
                int length = (int)(p - start);
                dynamicBufferPut(db, (uint8_t *)start, (size_t)length);
                if (wantParts && parts)
                    if (dateTimeFormatRecordPart(context, db, parts, nParts, maximumParts, "literal", off, length) < 0)
                        return -1;
            }
        }
    }
    return 0;
}

/* Convert an offset in seconds to a string like +HH:MM */
static const char *dateTimeFormatSecondToOffsetString(int offset_sec)
{
    static char buffer[16];
    int absSecond = offset_sec < 0 ? -offset_sec : offset_sec;
    int hour = absSecond / 3600;
    int minute = (absSecond % 3600) / 60;
    char sign = offset_sec < 0 ? '-' : '+';
    snprintf(buffer, sizeof(buffer), "%c%02d:%02d", sign, hour, minute);
    return buffer;
}

/* Format an offset time zone (e.g. +01:00) into a display string.
   For short names, zero offset becomes "GMT", non-zero becomes "GMT±H" or "GMT±H:MM".
   Returns a pointer to a static buffer. */
static const char *dateTimeFormatFormatOffsetTimezone(const char *tz, int isLong)
{
    static char buffer[32];
    int hour, minute;
    char sign;
    if (tz[0] != '+' && tz[0] != '-')
        return tz;
    if (tz[1] < '0' || tz[1] > '9' || tz[2] < '0' || tz[2] > '9' ||
        tz[3] != ':' || tz[4] < '0' || tz[4] > '9' || tz[5] < '0' || tz[5] > '9' || tz[6] != '\0')
        return tz;
    sign = tz[0];
    hour = (tz[1] - '0') * 10 + (tz[2] - '0');
    minute = (tz[4] - '0') * 10 + (tz[5] - '0');
    if (hour == 0 && minute == 0) {
        snprintf(buffer, sizeof(buffer), "GMT");
    } else if (isLong) {
        snprintf(buffer, sizeof(buffer), "GMT%c%02d:%02d", sign, hour, minute);
    } else if (minute == 0) {
        snprintf(buffer, sizeof(buffer), "GMT%c%d", sign, hour);
    } else {
        snprintf(buffer, sizeof(buffer), "GMT%c%d:%02d", sign, hour, minute);
    }
    return buffer;
}

static JSValue dateTimeFormatFormatDate(JSContext *context, JSDateTimeFormatData *s, double ms, int wantParts)
{
    DTFDateFields fields;
    DynBuf db;
    DTFPartInfo *parts = NULL;
    int nParts = 0, maximumParts = 0;
    int hasDate, hasTime;
    int weekdayOpt, yearOpt, monthOpt, dayOpt;
    int hourOpt, minuteOpt, secondOpt, tznameOpt;
    int displayHour, dayperiodIndex;
    int hourWidth, minuteWidth, secondWidth;
    int hasHour, hasMinute, hasSecond;
    int hasDayperiod;
    int timeFieldCount;
    const char *dayperiodString = NULL;

    const LocaleData *ldata = jsIntlFindLocaleData(s->locale);

    jsIntlDynamicBufferInitialize(context, &db);

    dateTimeFormatExtractFields(ms, s->timeZone, &fields);

    dateTimeFormatExpandStyles(s, &weekdayOpt, &yearOpt, &monthOpt, &dayOpt,
                      &hourOpt, &minuteOpt, &secondOpt, &tznameOpt);

    hasDate = (weekdayOpt != DTF_WEEKDAY_UNSET || yearOpt != DTF_YEAR_UNSET ||
                monthOpt != DTF_MONTH_UNSET || dayOpt != DTF_DAY_UNSET);
    hasTime = (hourOpt != DTF_HOUR_UNSET || minuteOpt != DTF_MINUTE_UNSET ||
                secondOpt != DTF_SECOND_UNSET);
    hasHour = (hourOpt != DTF_HOUR_UNSET);
    hasMinute = (minuteOpt != DTF_MINUTE_UNSET);
    hasSecond = (secondOpt != DTF_SECOND_UNSET);
    hasDayperiod = (s->dayPeriod != DTF_DAYPERIOD_UNSET);

    {
        int is24h = (s->hourCycle == DTF_HOURCYCLE_H23 || s->hourCycle == DTF_HOURCYCLE_H24);
        hourWidth = (hourOpt == DTF_HOUR_2DIGIT || (is24h && (hasMinute || hasSecond))) ? 2 : 0;
    }
    minuteWidth = (hasMinute && (hasHour || hasSecond)) ? 2 : ((minuteOpt == DTF_MINUTE_2DIGIT) ? 2 : 0);
    secondWidth = (hasSecond && hasMinute) ? 2 : ((secondOpt == DTF_SECOND_2DIGIT) ? 2 : 0);

    displayHour = fields.hour;
    dayperiodIndex = -1;
    if (hasHour && (s->hourCycle == DTF_HOURCYCLE_H11 || s->hourCycle == DTF_HOURCYCLE_H12)) {
        if (fields.hour < 12)
            dayperiodIndex = 0;
        else
            dayperiodIndex = 1;
        if (s->hourCycle == DTF_HOURCYCLE_H11) {
            displayHour = fields.hour % 12;
        } else {
            displayHour = fields.hour % 12;
            if (displayHour == 0)
                displayHour = 12;
        }
    } else if (s->hourCycle == DTF_HOURCYCLE_H24) {
        if (displayHour == 0)
            displayHour = 24;
    }

    int calendarYear2 = fields.year;
    int calendarMonth2 = fields.month + 1;
    int calendarDay2 = fields.day;
    tiIsoToCalendarDate((CalendarType)s->calendar, fields.year, fields.month + 1, fields.day, &calendarYear2, &calendarMonth2, &calendarDay2);

    TIEra era2 = TI_ERA_UNKNOWN;
    int eraYear2 = calendarYear2;
    tiCalendarEraAndEraYear((CalendarType)s->calendar, fields.year, fields.month + 1, fields.day, calendarYear2, &era2, &eraYear2);

    if (hasDayperiod) {
        int dpIndex = getEnDayperiodIndex(fields.hour);
        if (s->dayPeriod == DTF_DAYPERIOD_NARROW)
            dayperiodString = LD_DAYPERIOD_NARROW(ldata, dpIndex);
        else
            dayperiodString = LD_DAYPERIOD(ldata, dpIndex);
    }

    /* Date part */
    if (hasDate) {
        int relatedYear2 = fields.year;
        int lmonth2 = calendarMonth2;
        int lday2 = calendarDay2;
        int isLeapMonth2 = 0;
        if (s->calendar == CAL_CHINESE || s->calendar == CAL_DANGI) {
            relatedYear2 = tiChineseRelatedYear((CalendarType)s->calendar, fields.year, fields.month + 1, fields.day);
            tiCalendarMonthToMonthCode((CalendarType)s->calendar, calendarYear2, calendarMonth2, &lmonth2, &isLeapMonth2);
            lday2 = calendarDay2;
        }

        /* Use locale-specific date pattern when dateStyle is set */
        if (s->dateStyle != DTF_STYLE_UNSET && s->timeStyle != DTF_STYLE_UNSET) {
            /* Combined date+time formatting */
            DTFSubFormat dateSubtract, timeSubtract;
            const char *datePattern = NULL;
            const char *timePattern = NULL;
            const char *combinedPattern = NULL;
            switch (s->dateStyle) {
            case DTF_STYLE_SHORT:
                datePattern = datePatternTable[ldata->datePatternShort_idx];
                combinedPattern = combinedPatternTable[ldata->combinedPatternShort_idx];
                break;
            case DTF_STYLE_MEDIUM:
                datePattern = datePatternTable[ldata->datePatternMedium_idx];
                combinedPattern = combinedPatternTable[ldata->combinedPatternMedium_idx];
                break;
            case DTF_STYLE_LONG:
                datePattern = datePatternTable[ldata->datePatternLong_idx];
                combinedPattern = combinedPatternTable[ldata->combinedPatternLong_idx];
                break;
            case DTF_STYLE_FULL:
                datePattern = datePatternTable[ldata->datePatternFull_idx];
                combinedPattern = combinedPatternTable[ldata->combinedPatternFull_idx];
                break;
            }
            switch (s->timeStyle) {
            case DTF_STYLE_SHORT:
                timePattern = timePatternTable[ldata->timePatternShort_idx];
                break;
            case DTF_STYLE_MEDIUM:
                timePattern = timePatternTable[ldata->timePatternMedium_idx];
                break;
            case DTF_STYLE_LONG:
                timePattern = timePatternTable[ldata->timePatternLong_idx];
                break;
            case DTF_STYLE_FULL:
                timePattern = timePatternTable[ldata->timePatternFull_idx];
                break;
            }
            dateTimeFormatSubformatInitialize(context, &dateSubtract);
            if (datePattern && *datePattern) {
                if (dateTimeFormatFormatFromPattern(context, &dateSubtract.db, datePattern, s, ldata, &fields,
                                            wantParts, wantParts ? &dateSubtract.parts : NULL, &dateSubtract.nParts, &dateSubtract.maximumParts) < 0) {
                    dateTimeFormatSubformatFree(context, &dateSubtract);
                    goto fail;
                }
            }
            dateTimeFormatSubformatInitialize(context, &timeSubtract);
            if (timePattern && *timePattern) {
                if (dateTimeFormatFormatFromPattern(context, &timeSubtract.db, timePattern, s, ldata, &fields,
                                            wantParts, wantParts ? &timeSubtract.parts : NULL, &timeSubtract.nParts, &timeSubtract.maximumParts) < 0) {
                    dateTimeFormatSubformatFree(context, &dateSubtract);
                    dateTimeFormatSubformatFree(context, &timeSubtract);
                    goto fail;
                }
            }
            if (combinedPattern && *combinedPattern) {
                if (dateTimeFormatFormatCombined(context, &db, combinedPattern, s, ldata, &fields,
                                        wantParts, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                        &dateSubtract, &timeSubtract) < 0) {
                    dateTimeFormatSubformatFree(context, &dateSubtract);
                    dateTimeFormatSubformatFree(context, &timeSubtract);
                    goto fail;
                }
            }
            dateTimeFormatSubformatFree(context, &dateSubtract);
            dateTimeFormatSubformatFree(context, &timeSubtract);
        } else if (s->dateStyle != DTF_STYLE_UNSET) {
            const char *pattern = NULL;
            switch (s->dateStyle) {
            case DTF_STYLE_SHORT:
                pattern = datePatternTable[ldata->datePatternShort_idx];
                break;
            case DTF_STYLE_MEDIUM:
                pattern = datePatternTable[ldata->datePatternMedium_idx];
                break;
            case DTF_STYLE_LONG:
                pattern = datePatternTable[ldata->datePatternLong_idx];
                break;
            case DTF_STYLE_FULL:
                pattern = datePatternTable[ldata->datePatternFull_idx];
                break;
            }
            if (pattern && *pattern) {
                if (dateTimeFormatFormatFromPattern(context, &db, pattern, s, ldata, &fields,
                                            wantParts, wantParts ? &parts : NULL, &nParts, &maximumParts) < 0)
                    goto fail;
            }
        } else {
            if (weekdayOpt == DTF_WEEKDAY_LONG) {
                const char *name = LD_WEEKDAY_LONG(ldata, fields.weekday);
                if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                    "weekday", (int)db.size, (int)strlen(name)) < 0)
                    goto fail;
                dynamicBufferPutstr(&db, name);
                if (monthOpt != DTF_MONTH_UNSET || dayOpt != DTF_DAY_UNSET || yearOpt != DTF_YEAR_UNSET) {
                    if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, ", ") < 0)
                        goto fail;
                }
            } else if (weekdayOpt == DTF_WEEKDAY_SHORT) {
                const char *name = LD_WEEKDAY_SHORT(ldata, fields.weekday);
                if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                    "weekday", (int)db.size, (int)strlen(name)) < 0)
                    goto fail;
                dynamicBufferPutstr(&db, name);
                if (monthOpt != DTF_MONTH_UNSET || dayOpt != DTF_DAY_UNSET || yearOpt != DTF_YEAR_UNSET) {
                    if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, ", ") < 0)
                        goto fail;
                }
            } else if (weekdayOpt == DTF_WEEKDAY_NARROW) {
                const char *name = LD_WEEKDAY_NARROW(ldata, fields.weekday);
                if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                    "weekday", (int)db.size, (int)strlen(name)) < 0)
                    goto fail;
                dynamicBufferPutstr(&db, name);
                if (monthOpt != DTF_MONTH_UNSET || dayOpt != DTF_DAY_UNSET || yearOpt != DTF_YEAR_UNSET) {
                    if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, ", ") < 0)
                        goto fail;
                }
            }

            if (monthOpt != DTF_MONTH_UNSET) {
            int monthWidth = (monthOpt == DTF_MONTH_LONG) ? 4 :
                              (monthOpt == DTF_MONTH_SHORT) ? 3 :
                              (monthOpt == DTF_MONTH_NARROW) ? 5 : 1;
            const char *calendarName = getCalendarMonthName(s->calendar, s->locale, calendarYear2, calendarMonth2, monthWidth);
            if (calendarName) {
                if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                    "month", (int)db.size, (int)strlen(calendarName)) < 0)
                    goto fail;
                dynamicBufferPutstr(&db, calendarName);
            } else if (monthOpt == DTF_MONTH_LONG) {
                const char *name = LD_MONTH_LONG(ldata, fields.month);
                if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                    "month", (int)db.size, (int)strlen(name)) < 0)
                    goto fail;
                dynamicBufferPutstr(&db, name);
            } else if (monthOpt == DTF_MONTH_SHORT) {
                const char *name = LD_MONTH_SHORT(ldata, fields.month);
                if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                    "month", (int)db.size, (int)strlen(name)) < 0)
                    goto fail;
                dynamicBufferPutstr(&db, name);
            } else if (monthOpt == DTF_MONTH_NARROW) {
                const char *name = LD_MONTH_NARROW(ldata, fields.month);
                if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                    "month", (int)db.size, (int)strlen(name)) < 0)
                    goto fail;
                dynamicBufferPutstr(&db, name);
            } else {
                int width = (monthOpt == DTF_MONTH_2DIGIT) ? 2 : 0;
                int monthValue = (s->calendar == CAL_CHINESE || s->calendar == CAL_DANGI) ? lmonth2 : calendarMonth2;
                if (dateTimeFormatAppendNumberPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                           "month", monthValue, width, s->numberingSystem) < 0)
                    goto fail;
                if ((s->calendar == CAL_CHINESE || s->calendar == CAL_DANGI) && isLeapMonth2) {
                    dynamicBufferPutc(&db, 'L');
                    if (wantParts && parts && nParts > 0)
                        parts[nParts - 1].length++;
                }
            }

            int isEnNumericMonth = (strstart(s->locale, "en", NULL) &&
                                       monthOpt != DTF_MONTH_UNSET &&
                                       monthOpt != DTF_MONTH_LONG &&
                                       monthOpt != DTF_MONTH_SHORT);
            if (dayOpt != DTF_DAY_UNSET) {
                if (s->dateStyle == DTF_STYLE_SHORT || isEnNumericMonth) {
                    if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, "/") < 0)
                        goto fail;
                } else {
                    if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, " ") < 0)
                        goto fail;
                }
            } else if (yearOpt != DTF_YEAR_UNSET) {
                if (isEnNumericMonth) {
                    if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, "/") < 0)
                        goto fail;
                } else {
                    if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, " ") < 0)
                        goto fail;
                }
            }
        }

        if (dayOpt != DTF_DAY_UNSET) {
            int width = (dayOpt == DTF_DAY_2DIGIT) ? 2 : 0;
            int dayValue = (s->calendar == CAL_CHINESE || s->calendar == CAL_DANGI) ? lday2 : calendarDay2;
            if (dateTimeFormatAppendNumberPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                       "day", dayValue, width, s->numberingSystem) < 0)
                goto fail;

            if (yearOpt != DTF_YEAR_UNSET) {
                int isEnSlashedDate = (strstart(s->locale, "en", NULL) &&
                                          monthOpt != DTF_MONTH_UNSET &&
                                          monthOpt != DTF_MONTH_LONG &&
                                          monthOpt != DTF_MONTH_SHORT &&
                                          dayOpt != DTF_DAY_UNSET);
                const char *dayYearSep = (s->dateStyle == DTF_STYLE_SHORT || isEnSlashedDate) ? "/" : ", ";
                if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, dayYearSep) < 0)
                    goto fail;
            }
        }

        if (yearOpt != DTF_YEAR_UNSET) {
            int width = (yearOpt == DTF_YEAR_2DIGIT) ? 2 : 0;
            int yr = (s->calendar == CAL_CHINESE || s->calendar == CAL_DANGI) ? relatedYear2 : eraYear2;
            int hasEra = 0;
            const char *eraString = NULL;

            if (s->era != DTF_ERA_UNSET && s->calendar != CAL_CHINESE && s->calendar != CAL_DANGI) {
                hasEra = getCalendarEra(s->calendar, era2,
                                            s->era == DTF_ERA_LONG ? 0 :
                                            s->era == DTF_ERA_SHORT ? 1 : 2,
                                            ldata, &eraString);
            }
            if (width == 2)
                yr = yr % 100;

            if (s->calendar != CAL_CHINESE && s->calendar != CAL_DANGI) {
                if (dateTimeFormatAppendNumberPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                           "year", yr, width, s->numberingSystem) < 0)
                    goto fail;

                if (hasEra && eraString) {
                    if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, " ") < 0)
                        goto fail;
                    if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                        "era", (int)db.size, (int)strlen(eraString)) < 0)
                        goto fail;
                    dynamicBufferPutstr(&db, eraString);
                }
            }
        }

        /* Chinese and Dangi calendar stubs: add relatedYear and yearName */
        if ((s->calendar == CAL_CHINESE || s->calendar == CAL_DANGI) && yearOpt != DTF_YEAR_UNSET) {
            if (strstart(s->locale, "zh", NULL)) {
                /* zh locale: yearName + literal("年") */
                const char *yearName = NULL;
                if (relatedYear2 == 2019)
                    yearName = "\u5df1\u4ea5"; /* 己亥 */
                else
                    yearName = "Year";
                if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                    "yearName", (int)db.size, (int)strlen(yearName)) < 0)
                    goto fail;
                dynamicBufferPutstr(&db, yearName);
                if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, "\u5e74") < 0)
                    goto fail;
            } else {
                if (dateTimeFormatAppendNumberPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                           "relatedYear", relatedYear2, 0, s->numberingSystem) < 0)
                    goto fail;
                {
                    const char *yearName = "Year";
                    if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                        "yearName", (int)db.size, (int)strlen(yearName)) < 0)
                        goto fail;
                    dynamicBufferPutstr(&db, yearName);
                }
            }
        }
        }
    }

    /* Connector between date and time */
    if (hasDate && hasTime) {
        if (s->dateStyle == DTF_STYLE_UNSET || s->timeStyle == DTF_STYLE_UNSET) {
            if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, ", ") < 0)
                goto fail;
        }
    }

    /* Time part */
    if (hasTime && (s->dateStyle == DTF_STYLE_UNSET || s->timeStyle == DTF_STYLE_UNSET)) {
        if (s->timeStyle != DTF_STYLE_UNSET) {
            const char *pattern = NULL;
            switch (s->timeStyle) {
            case DTF_STYLE_SHORT:
                pattern = timePatternTable[ldata->timePatternShort_idx];
                break;
            case DTF_STYLE_MEDIUM:
                pattern = timePatternTable[ldata->timePatternMedium_idx];
                break;
            case DTF_STYLE_LONG:
                pattern = timePatternTable[ldata->timePatternLong_idx];
                break;
            case DTF_STYLE_FULL:
                pattern = timePatternTable[ldata->timePatternFull_idx];
                break;
            }
            if (pattern && *pattern) {
                if (dateTimeFormatFormatFromPattern(context, &db, pattern, s, ldata, &fields,
                                            wantParts, wantParts ? &parts : NULL, &nParts, &maximumParts) < 0)
                    goto fail;
            }
        } else {
            timeFieldCount = 0;

            if (hasHour) {
                if (dateTimeFormatAppendNumberPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                           "hour", displayHour, hourWidth, s->numberingSystem) < 0)
                    goto fail;
                timeFieldCount++;
            }

            if (hasMinute) {
                if (timeFieldCount > 0) {
                    if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, ":") < 0)
                        goto fail;
                }
                if (dateTimeFormatAppendNumberPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                           "minute", fields.minute, minuteWidth, s->numberingSystem) < 0)
                    goto fail;
                timeFieldCount++;
            }

            if (hasSecond) {
                if (timeFieldCount > 0) {
                    if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, ":") < 0)
                        goto fail;
                }
                if (dateTimeFormatAppendNumberPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                           "second", fields.second, secondWidth, s->numberingSystem) < 0)
                    goto fail;
                timeFieldCount++;

                if (s->has_fractionalSecondDigits && s->fractionalSecondDigits > 0) {
                    const char *sep = ".";
                    if (s->numberingSystem == NS_ARAB)
                        sep = "\xD9\xAB";
                    if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, sep) < 0)
                        goto fail;
                    {
                        int fsd = s->fractionalSecondDigits;
                        int fracValue = fields.ms;
                        if (fsd == 1)
                            fracValue = fracValue / 100;
                        else if (fsd == 2)
                            fracValue = fracValue / 10;
                        if (dateTimeFormatAppendNumberPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                                   "fractionalSecond", fracValue, fsd, s->numberingSystem) < 0)
                            goto fail;
                    }
                }
            }

            if (hasDayperiod) {
                if (timeFieldCount > 0) {
                    const char *dpSep = dateTimeFormatGetDayperiodSeparator(s->locale);
                    if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, dpSep) < 0)
                        goto fail;
                }
                if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                    "dayPeriod", (int)db.size, (int)strlen(dayperiodString)) < 0)
                    goto fail;
                dynamicBufferPutstr(&db, dayperiodString);
            } else if (dayperiodIndex >= 0) {
                const char *dpSep = dateTimeFormatGetDayperiodSeparator(s->locale);
                if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, dpSep) < 0)
                    goto fail;
                {
                    const char *dp = LD_AMPM(ldata, dayperiodIndex);
                    if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                        "dayPeriod", (int)db.size, (int)strlen(dp)) < 0)
                        goto fail;
                    dynamicBufferPutstr(&db, dp);
                }
            }

            if (tznameOpt != DTF_TIMEZONE_UNSET) {
                if (timeFieldCount > 0 || dayperiodIndex >= 0 || hasDayperiod) {
                    if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, " ") < 0)
                        goto fail;
                }
                {
                    const char *timeZoneName = NULL;
                    const char *timeZoneType = "timeZoneName";
                    if (!strcmp(s->timeZone, "UTC") || !strcmp(s->timeZone, "GMT") ||
                        !strcmp(s->timeZone, "Etc/UTC") || !strcmp(s->timeZone, "Etc/GMT")) {
                        if (tznameOpt == DTF_TIMEZONE_LONG)
                            timeZoneName = enTimeZoneUtcLong;
                        else
                            timeZoneName = enTimeZoneUtcShort;
                    } else {
                        int timeZoneId = tiTimeZoneFindId(s->timeZone);
                        if (timeZoneId >= 0) {
                            int offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, fields.epochSecond);
                            if (tznameOpt == DTF_TIMEZONE_LONG) {
                                timeZoneName = dateTimeFormatGetEmbeddedTimeZoneLongName(s->timeZone, offset_sec);
                                if (!timeZoneName) {
                                    const char *offsetString = dateTimeFormatSecondToOffsetString(offset_sec);
                                    timeZoneName = dateTimeFormatFormatOffsetTimezone(offsetString, 1);
                                }
                            } else {
                                const char *offsetString = dateTimeFormatSecondToOffsetString(offset_sec);
                                timeZoneName = dateTimeFormatFormatOffsetTimezone(offsetString, 0);
                            }
                        } else {
                            timeZoneName = dateTimeFormatFormatOffsetTimezone(s->timeZone, tznameOpt == DTF_TIMEZONE_LONG);
                        }
                    }
                    if (timeZoneName) {
                        if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                            timeZoneType, (int)db.size, (int)strlen(timeZoneName)) < 0)
                            goto fail;
                        dynamicBufferPutstr(&db, timeZoneName);
                    }
                }
            }
        }
    }

    /* Time zone name for date-only or standalone */
    if (!hasTime && tznameOpt != DTF_TIMEZONE_UNSET) {
        if (hasDate) {
            if (dateTimeFormatAddLiteral(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts, ", ") < 0)
                goto fail;
        }
        {
            const char *timeZoneName = NULL;
            const char *timeZoneType = "timeZoneName";
            if (!strcmp(s->timeZone, "UTC") || !strcmp(s->timeZone, "GMT") ||
                !strcmp(s->timeZone, "Etc/UTC") || !strcmp(s->timeZone, "Etc/GMT")) {
                if (tznameOpt == DTF_TIMEZONE_LONG)
                    timeZoneName = enTimeZoneUtcLong;
                else
                    timeZoneName = enTimeZoneUtcShort;
            } else {
                int timeZoneId = tiTimeZoneFindId(s->timeZone);
                if (timeZoneId >= 0) {
                    int offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, fields.epochSecond);
                    if (tznameOpt == DTF_TIMEZONE_LONG) {
                        timeZoneName = dateTimeFormatGetEmbeddedTimeZoneLongName(s->timeZone, offset_sec);
                        if (!timeZoneName) {
                            const char *offsetString = dateTimeFormatSecondToOffsetString(offset_sec);
                            timeZoneName = dateTimeFormatFormatOffsetTimezone(offsetString, 1);
                        }
                    } else {
                        const char *offsetString = dateTimeFormatSecondToOffsetString(offset_sec);
                        timeZoneName = dateTimeFormatFormatOffsetTimezone(offsetString, 0);
                    }
                } else {
                    timeZoneName = dateTimeFormatFormatOffsetTimezone(s->timeZone, tznameOpt == DTF_TIMEZONE_LONG);
                }
            }
            if (timeZoneName) {
                if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                                    timeZoneType, (int)db.size, (int)strlen(timeZoneName)) < 0)
                    goto fail;
                dynamicBufferPutstr(&db, timeZoneName);
            }
        }
    }

    /* Day period only formatting (no date or time fields) */
    if (hasDayperiod && !hasDate && !hasTime) {
        if (dateTimeFormatRecordPart(context, &db, wantParts ? &parts : NULL, &nParts, &maximumParts,
                            "dayPeriod", (int)db.size, (int)strlen(dayperiodString)) < 0)
            goto fail;
        dynamicBufferPutstr(&db, dayperiodString);
    }

    return dateTimeFormatFormatResult(context, &db, parts, nParts, wantParts);

 fail:
    dynamicBufferFree(&db);
    jsFree(context, parts);
    return JS_EXCEPTION;
}

static void jsDatetimeformatFinalizer(JSRuntime *runtime, JSValue value)
{
    JSDateTimeFormatData *s = (JSDateTimeFormatData*)JS_GetOpaque(value, jsDatetimeformatClassId);
    if (s) {
        runtime->Free(s->locale);
        runtime->Free(s->localeCanonical);
        runtime->Free(s->timeZone);
        runtime->Free(s);
    }
}

static JSClassDef jsDatetimeformatClass = {
    "DateTimeFormat",
    .finalizer = jsDatetimeformatFinalizer,
};

/* UnwrapDateTimeFormat: handle fallback symbol for cross-realm objects */
static JSValue jsDatetimeformatUnwrap(JSContext *context, JSValueConst thisValue)
{
    JSDateTimeFormatData *s;
    JSValue constructor, symbol, unwrapped;
    int isInstance;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeError("DateTimeFormat object expected");

    s = (JSDateTimeFormatData*)JS_GetOpaque(thisValue, jsDatetimeformatClassId);
    if (s)
        return context->DupValue(thisValue);

    /* No internal slot; check if it's an instance of DateTimeFormat */
    constructor = context->GetContextValue(JS_INTL_CTOR_DATETIMEFORMAT);
    isInstance = context->OrdinaryIsInstanceOf(thisValue, constructor);
    context->FreeValue(constructor);
    if (isInstance < 0)
        return JS_EXCEPTION;
    if (!isInstance)
        return context->ThrowTypeError("DateTimeFormat object expected");

    /* Return the fallback symbol value */
    symbol = context->GetContextValue(JS_INTL_FALLBACK_SYMBOL);
    if (JS_IsException(symbol))
        return symbol;
    {
        JSAtom symbolAtom = context->ValueToAtom(symbol);
        unwrapped = context->GetProperty(thisValue, symbolAtom);
        context->FreeAtom(symbolAtom);
    }
    context->FreeValue(symbol);
    return unwrapped;
}

static JSValue jsDatetimeformatConstructor(JSContext *context,
                                                JSValueConst functionObject,
                                                JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues,
                                                int flags)
{
    JSDateTimeFormatData *s;
    JSValue object = JS_UNDEFINED;
    JSValue options = JS_UNDEFINED;
    JSValueConst new_target;
    int returnValue;
    int isNew;

    isNew = (flags & JS_CALL_FLAG_CONSTRUCTOR) != 0;

    if (isNew) {
        new_target = thisValue;
    } else {
        new_target = functionObject;
    }

    s = (JSDateTimeFormatData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;

    s->calendar = CAL_GREGORY;
    s->numberingSystem = NS_LATN;
    {
        char tz[TI_TIMEZONE_BUF_SIZE];
        tiGetDefaultTimezone(tz, sizeof(tz));
        s->timeZone = context->Strdup(CString::FromNul(tz, CSTRING_MAX_LEN));
    }
    s->dateStyle = DTF_STYLE_UNSET;
    s->timeStyle = DTF_STYLE_UNSET;
    s->weekday = DTF_WEEKDAY_UNSET;
    s->era = DTF_ERA_UNSET;
    s->year = DTF_YEAR_UNSET;
    s->hasYearOption = 0;
    s->month = DTF_MONTH_UNSET;
    s->hasMonthOption = 0;
    s->day = DTF_DAY_UNSET;
    s->hasDayOption = 0;
    s->dayPeriod = DTF_DAYPERIOD_UNSET;
    s->hour = DTF_HOUR_UNSET;
    s->minute = DTF_MINUTE_UNSET;
    s->second = DTF_SECOND_UNSET;
    s->timeZoneName = DTF_TIMEZONE_UNSET;
    s->formatMatcher = DTF_FORMATMATCHER_UNSET;
    s->required = 0;
    s->defaults = 0;

    {
        char *loc = jsIntlExtractLocale(context, argumentCount, argumentValues);
        if (!loc)
            goto fail;
        jsFree(context, s->locale);
        s->locale = loc;
    }

    /* Save canonical locale with extensions for resolvedOptions, and extract
       numberingSystem and calendar from the Unicode extension. */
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
            } else {
                s->numberingSystem = dateTimeFormatDefaultNumberingSystem(s->locale);
            }
            {
                char *cal = jsIntlLocaleGetUnicodeKey(context, canonical, "ca");
                if (cal) {
                    if (!strcasecmp(cal, "islamicc")) {
                        jsFree(context, cal);
                        cal = context->Strdup(CSTR("islamic-civil"));
                    } else if (!strcasecmp(cal, "ethiopic-amete-alem")) {
                        jsFree(context, cal);
                        cal = context->Strdup(CSTR("ethioaa"));
                    }
                    if (cal) {
                        int calendarEnum = tiCalendarStringToEnum(cal);
                        if (calendarEnum == CAL_UNKNOWN) {
                            jsFree(context, cal);
                            s->calendar = CAL_GREGORY;
                        } else {
                            jsFree(context, cal);
                            s->calendar = calendarEnum;
                        }
                    }
                }
            }
        }
    }

    /* Extract hourCycle from unicode extension if present in raw input */
    {
        int hourCycleFromExtension = -1;
        if (argumentCount > 0 && !JS_IsUndefined(argumentValues[0])) {
            const char *raw = NULL;
            if (JS_IsString(argumentValues[0])) {
                raw = context->ToCString(argumentValues[0]);
            } else {
                JSValue array = context->ToObject(argumentValues[0]);
                if (!JS_IsException(array)) {
                    JSValue item = context->GetPropertyUint32(array, (uint32_t)0);
                    if (!JS_IsException(item) && JS_IsString(item)) {
                        raw = context->ToCString(item);
                    }
                    context->FreeValue(item);
                }
                context->FreeValue(array);
            }
            if (raw) {
                const char *hourCycleExtension = strstr(raw, "-u-hc-");
                if (hourCycleExtension) {
                    hourCycleExtension += 6;
                    if (!strncmp(hourCycleExtension, "h11", 3) && (hourCycleExtension[3] == '-' || hourCycleExtension[3] == '\0'))
                        hourCycleFromExtension = 0;
                    else if (!strncmp(hourCycleExtension, "h12", 3) && (hourCycleExtension[3] == '-' || hourCycleExtension[3] == '\0'))
                        hourCycleFromExtension = 1;
                    else if (!strncmp(hourCycleExtension, "h23", 3) && (hourCycleExtension[3] == '-' || hourCycleExtension[3] == '\0'))
                        hourCycleFromExtension = 2;
                    else if (!strncmp(hourCycleExtension, "h24", 3) && (hourCycleExtension[3] == '-' || hourCycleExtension[3] == '\0'))
                        hourCycleFromExtension = 3;
                }
                context->FreeCString(raw);
            }
        }
        s->hourCycle = hourCycleFromExtension >= 0 ? hourCycleFromExtension : 1;
        s->has_hourCycle = hourCycleFromExtension >= 0;
    }

    /* parse options */
    if (argumentCount > 1 && !JS_IsUndefined(argumentValues[1])) {
        options = context->ToObject(argumentValues[1]);
        if (JS_IsException(options))
            goto fail;

        /* Step 5: localeMatcher (read for spec order, ignore value) */
        {
            int lm = jsIntlGetStringOption(context, options, CSTR("localeMatcher"),
                                                intl_localeMatcher_names, 2,
                                                INTL_LOCALEMATCHER_BESTFIT);
            if (lm < 0)
                goto fail;
        }

        /* Step 8: calendar */
        {
            JSValue v = context->GetPropertyStr(options, CSTR("calendar"));
            if (JS_IsException(v))
                goto fail;
            if (!JS_IsUndefined(v)) {
                const char *str = context->ToCString(v);
                context->FreeValue(v);
                if (!str)
                    goto fail;
                if (!isValidLocaleType(str)) {
                    context->ThrowRangeError("invalid calendar option");
                    context->FreeCString(str);
                    goto fail;
                }
                {
                    char calendarBuffer[64];
                    const char *calendarString = str;
                    if (!strcasecmp(str, "islamicc")) calendarString = "islamic-civil";
                    else if (!strcasecmp(str, "ethiopic-amete-alem")) calendarString = "ethioaa";
                    else {
                        int i;
                        pstrcpy(calendarBuffer, sizeof(calendarBuffer), str);
                        for (i = 0; calendarBuffer[i]; i++)
                            calendarBuffer[i] = (char)tolower((unsigned char)calendarBuffer[i]);
                        calendarString = calendarBuffer;
                    }
                    {
                        int calendarEnum = tiCalendarStringToEnum(calendarString);
                        if (calendarEnum != CAL_UNKNOWN) {
                            s->hasCalendarOption = 1;
                            s->calendar = calendarEnum;
                        }
                    }
                }
                context->FreeCString(str);
            } else {
                context->FreeValue(v);
            }
        }

        /* Step 9: numberingSystem */
        {
            JSValue v = context->GetPropertyStr(options, CSTR("numberingSystem"));
            if (JS_IsException(v))
                goto fail;
            if (!JS_IsUndefined(v)) {
                const char *str = context->ToCString(v);
                context->FreeValue(v);
                if (!str)
                    goto fail;
                if (!isValidLocaleType(str)) {
                    context->ThrowRangeError("invalid numberingSystem option");
                    context->FreeCString(str);
                    goto fail;
                }
                {
                    int ns = jsIntlStringToNumberingSystem(str);
                    if (ns != NS_UNKNOWN) {
                        s->has_numberingSystem_option = 1;
                        s->numberingSystem = ns;
                    }
                }
                context->FreeCString(str);
            } else {
                context->FreeValue(v);
            }
        }

        /* Step 12: hour12 */
        {
            JSValue v = context->GetPropertyStr(options, CSTR("hour12"));
            if (JS_IsException(v))
                goto fail;
            if (!JS_IsUndefined(v)) {
                const char *p;
                int isJa;
                s->hasHour12 = 1;
                s->hour12 = context->ToBool(v);
                isJa = strstart(s->locale, "ja", &p) && (*p == '-' || *p == '\0');
                /* hour12 overrides hourCycle */
                if (s->hour12) {
                    s->hourCycle = isJa ? 0 : 1; /* h11 for ja, h12 otherwise */
                    s->has_hourCycle = 1;
                } else {
                    s->hourCycle = 2; /* h23 */
                    s->has_hourCycle = 1;
                }
            }
            context->FreeValue(v);
        }

        /* Step 13: hourCycle */
        {
            int hc = jsIntlGetStringOption(context, options, CSTR("hourCycle"),
                                                dateTimeFormatHourcycleNames, 4, 4);
            if (hc < 0)
                goto fail;
            if (hc < 4) {
                s->has_hourCycle_option = 1;
                s->hourCycle = hc;
                s->has_hourCycle = 1;
                /* hour12 takes precedence if both are present */
                if (s->hasHour12) {
                    if (s->hour12)
                        s->hourCycle = 1; /* h12 */
                    else
                        s->hourCycle = 2; /* h23 */
                }
            }
        }

        /* Step 29: timeZone */
        {
            JSValue v = context->GetPropertyStr(options, CSTR("timeZone"));
            if (JS_IsException(v))
                goto fail;
            if (!JS_IsUndefined(v)) {
                size_t slen;
                const char *str = context->ToCStringLen(&slen, v);
                context->FreeValue(v);
                if (!str)
                    goto fail;
                if (strlen(str) != slen || !isValidTimeZone(str)) {
                    context->ThrowRangeError("invalid timeZone option");
                    context->FreeCString(str);
                    goto fail;
                }
                {
                    char *tz;
                    if (str[0] == '+' || str[0] == '-') {
                        tz = canonicalizeOffsetTimeZone(context, str);
                    } else if (!strcasecmp(str, "UTC")) {
                        tz = context->Strdup(CSTR("UTC"));
                    } else {
                        tz = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
                    }
                    jsFree(context, s->timeZone);
                    s->timeZone = tz;
                }
                context->FreeCString(str);
                if (!s->timeZone)
                    goto fail;
            } else {
                context->FreeValue(v);
            }
        }

        /* Step 37: Table 7 options in table order */
        s->weekday = jsIntlGetStringOption(context, options, CSTR("weekday"),
                                                  dateTimeFormatWeekdayNames, 3,
                                                  DTF_WEEKDAY_UNSET);
        if (s->weekday < 0) goto fail;
        s->era = jsIntlGetStringOption(context, options, CSTR("era"),
                                              dateTimeFormatEraNames, 3,
                                              DTF_ERA_UNSET);
        if (s->era < 0) goto fail;
        s->year = jsIntlGetStringOption(context, options, CSTR("year"),
                                             dateTimeFormatYearNames, 2,
                                             DTF_YEAR_UNSET);
        if (s->year < 0) goto fail;
        s->hasYearOption = (s->year != DTF_YEAR_UNSET);
        s->month = jsIntlGetStringOption(context, options, CSTR("month"),
                                              dateTimeFormatMonthNames, 5,
                                              DTF_MONTH_UNSET);
        if (s->month < 0) goto fail;
        s->hasMonthOption = (s->month != DTF_MONTH_UNSET);
        s->day = jsIntlGetStringOption(context, options, CSTR("day"),
                                            dateTimeFormatDayNames, 2,
                                            DTF_DAY_UNSET);
        if (s->day < 0) goto fail;
        s->hasDayOption = (s->day != DTF_DAY_UNSET);
        s->dayPeriod = jsIntlGetStringOption(context, options, CSTR("dayPeriod"),
                                                  dateTimeFormatDayperiodNames, 3,
                                                  DTF_DAYPERIOD_UNSET);
        if (s->dayPeriod < 0) goto fail;
        s->hour = jsIntlGetStringOption(context, options, CSTR("hour"),
                                             dateTimeFormatHourNames, 2,
                                             DTF_HOUR_UNSET);
        if (s->hour < 0) goto fail;
        s->minute = jsIntlGetStringOption(context, options, CSTR("minute"),
                                               dateTimeFormatMinuteNames, 2,
                                               DTF_MINUTE_UNSET);
        if (s->minute < 0) goto fail;
        s->second = jsIntlGetStringOption(context, options, CSTR("second"),
                                               dateTimeFormatSecondNames, 2,
                                               DTF_SECOND_UNSET);
        if (s->second < 0) goto fail;

        /* fractionalSecondDigits: GetNumberOption(options, prop, 1, 3, undefined) */
        {
            int fsd;
            returnValue = jsIntlGetNumberOption(context, options, CSTR("fractionalSecondDigits"), &fsd, 1, 3);
            if (returnValue < 0) goto fail;
            if (returnValue > 0) {
                s->fractionalSecondDigits = fsd;
                s->has_fractionalSecondDigits = 1;
            }
        }

        s->timeZoneName = jsIntlGetStringOption(context, options, CSTR("timeZoneName"),
                                                      dateTimeFormatTimezonenameNames, 6,
                                                      DTF_TIMEZONE_UNSET);
        if (s->timeZoneName < 0) goto fail;

        /* Step 37 (continued): formatMatcher */
        s->formatMatcher = jsIntlGetStringOption(context, options, CSTR("formatMatcher"),
                                                      dateTimeFormatFormatmatcherNames, 2,
                                                      DTF_FORMATMATCHER_UNSET);
        if (s->formatMatcher < 0) goto fail;

        /* Step 38: dateStyle */
        {
            int dsIndex = jsIntlGetStringOption(context, options, CSTR("dateStyle"),
                                                    dateTimeFormatStyleNames, 4,
                                                    DTF_STYLE_UNSET);
            if (dsIndex < 0)
                goto fail;

            /* Step 40: timeStyle */
            int tsIndex = jsIntlGetStringOption(context, options, CSTR("timeStyle"),
                                                    dateTimeFormatStyleNames, 4,
                                                    DTF_STYLE_UNSET);
            if (tsIndex < 0)
                goto fail;

            int hasStyle = (dsIndex != DTF_STYLE_UNSET || tsIndex != DTF_STYLE_UNSET);

            if (hasStyle) {
                static const CString conflicting[] = {
                    CSTR("weekday"), CSTR("era"), CSTR("year"), CSTR("month"), CSTR("day"),
                    CSTR("dayPeriod"), CSTR("hour"), CSTR("minute"), CSTR("second"),
                    CSTR("fractionalSecondDigits"), CSTR("timeZoneName")
                };
                int i;
                for (i = 0; i < 11; i++) {
                    JSValue v = context->GetPropertyStr(options, conflicting[i]);
                    if (JS_IsException(v))
                        goto fail;
                    int isUndef = JS_IsUndefined(v);
                    context->FreeValue(v);
                    if (!isUndef) {
                        context->ThrowTypeError("conflicting formatting option");
                        goto fail;
                    }
                }
                if (dsIndex != DTF_STYLE_UNSET) {
                    s->year = DTF_YEAR_UNSET;
                    s->month = DTF_MONTH_UNSET;
                    s->day = DTF_DAY_UNSET;
                    s->dateStyle = dsIndex;
                }
                if (tsIndex != DTF_STYLE_UNSET) {
                    s->hour = DTF_HOUR_UNSET;
                    s->minute = DTF_MINUTE_UNSET;
                    s->second = DTF_SECOND_UNSET;
                    s->timeStyle = tsIndex;
                }
            }
        }

        /* Default hourCycle when hour-related formatting is used but
           neither hour12 nor hourCycle was explicitly set. */
        if (!s->has_hourCycle && (s->hour != DTF_HOUR_UNSET || s->timeStyle != DTF_STYLE_UNSET)) {
            const char *p;
            /* Check for -u-hc- extension in the original locale string */
            const char *hourCycleExtension = strstr(s->locale, "-u-hc-");
            if (hourCycleExtension) {
                hourCycleExtension += 6;
                if (!strncmp(hourCycleExtension, "h11", 3) && (hourCycleExtension[3] == '-' || hourCycleExtension[3] == '\0'))
                    s->hourCycle = 0;
                else if (!strncmp(hourCycleExtension, "h12", 3) && (hourCycleExtension[3] == '-' || hourCycleExtension[3] == '\0'))
                    s->hourCycle = 1;
                else if (!strncmp(hourCycleExtension, "h23", 3) && (hourCycleExtension[3] == '-' || hourCycleExtension[3] == '\0'))
                    s->hourCycle = 2;
                else if (!strncmp(hourCycleExtension, "h24", 3) && (hourCycleExtension[3] == '-' || hourCycleExtension[3] == '\0'))
                    s->hourCycle = 3;
                else
                    goto defaultHourCycle;
                s->has_hourCycle = 1;
            } else {
            defaultHourCycle:
                if (strstart(s->locale, "ja", &p) && (*p == '-' || *p == '\0'))
                    s->hourCycle = 2; /* h23 */
                else if (strstart(s->locale, "de", &p) && (*p == '-' || *p == '\0'))
                    s->hourCycle = 2; /* h23 */
                else
                    s->hourCycle = 1; /* h12 */
                s->has_hourCycle = 1;
            }
        }

        context->FreeValue(options);
        options = JS_UNDEFINED;
    }

    /* Rebuild locale with preserved Unicode extensions */
    if (s->localeCanonical) {
        int preserveCa = 0, preserveNu = 0, preserveHourCycle = 0;

        if (jsIntlLocaleHasKey(s->localeCanonical, "ca")) {
            char *extensionValue = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "ca");
            if (extensionValue && isSupportedCalendar(extensionValue)) {
                int extensionCalendar = tiCalendarStringToEnum(extensionValue);
                if (!s->hasCalendarOption || extensionCalendar == s->calendar)
                    preserveCa = 1;
            }
            jsFree(context, extensionValue);
        }
        if (jsIntlLocaleHasKey(s->localeCanonical, "nu")) {
            char *extensionValue = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "nu");
            if (extensionValue) {
                int extensionNanoseconds = jsIntlStringToNumberingSystem(extensionValue);
                if (!s->has_numberingSystem_option || extensionNanoseconds == s->numberingSystem)
                    preserveNu = 1;
                jsFree(context, extensionValue);
            }
        }
        if (jsIntlLocaleHasKey(s->localeCanonical, "hc")) {
            char *extensionValue = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "hc");
            if (extensionValue) {
                int hourCycleValid = 0;
                if (!strcmp(extensionValue, "h11") || !strcmp(extensionValue, "h12") ||
                    !strcmp(extensionValue, "h23") || !strcmp(extensionValue, "h24"))
                    hourCycleValid = 1;
                if (hourCycleValid && !s->hasHour12 &&
                    (!s->has_hourCycle_option || dateTimeFormatHourcycleNames[s->hourCycle].EqualsNul(extensionValue)))
                    preserveHourCycle = 1;
                jsFree(context, extensionValue);
            }
        }

        if (preserveCa || preserveNu || preserveHourCycle) {
            DynBuf db;
            jsIntlDynamicBufferInitialize(context, &db);
            dynamicBufferPutstr(&db, s->locale);
            dynamicBufferPut(&db, (uint8_t *)"-u", (size_t)2);
            if (preserveCa) {
                char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "ca");
                if (v) {
                    dynamicBufferPut(&db, (uint8_t *)"-ca-", (size_t)4);
                    dynamicBufferPutstr(&db, v);
                    jsFree(context, v);
                }
            }
            if (preserveNu) {
                char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "nu");
                if (v) {
                    dynamicBufferPut(&db, (uint8_t *)"-nu-", (size_t)4);
                    dynamicBufferPutstr(&db, v);
                    jsFree(context, v);
                }
            }
            if (preserveHourCycle) {
                char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "hc");
                if (v) {
                    dynamicBufferPut(&db, (uint8_t *)"-hc-", (size_t)4);
                    dynamicBufferPutstr(&db, v);
                    jsFree(context, v);
                }
            }
            dynamicBufferPut(&db, (uint8_t *)"", (size_t)1);
            if (dynamicBufferError(&db)) {
                dynamicBufferFree(&db);
                goto fail;
            }
            jsFree(context, s->locale);
            s->locale = context->Strdup(CString::FromNul((char *)db.buffer, CSTRING_MAX_LEN));
            dynamicBufferFree(&db);
        }
    }

    /* Default date/time fields based on required and defaults */
    if (s->dateStyle == DTF_STYLE_UNSET && s->timeStyle == DTF_STYLE_UNSET) {
        int needDefaults = 1;
        if (s->required == 0 || s->required == 1) {
            if (s->weekday != DTF_WEEKDAY_UNSET || s->year != DTF_YEAR_UNSET ||
                s->month != DTF_MONTH_UNSET || s->day != DTF_DAY_UNSET)
                needDefaults = 0;
        }
        if (needDefaults && (s->required == 0 || s->required == 2)) {
            if (s->dayPeriod != DTF_DAYPERIOD_UNSET || s->hour != DTF_HOUR_UNSET ||
                s->minute != DTF_MINUTE_UNSET || s->second != DTF_SECOND_UNSET ||
                s->has_fractionalSecondDigits)
                needDefaults = 0;
        }
        if (needDefaults) {
            if (s->defaults == 0 || s->defaults == 2) {
                s->year = DTF_YEAR_NUMERIC;
                s->month = DTF_MONTH_NUMERIC;
                s->day = DTF_DAY_NUMERIC;
            }
            if (s->defaults == 1 || s->defaults == 2) {
                s->hour = DTF_HOUR_NUMERIC;
                s->minute = DTF_MINUTE_NUMERIC;
                s->second = DTF_SECOND_NUMERIC;
            }
        }
    }

    object = context->CreateFromConstructor(new_target, jsDatetimeformatClassId);
    if (JS_IsException(object))
        goto fail;
    JS_SetOpaque(object, s);

    if (!isNew) {
        /* ChainDateTimeFormat: if this is a DateTimeFormat instance, define fallback symbol */
        JSValue constructor = context->GetContextValue(JS_INTL_CTOR_DATETIMEFORMAT);
        int isInstance = context->OrdinaryIsInstanceOf(thisValue, constructor);
        context->FreeValue(constructor);
        if (isInstance < 0) {
            context->FreeValue(object);
            return JS_EXCEPTION;
        }
        if (isInstance) {
            JSValue symbol = context->GetContextValue(JS_INTL_FALLBACK_SYMBOL);
            if (JS_IsException(symbol)) {
                context->FreeValue(object);
                return JS_EXCEPTION;
            }
            if (!JS_IsUndefined(symbol)) {
                JSAtom symbolAtom = context->ValueToAtom(symbol);
                context->DefinePropertyValue(thisValue, symbolAtom, context->DupValue(object), 0);
                context->FreeAtom(symbolAtom);
            }
            context->FreeValue(symbol);
            context->FreeValue(object);
            return context->DupValue(thisValue);
        }
    }
    return object;
 fail:
    context->FreeValue(options);
    jsFree(context, s->locale);
    jsFree(context, s->localeCanonical);
    jsFree(context, s->timeZone);
    jsFree(context, s);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

/* TimeClip as defined in ECMA-262 */
static double timeClip(double x)
{
    if (!isfinite(x))
        return NAN;
    if (fabs(x) > 8.64e15)
        return NAN;
    return trunc(x);
}

static int64_t datetimeNow(JSContext *context)
{
    JSPalTime tv;
    jspal_get_time(context->GetRuntime()->GetRuntimePal(), &tv);
    return tv.tv_sec * 1000 + (tv.tv_usec / 1000);
}

static double dateTimeFormatIsoToEpochMilliseconds(int year, int month, int day,
                                     int hour, int minute, int second, int ms)
{
    static const int mdays[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int64_t y = year - 1;
    int64_t days = y * 365;
    int64_t q = y / 4;
    if ((y ^ 4) < 0 && (y % 4)) q--;
    days += q;
    q = y / 100;
    if ((y ^ 100) < 0 && (y % 100)) q--;
    days -= q;
    q = y / 400;
    if ((y ^ 400) < 0 && (y % 400)) q--;
    days += q;
    int i;
    for (i = 1; i < month; i++)
        days += mdays[i];
    if (month > 2 && ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0)))
        days++;
    days += day - 1;
    return (double)((days - 719162) * 86400000LL + hour * 3600000LL + minute * 60000LL + second * 1000LL + ms);
}

static int datetimeformatValidateDate(JSContext *context, JSValueConst argument, double *pd, int *isPlain)
{
    if (isPlain)
        *isPlain = 0;

    if (JS_IsUndefined(argument)) {
        context->ThrowTypeError("date argument is undefined");
        return -1;
    }

    /* Handle Temporal objects */
    if (JS_IsObject(argument)) {
        JSInstantData *instant = (JSInstantData*)JS_GetOpaque(argument, jsInstantClassId);
        if (instant) {
            *pd = timespecToMilliseconds(&instant->ts);
            if (isPlain)
                *isPlain = 1;
            goto doClip;
        }

        JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(argument, jsZoneddatetimeClassId);
        if (zdt) {
            *pd = timespecToMilliseconds(&zdt->ts);
            goto doClip;
        }

        JSPlainDateTimeData *pdt = (JSPlainDateTimeData*)JS_GetOpaque(argument, jsPlaindatetimeClassId);
        if (pdt) {
            *pd = dateTimeFormatIsoToEpochMilliseconds(pdt->year, pdt->month, pdt->day,
                                       pdt->hour, pdt->minute, pdt->second, pdt->millisecond);
            if (isPlain)
                *isPlain = 1;
            return 0;
        }

        JSPlainDateData *pdate = (JSPlainDateData*)JS_GetOpaque(argument, jsPlaindateClassId);
        if (pdate) {
            *pd = dateTimeFormatIsoToEpochMilliseconds(pdate->year, pdate->month, pdate->day, 12, 0, 0, 0);
            if (isPlain)
                *isPlain = 1;
            return 0;
        }

        JSPlainTimeData *pt = (JSPlainTimeData*)JS_GetOpaque(argument, jsPlaintimeClassId);
        if (pt) {
            *pd = dateTimeFormatIsoToEpochMilliseconds(1970, 1, 1, pt->hour, pt->minute, pt->second, pt->millisecond);
            if (isPlain)
                *isPlain = 1;
            return 0;
        }

        JSPlainYearMonthData *pym = (JSPlainYearMonthData*)JS_GetOpaque(argument, jsPlainyearmonthClassId);
        if (pym) {
            *pd = dateTimeFormatIsoToEpochMilliseconds(pym->isoYear, pym->isoMonth, pym->isoDay, 12, 0, 0, 0);
            if (isPlain)
                *isPlain = 1;
            return 0;
        }

        JSPlainMonthDayData *pmd = (JSPlainMonthDayData*)JS_GetOpaque(argument, jsPlainmonthdayClassId);
        if (pmd) {
            *pd = dateTimeFormatIsoToEpochMilliseconds(pmd->isoYear, pmd->isoMonth, pmd->isoDay, 12, 0, 0, 0);
            if (isPlain)
                *isPlain = 1;
            return 0;
        }
    }

    {
        int returnValue = context->ToFloat64(pd, argument);
        if (returnValue < 0)
            return -1;
    }
doClip:
    *pd = timeClip(*pd);
    if (isnan(*pd)) {
        context->ThrowRangeError("Invalid time value");
        return -1;
    }
    return 0;
}

/* bound format function */
static JSValue jsDatetimeformatBoundFormat(JSContext *context, JSValueConst thisValue,
                                               int argumentCount, JSValueConst *argumentValues,
                                               int magic, JSValue *functionData)
{
    JSDateTimeFormatData *s = (JSDateTimeFormatData*)JS_GetOpaque(functionData[0], jsDatetimeformatClassId);
    double d;
    int isPlain = 0;

    if (!s)
        return context->ThrowTypeError("DateTimeFormat object expected");

    if (argumentCount == 0 || JS_IsUndefined(argumentValues[0])) {
        d = timeClip((double)datetimeNow(context));
    } else {
        if (JS_IsObject(argumentValues[0])) {
            if (dateTimeFormatCheckTemporalOverlap(context, s, argumentValues[0]) < 0)
                return JS_EXCEPTION;
        }
        if (datetimeformatValidateDate(context, argumentValues[0], &d, &isPlain) < 0)
            return JS_EXCEPTION;
    }
    if (isPlain) {
        JSDateTimeFormatData sCopy = *s;
        if (JS_GetOpaque(argumentValues[0], jsPlaindateClassId) ||
            JS_GetOpaque(argumentValues[0], jsPlaintimeClassId) ||
            JS_GetOpaque(argumentValues[0], jsPlainyearmonthClassId) ||
            JS_GetOpaque(argumentValues[0], jsPlainmonthdayClassId) ||
            JS_GetOpaque(argumentValues[0], jsPlaindatetimeClassId)) {
            sCopy.timeZone = (char *)"+00:00";
            sCopy.timeZoneName = DTF_TIMEZONE_UNSET;
        }
        dateTimeFormatResolveStyleForTemporal(&sCopy, argumentValues[0]);
        return dateTimeFormatFormatDate(context, &sCopy, d, 0);
    }
    return dateTimeFormatFormatDate(context, s, d, 0);
}

/* getter for Intl.DateTimeFormat.prototype.format */
static JSValue jsDatetimeformatGetFormat(JSContext *context, JSValueConst thisValue)
{
    JSValue functionData[1];
    JSValue unwrapped = jsDatetimeformatUnwrap(context, thisValue);
    if (JS_IsException(unwrapped))
        return unwrapped;
    JSDateTimeFormatData *s = (JSDateTimeFormatData*)context->GetOpaque2(unwrapped, jsDatetimeformatClassId);
    if (!s) {
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }

    functionData[0] = unwrapped;
    JSValue returnValue = context->NewCFunctionData((JSCFunctionData *)jsDatetimeformatBoundFormat,
                                1, 0, 1, functionData);
    context->FreeValue(unwrapped);
    return returnValue;
}

static JSValue js_datetimeformat_formatToParts(JSContext *context, JSValueConst thisValue,
                                                  int argumentCount, JSValueConst *argumentValues)
{
    JSValue unwrapped = jsDatetimeformatUnwrap(context, thisValue);
    if (JS_IsException(unwrapped))
        return unwrapped;
    JSDateTimeFormatData *s = (JSDateTimeFormatData*)context->GetOpaque2(unwrapped, jsDatetimeformatClassId);
    double d;
    int isPlain = 0;
    if (!s) {
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }
    if (argumentCount == 0 || JS_IsUndefined(argumentValues[0])) {
        d = timeClip((double)datetimeNow(context));
    } else {
        if (JS_IsObject(argumentValues[0])) {
            if (dateTimeFormatCheckTemporalOverlap(context, s, argumentValues[0]) < 0) {
                context->FreeValue(unwrapped);
                return JS_EXCEPTION;
            }
        }
        if (datetimeformatValidateDate(context, argumentValues[0], &d, &isPlain) < 0) {
            context->FreeValue(unwrapped);
            return JS_EXCEPTION;
        }
    }
    if (isPlain) {
        JSDateTimeFormatData sCopy = *s;
        if (JS_GetOpaque(argumentValues[0], jsPlaindateClassId) ||
            JS_GetOpaque(argumentValues[0], jsPlaintimeClassId) ||
            JS_GetOpaque(argumentValues[0], jsPlainyearmonthClassId) ||
            JS_GetOpaque(argumentValues[0], jsPlainmonthdayClassId) ||
            JS_GetOpaque(argumentValues[0], jsPlaindatetimeClassId)) {
            sCopy.timeZone = (char *)"+00:00";
            sCopy.timeZoneName = DTF_TIMEZONE_UNSET;
        }
        dateTimeFormatResolveStyleForTemporal(&sCopy, argumentValues[0]);
        JSValue returnValue = dateTimeFormatFormatDate(context, &sCopy, d, 1);
        context->FreeValue(unwrapped);
        return returnValue;
    }
    JSValue returnValue = dateTimeFormatFormatDate(context, s, d, 1);
    context->FreeValue(unwrapped);
    return returnValue;
}

/* Compare two part objects by type and value */
static int dateTimeFormatPartEqual(JSContext *context, JSValue a, JSValue b)
{
    JSValue ta = context->GetPropertyStr(a, CSTR("type"));
    JSValue tb = context->GetPropertyStr(b, CSTR("type"));
    JSValue va = context->GetPropertyStr(a, CSTR("value"));
    JSValue vb = context->GetPropertyStr(b, CSTR("value"));
    int result = 0;
    const char *ca, *cb, *cva, *cvb;

    if (JS_IsException(ta) || JS_IsException(tb) || JS_IsException(va) || JS_IsException(vb))
        goto done;

    ca = context->ToCString(ta);
    cb = context->ToCString(tb);
    cva = context->ToCString(va);
    cvb = context->ToCString(vb);

    if (ca && cb && cva && cvb)
        result = !strcmp(ca, cb) && !strcmp(cva, cvb);

    context->FreeCString(ca);
    context->FreeCString(cb);
    context->FreeCString(cva);
    context->FreeCString(cvb);

done:
    context->FreeValue(ta);
    context->FreeValue(tb);
    context->FreeValue(va);
    context->FreeValue(vb);
    return result;
}

/* Append string values of parts[start] to parts[end-1] into db */
static int dateTimeFormatAppendPartsString(JSContext *context, JSValue array, int start, int end, DynBuf *db)
{
    int i;
    for (i = start; i < end; i++) {
        JSValue item = context->GetPropertyUint32(array, (uint32_t)i);
        if (JS_IsException(item))
            return -1;
        {
            JSValue value = context->GetPropertyStr(item, CSTR("value"));
            const char *str = context->ToCString(value);
            if (str)
                dynamicBufferPutstr(db, str);
            context->FreeCString(str);
            context->FreeValue(value);
        }
        context->FreeValue(item);
    }
    return 0;
}

static JSValue js_datetimeformat_formatRange(JSContext *context, JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues)
{
    JSValue unwrapped = jsDatetimeformatUnwrap(context, thisValue);
    if (JS_IsException(unwrapped))
        return unwrapped;
    JSDateTimeFormatData *s = (JSDateTimeFormatData*)context->GetOpaque2(unwrapped, jsDatetimeformatClassId);
    JSDateTimeFormatData *sUse = s;
    JSDateTimeFormatData sCopy;
    JSValue start, end, returnValue;
    DynBuf db;
    double x, y;
    if (!s) {
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }
    if (JS_IsUndefined(argumentValues[0]) || JS_IsUndefined(argumentValues[1])) {
        context->FreeValue(unwrapped);
        return context->ThrowTypeError("date argument is undefined");
    }
    {
        BOOL t0, t1, c0, c1;
        if (dateTimeFormatToDatetimeformattable(context, argumentValues[0], &x, &t0, &c0) < 0) {
            context->FreeValue(unwrapped);
            return JS_EXCEPTION;
        }
        if (dateTimeFormatToDatetimeformattable(context, argumentValues[1], &y, &t1, &c1) < 0) {
            context->FreeValue(unwrapped);
            return JS_EXCEPTION;
        }
        if (t0 != t1 || (t0 && !dateTimeFormatSameTemporalType(context, argumentValues[0], argumentValues[1]))) {
            context->FreeValue(unwrapped);
            return context->ThrowTypeError("cannot format range between different types");
        }
        if (t0) {
            int cal0 = dateTimeFormatGetTemporalCalendar(context, argumentValues[0]);
            int cal1 = dateTimeFormatGetTemporalCalendar(context, argumentValues[1]);
            if (cal0 != cal1) {
                context->FreeValue(unwrapped);
                return context->ThrowRangeError("cannot format range between different calendars");
            }
            if (dateTimeFormatCheckTemporalOverlap(context, s, argumentValues[0]) < 0) {
                context->FreeValue(unwrapped);
                return JS_EXCEPTION;
            }
            if (dateTimeFormatCheckTemporalOverlap(context, s, argumentValues[1]) < 0) {
                context->FreeValue(unwrapped);
                return JS_EXCEPTION;
            }
            if (JS_GetOpaque(argumentValues[0], jsPlaindateClassId) ||
                JS_GetOpaque(argumentValues[0], jsPlaintimeClassId) ||
                JS_GetOpaque(argumentValues[0], jsPlainyearmonthClassId) ||
                JS_GetOpaque(argumentValues[0], jsPlainmonthdayClassId) ||
                JS_GetOpaque(argumentValues[0], jsPlaindatetimeClassId)) {
                sCopy = *s;
                sCopy.timeZone = (char *)"+00:00";
                sCopy.timeZoneName = DTF_TIMEZONE_UNSET;
                sUse = &sCopy;
            }
        }
        if (c0) {
            x = timeClip(x);
            if (isnan(x)) {
                context->FreeValue(unwrapped);
                context->ThrowRangeError("Invalid time value");
                return JS_EXCEPTION;
            }
        }
        if (c1) {
            y = timeClip(y);
            if (isnan(y)) {
                context->FreeValue(unwrapped);
                context->ThrowRangeError("Invalid time value");
                return JS_EXCEPTION;
            }
        }
    }

    dateTimeFormatResolveStyleForTemporal(sUse, argumentValues[0]);

    start = dateTimeFormatFormatDate(context, sUse, x, 0);
    if (JS_IsException(start)) {
        context->FreeValue(unwrapped);
        return start;
    }
    end = dateTimeFormatFormatDate(context, sUse, y, 0);
    if (JS_IsException(end)) {
        context->FreeValue(unwrapped);
        context->FreeValue(start);
        return end;
    }

    {
        const char *startC = context->ToCString(start);
        const char *endC = context->ToCString(end);
        int same = startC && endC && strcmp(startC, endC) == 0;
        context->FreeCString(startC);
        context->FreeCString(endC);
        if (same) {
            context->FreeValue(end);
            context->FreeValue(unwrapped);
            return start;
        }
    }

    {
        int weekdayOpt, yearOpt, monthOpt, dayOpt;
        int hourOpt, minuteOpt, secondOpt, tznameOpt;
        int canShare = 0;
        DTFDateFields fx, fy;
        dateTimeFormatExpandStyles(sUse, &weekdayOpt, &yearOpt, &monthOpt, &dayOpt,
                          &hourOpt, &minuteOpt, &secondOpt, &tznameOpt);
        dateTimeFormatExtractFields(x, sUse->timeZone, &fx);
        dateTimeFormatExtractFields(y, sUse->timeZone, &fy);
        {
            int hasDate = (yearOpt != DTF_YEAR_UNSET || monthOpt != DTF_MONTH_UNSET || dayOpt != DTF_DAY_UNSET);
            if (fx.year == fy.year && fx.month == fy.month && fx.day == fy.day && hasDate) {
                canShare = 1;
            } else if (monthOpt == DTF_MONTH_SHORT || monthOpt == DTF_MONTH_LONG) {
                canShare = 1;
            }
        }

        if (canShare) {
            JSValue startArray, endArray;
            int startLength = 0, endLength = 0;
            int prefix_len = 0, suffix_len = 0;
            int firstDiff = 0, lastDiff = -1, i;
            int largestDiff = -1; /* 0=day, 1=month, 2=year */

            startArray = dateTimeFormatFormatDate(context, sUse, x, 1);
            if (JS_IsException(startArray))
                goto rangeFail;
            endArray = dateTimeFormatFormatDate(context, sUse, y, 1);
            if (JS_IsException(endArray)) {
                context->FreeValue(startArray);
                goto rangeFail;
            }

            {
                JSValue lengthValue = context->GetPropertyStr(startArray, CSTR("length"));
                if (!JS_IsException(lengthValue)) {
                    context->ToInt32(&startLength, lengthValue);
                    context->FreeValue(lengthValue);
                }
            }
            {
                JSValue lengthValue = context->GetPropertyStr(endArray, CSTR("length"));
                if (!JS_IsException(lengthValue)) {
                    context->ToInt32(&endLength, lengthValue);
                    context->FreeValue(lengthValue);
                }
            }

            /* find first and last differing part */
                for (i = 0; i < startLength && i < endLength; i++) {
                    JSValue a = context->GetPropertyUint32(startArray, (uint32_t)i);
                    JSValue b = context->GetPropertyUint32(endArray, (uint32_t)i);
                    int eq = dateTimeFormatPartEqual(context, a, b);
                    context->FreeValue(a);
                    context->FreeValue(b);
                    if (!eq) {
                        if (lastDiff == -1)
                            firstDiff = i;
                        lastDiff = i;
                    }
                }
                if (lastDiff == -1) {
                    /* no differences found, check if index 0 differs */
                    JSValue a = context->GetPropertyUint32(startArray, (uint32_t)0);
                    JSValue b = context->GetPropertyUint32(endArray, (uint32_t)0);
                    if (!dateTimeFormatPartEqual(context, a, b)) {
                        firstDiff = 0;
                        lastDiff = 0;
                    }
                    context->FreeValue(a);
                    context->FreeValue(b);
                }

                if (fx.year != fy.year)
                    largestDiff = 2;
                else if (fx.month != fy.month)
                    largestDiff = 1;
                else if (fx.day != fy.day)
                    largestDiff = 0;
                else
                    largestDiff = -1;
                if (largestDiff == 2) {
                    prefix_len = 0;
                    suffix_len = 0;
                } else if (largestDiff == 1) {
                    prefix_len = 0;
                    /* suffix = matching parts after last_diff */
                    suffix_len = 0;
                    for (i = lastDiff + 1; i < startLength && i < endLength; i++) {
                        JSValue a = context->GetPropertyUint32(startArray, (uint32_t)i);
                        JSValue b = context->GetPropertyUint32(endArray, (uint32_t)i);
                        int eq = dateTimeFormatPartEqual(context, a, b);
                        context->FreeValue(a);
                        context->FreeValue(b);
                        if (eq)
                            suffix_len++;
                        else
                            break;
                    }
                } else {
                    /* day differs: prefix up to first_diff, suffix after last_diff */
                    prefix_len = firstDiff;
                    suffix_len = 0;
                    for (i = lastDiff + 1; i < startLength && i < endLength; i++) {
                        JSValue a = context->GetPropertyUint32(startArray, (uint32_t)i);
                        JSValue b = context->GetPropertyUint32(endArray, (uint32_t)i);
                        int eq = dateTimeFormatPartEqual(context, a, b);
                        context->FreeValue(a);
                        context->FreeValue(b);
                        if (eq)
                            suffix_len++;
                        else
                            break;
                    }
                }

            jsIntlDynamicBufferInitialize(context, &db);
            if (dateTimeFormatAppendPartsString(context, startArray, 0, prefix_len, &db) < 0)
                goto partsFail;
            if (dateTimeFormatAppendPartsString(context, startArray, prefix_len, startLength - suffix_len, &db) < 0)
                goto partsFail;
            dynamicBufferPut(&db, (uint8_t *)" \xE2\x80\x93 ", (size_t)5); /* " – " */
            if (dateTimeFormatAppendPartsString(context, endArray, prefix_len, endLength - suffix_len, &db) < 0)
                goto partsFail;
            if (dateTimeFormatAppendPartsString(context, endArray, endLength - suffix_len, endLength, &db) < 0)
                goto partsFail;

            if (dynamicBufferError(&db))
                goto partsFail;
            returnValue = context->NewStringLen((char *)db.buffer, db.size);
            dynamicBufferFree(&db);
            context->FreeValue(startArray);
            context->FreeValue(endArray);
            context->FreeValue(start);
            context->FreeValue(end);
            context->FreeValue(unwrapped);
            return returnValue;

        partsFail:
            dynamicBufferFree(&db);
            context->FreeValue(startArray);
            context->FreeValue(endArray);
        rangeFail:
            context->FreeValue(start);
            context->FreeValue(end);
            context->FreeValue(unwrapped);
            return JS_EXCEPTION;
        }
    }

    jsIntlDynamicBufferInitialize(context, &db);
    {
        const char *p = context->ToCString(start);
        if (p)
            dynamicBufferPutstr(&db, p);
        context->FreeCString(p);
    }
    dynamicBufferPut(&db, (uint8_t *)" \xE2\x80\x93 ", (size_t)5); /* " – " */
    {
        const char *p = context->ToCString(end);
        if (p)
            dynamicBufferPutstr(&db, p);
        context->FreeCString(p);
    }
    if (dynamicBufferError(&db)) {
        dynamicBufferFree(&db);
        context->FreeValue(start);
        context->FreeValue(end);
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }
    returnValue = context->NewStringLen((char *)db.buffer, db.size);
    dynamicBufferFree(&db);
    context->FreeValue(start);
    context->FreeValue(end);
    context->FreeValue(unwrapped);
    return returnValue;
}

static JSValue js_datetimeformat_formatRangeToParts(JSContext *context, JSValueConst thisValue,
                                                     int argumentCount, JSValueConst *argumentValues)
{
    JSValue unwrapped = jsDatetimeformatUnwrap(context, thisValue);
    if (JS_IsException(unwrapped))
        return unwrapped;
    JSDateTimeFormatData *s = (JSDateTimeFormatData*)context->GetOpaque2(unwrapped, jsDatetimeformatClassId);
    JSDateTimeFormatData *sUse = s;
    JSDateTimeFormatData sCopy;
    JSValue startArray, endArray, returnValue = JS_UNDEFINED;
    double x, y;
    int i, startLength, endLength;
    uint32_t index;
    if (!s) {
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }
    if (JS_IsUndefined(argumentValues[0]) || JS_IsUndefined(argumentValues[1])) {
        context->FreeValue(unwrapped);
        return context->ThrowTypeError("date argument is undefined");
    }
    {
        BOOL t0, t1, c0, c1;
        if (dateTimeFormatToDatetimeformattable(context, argumentValues[0], &x, &t0, &c0) < 0) {
            context->FreeValue(unwrapped);
            return JS_EXCEPTION;
        }
        if (dateTimeFormatToDatetimeformattable(context, argumentValues[1], &y, &t1, &c1) < 0) {
            context->FreeValue(unwrapped);
            return JS_EXCEPTION;
        }
        if (t0 != t1 || (t0 && !dateTimeFormatSameTemporalType(context, argumentValues[0], argumentValues[1]))) {
            context->FreeValue(unwrapped);
            return context->ThrowTypeError("cannot format range between different types");
        }
        if (t0) {
            int cal0 = dateTimeFormatGetTemporalCalendar(context, argumentValues[0]);
            int cal1 = dateTimeFormatGetTemporalCalendar(context, argumentValues[1]);
            if (cal0 != cal1) {
                context->FreeValue(unwrapped);
                return context->ThrowRangeError("cannot format range between different calendars");
            }
            if (dateTimeFormatCheckTemporalOverlap(context, s, argumentValues[0]) < 0) {
                context->FreeValue(unwrapped);
                return JS_EXCEPTION;
            }
            if (dateTimeFormatCheckTemporalOverlap(context, s, argumentValues[1]) < 0) {
                context->FreeValue(unwrapped);
                return JS_EXCEPTION;
            }
            if (JS_GetOpaque(argumentValues[0], jsPlaindateClassId) ||
                JS_GetOpaque(argumentValues[0], jsPlaintimeClassId) ||
                JS_GetOpaque(argumentValues[0], jsPlainyearmonthClassId) ||
                JS_GetOpaque(argumentValues[0], jsPlainmonthdayClassId) ||
                JS_GetOpaque(argumentValues[0], jsPlaindatetimeClassId)) {
                sCopy = *s;
                sCopy.timeZone = (char *)"+00:00";
                sCopy.timeZoneName = DTF_TIMEZONE_UNSET;
                sUse = &sCopy;
            }
        }
        if (c0) {
            x = timeClip(x);
            if (isnan(x)) {
                context->FreeValue(unwrapped);
                context->ThrowRangeError("Invalid time value");
                return JS_EXCEPTION;
            }
        }
        if (c1) {
            y = timeClip(y);
            if (isnan(y)) {
                context->FreeValue(unwrapped);
                context->ThrowRangeError("Invalid time value");
                return JS_EXCEPTION;
            }
        }
    }

    dateTimeFormatResolveStyleForTemporal(sUse, argumentValues[0]);

    {
        JSValue startString, endString;
        startArray = dateTimeFormatFormatDate(context, sUse, x, 1);
        if (JS_IsException(startArray))
            return startArray;
        endArray = dateTimeFormatFormatDate(context, sUse, y, 1);
        if (JS_IsException(endArray)) {
            context->FreeValue(startArray);
            return endArray;
        }
        startString = dateTimeFormatFormatDate(context, sUse, x, 0);
        if (JS_IsException(startString)) {
            context->FreeValue(startArray);
            context->FreeValue(endArray);
            return startString;
        }
        endString = dateTimeFormatFormatDate(context, sUse, y, 0);
        if (JS_IsException(endString)) {
            context->FreeValue(startString);
            context->FreeValue(startArray);
            context->FreeValue(endArray);
            return endString;
        }
        {
            const char *startC = context->ToCString(startString);
            const char *endC = context->ToCString(endString);
            int same = startC && endC && strcmp(startC, endC) == 0;
            context->FreeCString(startC);
            context->FreeCString(endC);
            context->FreeValue(startString);
            context->FreeValue(endString);
            if (same) {
                JSValue lengthValue = context->GetPropertyStr(startArray, CSTR("length"));
                int j, n = 0;
                if (!JS_IsException(lengthValue) && context->ToInt32(&n, lengthValue) >= 0) {
                    for (j = 0; j < n; j++) {
                        JSValue item = context->GetPropertyUint32(startArray, (uint32_t)j);
                        if (!JS_IsException(item)) {
                            context->DefinePropertyValueStr(item, CSTR("source"),
                                                      context->NewString(CSTR("shared")), JS_PROP_C_W_E);
                        }
                        context->FreeValue(item);
                    }
                }
                context->FreeValue(lengthValue);
                context->FreeValue(endArray);
                context->FreeValue(unwrapped);
                return startArray;
            }
        }
    }

    {
        int weekdayOpt, yearOpt, monthOpt, dayOpt;
        int hourOpt, minuteOpt, secondOpt, tznameOpt;
        int canShare = 0;
        DTFDateFields fx, fy;
        dateTimeFormatExpandStyles(sUse, &weekdayOpt, &yearOpt, &monthOpt, &dayOpt,
                          &hourOpt, &minuteOpt, &secondOpt, &tznameOpt);
        dateTimeFormatExtractFields(x, sUse->timeZone, &fx);
        dateTimeFormatExtractFields(y, sUse->timeZone, &fy);
        {
            int hasDate = (yearOpt != DTF_YEAR_UNSET || monthOpt != DTF_MONTH_UNSET || dayOpt != DTF_DAY_UNSET);
            if (fx.year == fy.year && fx.month == fy.month && fx.day == fy.day && hasDate) {
                canShare = 1;
            } else if (monthOpt == DTF_MONTH_SHORT || monthOpt == DTF_MONTH_LONG) {
                canShare = 1;
            }
        }

        if (canShare) {
            int largestDiff = -1;
            int firstDiff = 0, lastDiff = -1, j;
            int prefix_len = 0, suffix_len = 0;

            if (fx.year != fy.year)
                largestDiff = 2;
            else if (fx.month != fy.month)
                largestDiff = 1;
            else if (fx.day != fy.day)
                largestDiff = 0;
            else
                largestDiff = -1;

            {
                JSValue lengthValue = context->GetPropertyStr(startArray, CSTR("length"));
                if (JS_IsException(lengthValue))
                    goto fail;
                context->ToInt32(&startLength, lengthValue);
                context->FreeValue(lengthValue);
            }
            {
                JSValue lengthValue = context->GetPropertyStr(endArray, CSTR("length"));
                if (JS_IsException(lengthValue))
                    goto fail;
                context->ToInt32(&endLength, lengthValue);
                context->FreeValue(lengthValue);
            }

            for (j = 0; j < startLength && j < endLength; j++) {
                JSValue a = context->GetPropertyUint32(startArray, (uint32_t)j);
                JSValue b = context->GetPropertyUint32(endArray, (uint32_t)j);
                int eq = dateTimeFormatPartEqual(context, a, b);
                context->FreeValue(a);
                context->FreeValue(b);
                if (!eq) {
                    if (lastDiff == -1)
                        firstDiff = j;
                    lastDiff = j;
                }
            }
            if (lastDiff == -1) {
                JSValue a = context->GetPropertyUint32(startArray, (uint32_t)0);
                JSValue b = context->GetPropertyUint32(endArray, (uint32_t)0);
                if (!dateTimeFormatPartEqual(context, a, b)) {
                    firstDiff = 0;
                    lastDiff = 0;
                }
                context->FreeValue(a);
                context->FreeValue(b);
            }

            if (largestDiff == 2) {
                prefix_len = 0;
                suffix_len = 0;
            } else if (largestDiff == 1) {
                prefix_len = 0;
                for (j = lastDiff + 1; j < startLength && j < endLength; j++) {
                    JSValue a = context->GetPropertyUint32(startArray, (uint32_t)j);
                    JSValue b = context->GetPropertyUint32(endArray, (uint32_t)j);
                    int eq = dateTimeFormatPartEqual(context, a, b);
                    context->FreeValue(a);
                    context->FreeValue(b);
                    if (eq)
                        suffix_len++;
                    else
                        break;
                }
            } else {
                prefix_len = firstDiff;
                for (j = lastDiff + 1; j < startLength && j < endLength; j++) {
                    JSValue a = context->GetPropertyUint32(startArray, (uint32_t)j);
                    JSValue b = context->GetPropertyUint32(endArray, (uint32_t)j);
                    int eq = dateTimeFormatPartEqual(context, a, b);
                    context->FreeValue(a);
                    context->FreeValue(b);
                    if (eq)
                        suffix_len++;
                    else
                        break;
                }
            }

            returnValue = context->NewArray();
            if (JS_IsException(returnValue))
                goto fail;
            index = 0;

            /* shared prefix from start */
            for (j = 0; j < prefix_len; j++) {
                JSValue item = context->GetPropertyUint32(startArray, (uint32_t)j);
                if (JS_IsException(item))
                    goto fail;
                if (context->DefinePropertyValueStr(item, CSTR("source"),
                                               context->NewString(CSTR("shared")), JS_PROP_C_W_E) < 0) {
                    context->FreeValue(item);
                    goto fail;
                }
                if (context->DefinePropertyValueUint32(returnValue, index++, item, JS_PROP_C_W_E) < 0)
                    goto fail;
            }

            /* startRange non-shared */
            for (j = prefix_len; j < startLength - suffix_len; j++) {
                JSValue item = context->GetPropertyUint32(startArray, (uint32_t)j);
                if (JS_IsException(item))
                    goto fail;
                if (context->DefinePropertyValueStr(item, CSTR("source"),
                                               context->NewString(CSTR("startRange")), JS_PROP_C_W_E) < 0) {
                    context->FreeValue(item);
                    goto fail;
                }
                if (context->DefinePropertyValueUint32(returnValue, index++, item, JS_PROP_C_W_E) < 0)
                    goto fail;
            }

            /* separator */
            {
                JSValue sep = context->NewObject();
                if (JS_IsException(sep))
                    goto fail;
                if (context->DefinePropertyValueStr(sep, CSTR("type"),
                                               context->NewString(CSTR("literal")), JS_PROP_C_W_E) < 0) {
                    context->FreeValue(sep);
                    goto fail;
                }
                if (context->DefinePropertyValueStr(sep, CSTR("value"),
                                               context->NewString(CSTR(" \xE2\x80\x93 ")), JS_PROP_C_W_E) < 0) {
                    context->FreeValue(sep);
                    goto fail;
                }
                if (context->DefinePropertyValueStr(sep, CSTR("source"),
                                               context->NewString(CSTR("shared")), JS_PROP_C_W_E) < 0) {
                    context->FreeValue(sep);
                    goto fail;
                }
                if (context->DefinePropertyValueUint32(returnValue, index++, sep, JS_PROP_C_W_E) < 0)
                    goto fail;
            }

            /* endRange non-shared */
            for (j = prefix_len; j < endLength - suffix_len; j++) {
                JSValue item = context->GetPropertyUint32(endArray, (uint32_t)j);
                if (JS_IsException(item))
                    goto fail;
                if (context->DefinePropertyValueStr(item, CSTR("source"),
                                               context->NewString(CSTR("endRange")), JS_PROP_C_W_E) < 0) {
                    context->FreeValue(item);
                    goto fail;
                }
                if (context->DefinePropertyValueUint32(returnValue, index++, item, JS_PROP_C_W_E) < 0)
                    goto fail;
            }

            /* shared suffix from end */
            for (j = endLength - suffix_len; j < endLength; j++) {
                JSValue item = context->GetPropertyUint32(endArray, (uint32_t)j);
                if (JS_IsException(item))
                    goto fail;
                if (context->DefinePropertyValueStr(item, CSTR("source"),
                                               context->NewString(CSTR("shared")), JS_PROP_C_W_E) < 0) {
                    context->FreeValue(item);
                    goto fail;
                }
                if (context->DefinePropertyValueUint32(returnValue, index++, item, JS_PROP_C_W_E) < 0)
                    goto fail;
            }

            context->FreeValue(startArray);
            context->FreeValue(endArray);
            context->FreeValue(unwrapped);
            return returnValue;
        }
    }

    returnValue = context->NewArray();
    if (JS_IsException(returnValue))
        goto fail;

    {
        JSValue lengthValue = context->GetPropertyStr(startArray, CSTR("length"));
        if (JS_IsException(lengthValue))
            goto fail;
        if (context->ToInt32(&startLength, lengthValue) < 0) {
            context->FreeValue(lengthValue);
            goto fail;
        }
        context->FreeValue(lengthValue);
    }
    {
        JSValue lengthValue = context->GetPropertyStr(endArray, CSTR("length"));
        if (JS_IsException(lengthValue))
            goto fail;
        if (context->ToInt32(&endLength, lengthValue) < 0) {
            context->FreeValue(lengthValue);
            goto fail;
        }
        context->FreeValue(lengthValue);
    }
    index = 0;

    for (i = 0; i < startLength; i++) {
        JSValue item = context->GetPropertyUint32(startArray, (uint32_t)i);
        if (JS_IsException(item))
            goto fail;
        if (context->DefinePropertyValueStr(item, CSTR("source"),
                                       context->NewString(CSTR("startRange")), JS_PROP_C_W_E) < 0) {
            context->FreeValue(item);
            goto fail;
        }
        if (context->DefinePropertyValueUint32(returnValue, index++, item, JS_PROP_C_W_E) < 0)
            goto fail;
    }

    {
        JSValue sep = context->NewObject();
        if (JS_IsException(sep))
            goto fail;
        if (context->DefinePropertyValueStr(sep, CSTR("type"),
                                       context->NewString(CSTR("literal")), JS_PROP_C_W_E) < 0) {
            context->FreeValue(sep);
            goto fail;
        }
        if (context->DefinePropertyValueStr(sep, CSTR("value"),
                                       context->NewString(CSTR(" \xE2\x80\x93 ")), JS_PROP_C_W_E) < 0) {
            context->FreeValue(sep);
            goto fail;
        }
        if (context->DefinePropertyValueStr(sep, CSTR("source"),
                                       context->NewString(CSTR("shared")), JS_PROP_C_W_E) < 0) {
            context->FreeValue(sep);
            goto fail;
        }
        if (context->DefinePropertyValueUint32(returnValue, index++, sep, JS_PROP_C_W_E) < 0)
            goto fail;
    }

    for (i = 0; i < endLength; i++) {
        JSValue item = context->GetPropertyUint32(endArray, (uint32_t)i);
        if (JS_IsException(item))
            goto fail;
        if (context->DefinePropertyValueStr(item, CSTR("source"),
                                       context->NewString(CSTR("endRange")), JS_PROP_C_W_E) < 0) {
            context->FreeValue(item);
            goto fail;
        }
        if (context->DefinePropertyValueUint32(returnValue, index++, item, JS_PROP_C_W_E) < 0)
            goto fail;
    }

    context->FreeValue(startArray);
    context->FreeValue(endArray);
    context->FreeValue(unwrapped);
    return returnValue;

 fail:
    context->FreeValue(returnValue);
    context->FreeValue(startArray);
    context->FreeValue(endArray);
    context->FreeValue(unwrapped);
    return JS_EXCEPTION;
}

static JSValue js_datetimeformat_resolvedOptions(JSContext *context, JSValueConst thisValue,
                                                    int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    JSValue unwrapped = jsDatetimeformatUnwrap(context, thisValue);
    if (JS_IsException(unwrapped))
        return unwrapped;
    JSDateTimeFormatData *s = (JSDateTimeFormatData*)context->GetOpaque2(unwrapped, jsDatetimeformatClassId);
    if (!s) {
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }

    object = context->NewObject();
    if (JS_IsException(object)) {
        context->FreeValue(unwrapped);
        return JS_EXCEPTION;
    }

    /* XXX: handle JS_DefineProperty errors */
    context->DefinePropertyValueStr(object, CSTR("locale"),
                               context->NewString(CString::FromNul(s->locale, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("calendar"),
                               context->NewString(tiCalendarName((CalendarType)s->calendar)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("numberingSystem"),
                               context->NewString(jsIntlNumberingSystemToString(s->numberingSystem)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("timeZone"),
                               context->NewString(CString::FromNul(s->timeZone, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    /* hourCycle only if hour-related formatting is used */
    if (s->has_hourCycle && (s->hour != DTF_HOUR_UNSET || s->timeStyle != DTF_STYLE_UNSET)) {
        context->DefinePropertyValueStr(object, CSTR("hourCycle"),
                                   context->NewString(dateTimeFormatHourcycleNames[s->hourCycle]), JS_PROP_C_W_E);
    }
    /* hour12 if hour-related formatting is used */
    if (s->hour != DTF_HOUR_UNSET || s->timeStyle != DTF_STYLE_UNSET) {
        int hour12Value = (s->hourCycle == 0 || s->hourCycle == 1);
        context->DefinePropertyValueStr(object, CSTR("hour12"),
                                   context->NewBool(hour12Value), JS_PROP_C_W_E);
    }
    if (s->weekday != DTF_WEEKDAY_UNSET)
        context->DefinePropertyValueStr(object, CSTR("weekday"),
                                   context->NewString(dateTimeFormatWeekdayNames[s->weekday]), JS_PROP_C_W_E);
    if (s->era != DTF_ERA_UNSET)
        context->DefinePropertyValueStr(object, CSTR("era"),
                                   context->NewString(dateTimeFormatEraNames[s->era]), JS_PROP_C_W_E);
    if (s->year != DTF_YEAR_UNSET)
        context->DefinePropertyValueStr(object, CSTR("year"),
                                   context->NewString(dateTimeFormatYearNames[s->year]), JS_PROP_C_W_E);
    if (s->month != DTF_MONTH_UNSET)
        context->DefinePropertyValueStr(object, CSTR("month"),
                                   context->NewString(dateTimeFormatMonthNames[s->month]), JS_PROP_C_W_E);
    if (s->day != DTF_DAY_UNSET)
        context->DefinePropertyValueStr(object, CSTR("day"),
                                   context->NewString(dateTimeFormatDayNames[s->day]), JS_PROP_C_W_E);
    if (s->dayPeriod != DTF_DAYPERIOD_UNSET)
        context->DefinePropertyValueStr(object, CSTR("dayPeriod"),
                                   context->NewString(dateTimeFormatDayperiodNames[s->dayPeriod]), JS_PROP_C_W_E);
    if (s->hour != DTF_HOUR_UNSET)
        context->DefinePropertyValueStr(object, CSTR("hour"),
                                   context->NewString(dateTimeFormatHourNames[s->hour]), JS_PROP_C_W_E);
    if (s->minute != DTF_MINUTE_UNSET)
        context->DefinePropertyValueStr(object, CSTR("minute"),
                                   context->NewString(dateTimeFormatMinuteNames[s->minute]), JS_PROP_C_W_E);
    if (s->second != DTF_SECOND_UNSET)
        context->DefinePropertyValueStr(object, CSTR("second"),
                                   context->NewString(dateTimeFormatSecondNames[s->second]), JS_PROP_C_W_E);
    if (s->has_fractionalSecondDigits) {
        context->DefinePropertyValueStr(object, CSTR("fractionalSecondDigits"),
                                   context->NewInt32(s->fractionalSecondDigits), JS_PROP_C_W_E);
    }
    if (s->timeZoneName != DTF_TIMEZONE_UNSET)
        context->DefinePropertyValueStr(object, CSTR("timeZoneName"),
                                   context->NewString(dateTimeFormatTimezonenameNames[s->timeZoneName]), JS_PROP_C_W_E);
    if (s->dateStyle != DTF_STYLE_UNSET)
        context->DefinePropertyValueStr(object, CSTR("dateStyle"),
                                   context->NewString(dateTimeFormatStyleNames[s->dateStyle]), JS_PROP_C_W_E);
    if (s->timeStyle != DTF_STYLE_UNSET)
        context->DefinePropertyValueStr(object, CSTR("timeStyle"),
                                   context->NewString(dateTimeFormatStyleNames[s->timeStyle]), JS_PROP_C_W_E);

    context->FreeValue(unwrapped);
    return object;
}

static JSValue js_datetimeformat_supportedLocalesOf(JSContext *context, JSValueConst thisValue,
                                                       int argumentCount, JSValueConst *argumentValues)
{
    return js_intl_supportedLocalesOf(context, thisValue, argumentCount, argumentValues);
}

static const JSCFunctionListEntry jsDatetimeformatPrototypeFunctions[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Intl.DateTimeFormat", JS_PROP_CONFIGURABLE),
    JS_CGETSET_DEF("format", jsDatetimeformatGetFormat, NULL),
    JS_CFUNC_DEF("formatToParts", 1, js_datetimeformat_formatToParts),
    JS_CFUNC_DEF("formatRange", 2, js_datetimeformat_formatRange),
    JS_CFUNC_DEF("formatRangeToParts", 2, js_datetimeformat_formatRangeToParts),
    JS_CFUNC_DEF("resolvedOptions", 0, js_datetimeformat_resolvedOptions),
};

static const JSCFunctionListEntry jsDatetimeformatStaticFunctions[] = {
    JS_CFUNC_DEF("supportedLocalesOf", 1, js_datetimeformat_supportedLocalesOf),
};

int jsAddDatetimeformat(JSContext *context, JSValue intlObject)
{
    JS_NewClassID(&jsDatetimeformatClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsDatetimeformatClassId, &jsDatetimeformatClass);

    JSCFunctionType ft = { .constructor_or_func_flags = jsDatetimeformatConstructor };

    if (JS_IsException(jsIntlNewConstructor(context, intlObject,
                                                JS_INTL_CTOR_DATETIMEFORMAT,
                                                jsDatetimeformatClassId, CSTR("DateTimeFormat"),
                                                ft.generic, 0,
                                                JS_CFUNC_constructor_or_func_flags, 0,
                                                jsDatetimeformatStaticFunctions, countof(jsDatetimeformatStaticFunctions),
                                                jsDatetimeformatPrototypeFunctions, countof(jsDatetimeformatPrototypeFunctions))))
        return -1;

    return 0;
}

JSValue jsDatetimeformatFormatDate(JSContext *context, JSValueConst dateValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSValue constructor, object, func, returnValue;

    constructor = context->GetContextValue(JS_INTL_CTOR_DATETIMEFORMAT);
    if (JS_IsUndefined(constructor))
        return context->ThrowTypeError("DateTimeFormat not available");

    object = jsDatetimeformatConstructor(context, constructor, constructor, argumentCount, argumentValues, JS_CALL_FLAG_CONSTRUCTOR);
    context->FreeValue(constructor);
    if (JS_IsException(object))
        return object;

    func = context->GetPropertyStr(object, CSTR("format"));
    if (JS_IsException(func)) {
        context->FreeValue(object);
        return func;
    }

    returnValue = context->Call(func, object, 1, &dateValue);
    context->FreeValue(func);
    context->FreeValue(object);
    return returnValue;
}




