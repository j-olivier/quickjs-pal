/*
 * QuickJS Temporal implementation
 */

#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <ctype.h>
#include <limits.h>
#ifndef _WIN32
#include <unistd.h>
#endif
#include <stdio.h>
#include <time.h>

#include "internal.h"
#include "util/cutils.h"
#include "temporal_private.h"
#include "../intl/intl_private.h"

static int tiIsValidPlainOffsetString(const char *str);

/* Return TRUE if the named time zone identifier is available
   (GetAvailableNamedTimeZoneIdentifier is not empty). */
static BOOL tiNamedTimeZoneIsAvailable(const char *name, size_t name_len)
{
    char buffer[TI_TIMEZONE_BUF_SIZE];
    if (name_len == 0 || name_len >= sizeof(buffer))
        return FALSE;
    memcpy(buffer, name, name_len);
    buffer[name_len] = '\0';
    return tiTimeZoneCanBeNamed(buffer);
}

/* Parse a Temporal time zone string and return the fixed offset in nanoseconds.
   Returns 0 on success, -1 on RangeError, -2 on TypeError.
   Handles: "UTC", "±HH:MM", ISO date-time strings with Z/offset/bracket annotation.
   Named time zones are validated: an unknown named time zone is a RangeError.
   This is a partial implementation of ToTemporalTimeZoneIdentifier. */
int tiParseTemporalTimezoneString(const char *str, int64_t *offsetNanoseconds)
{
    int hasBracket = 0;
    const char *bracketOpen, *bracketClose;
    size_t length;

    if (!str || !str[0])
        return -1;
    length = strlen(str);

    /* Look for bracket annotation [name] at the end */
    bracketOpen = strchr(str, '[');
    if (bracketOpen) {
        bracketClose = strchr(bracketOpen, ']');
        if (!bracketClose || bracketClose[1] != '\0')
            return -1;
        hasBracket = 1;
        /* Extract bracket content */
        if (bracketClose == bracketOpen + 1)
            return -1;
        int innerLength = (int)(bracketClose - bracketOpen - 1);
        if (innerLength == 3 && (bracketOpen[1] == 'U' || bracketOpen[1] == 'u') &&
            (bracketOpen[2] == 'T' || bracketOpen[2] == 't') &&
            (bracketOpen[3] == 'C' || bracketOpen[3] == 'c')) {
            *offsetNanoseconds = 0;
        } else if (innerLength == 6 && (bracketOpen[1] == '+' || bracketOpen[1] == '-')) {
            /* Offset in brackets like [+01:46] */
            int sign = (bracketOpen[1] == '+') ? 1 : -1;
            int h1 = bracketOpen[2] - '0';
            int h2 = bracketOpen[3] - '0';
            if (bracketOpen[4] != ':' || h1 < 0 || h1 > 9 || h2 < 0 || h2 > 9)
                return -1;
            int m1 = bracketOpen[5] - '0';
            int m2 = bracketOpen[6] - '0';
            if (m1 < 0 || m1 > 5 || m2 < 0 || m2 > 9)
                return -1;
            int hours = h1 * 10 + h2;
            int mins = m1 * 10 + m2;
            if (hours > 23 || mins > 59)
                return -1;
            *offsetNanoseconds = sign * ((int64_t)hours * 3600 + mins * 60) * 1000000000LL;
        } else {
            /* Accept IANA-like names in brackets: letters, slashes, underscores, hyphens, plus */
            int i;
            int validIana = 1;
            for (i = 1; i <= innerLength; i++) {
                char c = bracketOpen[i];
                if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                      (c >= '0' && c <= '9') || c == '/' || c == '_' || c == '-' || c == '+')) {
                    validIana = 0;
                    break;
                }
            }
            if (validIana && innerLength > 0) {
                /* The time zone annotation takes precedence over any offset */
                if (!tiNamedTimeZoneIsAvailable(bracketOpen + 1, (size_t)innerLength))
                    return -1;
                *offsetNanoseconds = 0;
            } else {
                return -1;
            }
        }
    }

    /* If there's a bracket, validate the prefix is a valid date-time or time string */
    if (hasBracket) {
        int prefix_len = (int)(bracketOpen - str);
        if (prefix_len == 0)
            return -1;
        if (prefix_len >= 7 && !memcmp(str, "-000000", 7))
            return -1;
        if (prefix_len > 0 && str[prefix_len - 1] == 'Z') {
            /* OK */
        } else {
            if (prefix_len >= 6 && (str[prefix_len - 6] == '+' || str[prefix_len - 6] == '-')
                && str[prefix_len - 3] == ':') {
                /* OK - regular offset */
            } else if (prefix_len == 8 && str[2] == ':' && str[5] == ':') {
                /* Time-only like HH:MM:SS */
                /* OK */
            } else if (memchr(str, 'T', (size_t)prefix_len) != NULL) {
                /* Date-time prefix */
                /* OK */
            } else {
                return -1;
            }
        }
        return 0;
    }

    /* No bracket - plain identifiers */
    if (length == 3 && (str[0] == 'U' || str[0] == 'u') &&
        (str[1] == 'T' || str[1] == 't') &&
        (str[2] == 'C' || str[2] == 'c')) {
        if (!tiNamedTimeZoneIsAvailable(str, length))
            return -1;
        *offsetNanoseconds = 0;
        return 0;
    }

    /* Plain offset string ±HH */
    if (length == 3 && (str[0] == '+' || str[0] == '-')) {
        int sign = (str[0] == '+') ? 1 : -1;
        int h1 = str[1] - '0';
        int h2 = str[2] - '0';
        if (h1 < 0 || h1 > 9 || h2 < 0 || h2 > 9)
            return -1;
        int hours = h1 * 10 + h2;
        if (hours > 23)
            return -1;
        *offsetNanoseconds = sign * (int64_t)hours * 3600 * 1000000000LL;
        return 0;
    }

    /* Plain offset string ±HH:MM */
    if (length == 6 && (str[0] == '+' || str[0] == '-')) {
        int sign = (str[0] == '+') ? 1 : -1;
        int h1 = str[1] - '0';
        int h2 = str[2] - '0';
        int m1 = str[4] - '0';
        int m2 = str[5] - '0';
        if (str[3] != ':' || h1 < 0 || h1 > 9 || h2 < 0 || h2 > 9 ||
            m1 < 0 || m1 > 5 || m2 < 0 || m2 > 9)
            return -1;
        int hours = h1 * 10 + h2;
        int mins = m1 * 10 + m2;
        if (hours > 23 || mins > 59)
            return -1;
        *offsetNanoseconds = sign * ((int64_t)hours * 3600 + mins * 60) * 1000000000LL;
        return 0;
    }

    /* Plain offset string ±HHMM */
    if (length == 5 && (str[0] == '+' || str[0] == '-')) {
        int sign = (str[0] == '+') ? 1 : -1;
        int h1 = str[1] - '0';
        int h2 = str[2] - '0';
        int m1 = str[3] - '0';
        int m2 = str[4] - '0';
        if (h1 < 0 || h1 > 9 || h2 < 0 || h2 > 9 ||
            m1 < 0 || m1 > 5 || m2 < 0 || m2 > 9)
            return -1;
        int hours = h1 * 10 + h2;
        int mins = m1 * 10 + m2;
        if (hours > 23 || mins > 59)
            return -1;
        *offsetNanoseconds = sign * ((int64_t)hours * 3600 + mins * 60) * 1000000000LL;
        return 0;
    }

    /* ISO date-time string ending with Z */
    if (length > 1 && str[length - 1] == 'Z') {
        if (length >= 7 && !memcmp(str, "-000000", 7))
            return -1;
        *offsetNanoseconds = 0;
        return 0;
    }

    /* ISO date-time string with ±HHMM or ±HH:MM offset at end */
    if (length >= 5) {
        const char *offsetStart = NULL;
        size_t offsetLength = 0;
        int i;
        for (i = (int)(length - 6); i >= 0; i--) {
            if ((str[i] == '+' || str[i] == '-') && str[i + 3] == ':') {
                offsetStart = str + i;
                offsetLength = 6;
                break;
            }
        }
        if (!offsetStart) {
            for (i = (int)(length - 5); i >= 0; i--) {
                if ((str[i] == '+' || str[i] == '-') &&
                    str[i + 1] >= '0' && str[i + 1] <= '9' &&
                    str[i + 2] >= '0' && str[i + 2] <= '9' &&
                    str[i + 3] >= '0' && str[i + 3] <= '5' &&
                    str[i + 4] >= '0' && str[i + 4] <= '9') {
                    offsetStart = str + i;
                    offsetLength = 5;
                    break;
                }
            }
        }
        if (offsetStart) {
            int sign = (offsetStart[0] == '+') ? 1 : -1;
            int h1 = offsetStart[1] - '0';
            int h2 = offsetStart[2] - '0';
            int m1, m2;
            if (offsetLength == 6) {
                m1 = offsetStart[4] - '0';
                m2 = offsetStart[5] - '0';
            } else {
                m1 = offsetStart[3] - '0';
                m2 = offsetStart[4] - '0';
            }
            if (h1 >= 0 && h1 <= 9 && h2 >= 0 && h2 <= 9 &&
                m1 >= 0 && m1 <= 5 && m2 >= 0 && m2 <= 9) {
                int hours = h1 * 10 + h2;
                int mins = m1 * 10 + m2;
                if (hours <= 23 && mins <= 59) {
                    if (length > (offsetStart - str) + offsetLength)
                        return -1;
                    *offsetNanoseconds = sign * ((int64_t)hours * 3600 + mins * 60) * 1000000000LL;
                    return 0;
                }
            }
        }
    }

    /* Plain IANA time zone name */
    {
        int validIana = 1;
        size_t i;
        for (i = 0; i < length; i++) {
            char c = str[i];
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '/' || c == '_' || c == '-' || c == '+')) {
                validIana = 0;
                break;
            }
        }
        if (validIana && length > 0) {
            if (!tiNamedTimeZoneIsAvailable(str, length))
                return -1;
            *offsetNanoseconds = 0;
            return 0;
        }
    }

    return -1;
}

/* Return the default time zone identifier from the TZ environment variable.
   Returns a newly allocated string, or NULL if not set or empty. */
void tiGetDefaultTimezone(char *buffer, size_t buf_size)
{
    const char *tz = getenv("TZ");
    if (tz && tz[0]) {
        pstrcpy(buffer, buf_size, tz);
        return;
    }
#if !defined(_WIN32)
    {
        char linkbuf[512];
        ssize_t length = readlink("/etc/localtime", linkbuf, sizeof(linkbuf) - 1);
        if (length > 0) {
            const char *p;
            linkbuf[length] = '\0';
            p = strstr(linkbuf, "/zoneinfo/");
            if (p) {
                pstrcpy(buffer, buf_size, p + 10);
                return;
            }
        }
    }
    {
        FILE *f = fopen("/etc/timezone", "r");
        if (f) {
            char line[256];
            if (fgets(line, sizeof(line), f)) {
                size_t length = strlen(line);
                if (length > 0 && line[length - 1] == '\n')
                    line[length - 1] = '\0';
                fclose(f);
                if (line[0]) {
                    pstrcpy(buffer, buf_size, line);
                    return;
                }
            }
            fclose(f);
        }
    }
#endif    
    /* fallback: compute offset from localtime */
    {
        time_t t = time(NULL);
        int offsetMinimum = 0;
#if defined(_WIN32)
        {
            struct tm *tm;
            time_t gmTi, locTi;

            tm = gmtime(&t);
            if (tm) {
                gmTi = mktime(tm);
                tm = localtime(&t);
                if (tm) {
                    locTi = mktime(tm);
                    offsetMinimum = (int)((gmTi - locTi) / 60);
                }
            }
        }
#else
        {
            struct tm tm;
            if (localtime_r(&t, &tm))
                offsetMinimum = (int)(-tm.tm_gmtoff / 60);
        }
#endif
        if (offsetMinimum % 60 == 0) {
            snprintf(buffer, buf_size, "Etc/GMT%+d", offsetMinimum / 60);
        } else {
            int absMinimum = abs(offsetMinimum);
            char sign = offsetMinimum <= 0 ? '+' : '-';
            snprintf(buffer, buf_size, "%c%02d:%02d", sign, absMinimum / 60, absMinimum % 60);
        }
        return;
    }
}

/* Canonicalize a calendar identifier per spec CanonicalizeCalendar.
   Returns 0 on success with calendar type in *out, -1 on RangeError, -2 on TypeError. */
static int tiCanonicalizeCalendar(JSContext *context, JSValue value, CalendarType *out)
{
    const char *str;
    size_t length, i;
    char *lower;

    if (!JS_IsString(value))
        return -2;

    str = context->ToCStringLen(&length, value);
    if (!str)
        return -2;

    if (length == 0) {
        context->FreeCString(str);
        return -1;
    }

    lower = (char*)jsMalloc(context, length + 1);
    if (!lower) {
        context->FreeCString(str);
        return -2;
    }

    for (i = 0; i < length; i++) {
        char c = str[i];
        lower[i] = (c >= 'A' && c <= 'Z') ? (c + ('a' - 'A')) : c;
    }
    lower[length] = '\0';

    if (!strcmp(lower, "ethiopic-amete-alem"))
        *out = CAL_ETHIOAA;
    else if (!strcmp(lower, "islamicc"))
        *out = CAL_ISLAMIC_CIVIL;
    else
        *out = tiCalendarStringToEnum(lower);

    jsFree(context, lower);
    context->FreeCString(str);

    if (*out == CAL_UNKNOWN)
        return -1;
    return 0;
}

/* Parse a calendar string per ParseTemporalCalendarString / ToTemporalCalendarIdentifier.
   Returns 0 on success with calendar type in *out, -1 on RangeError, -2 on TypeError. */
static int tiParseTemporalCalendarString(JSContext *context, JSValue value, CalendarType *out)
{
    const char *str;
    size_t length, i;
    const char *cal = NULL;
    size_t calendarLength = 0;
    int looksLikeIso = 0;
    int hasAnnotation = 0;

    if (!JS_IsString(value))
        return -2;

    str = context->ToCStringLen(&length, value);
    if (!str)
        return -2;

    if (length == 0) {
        context->FreeCString(str);
        return -1;
    }

    if (tiIsMinusZeroYear(str)) {
        context->FreeCString(str);
        return -1;
    }

    {
        char first = str[0];
        if (isdigit((unsigned char)first) || first == '+' || first == '-') {
            looksLikeIso = 1;
        }
    }

    for (i = 0; i < length; i++) {
        char c = str[i];
        if (c == '-' || c == ':' || c == 'T' || c == 't' ||
            c == '.' || c == ',' || (c == '+' && i == 0)) {
            looksLikeIso = 1;
        }
        if (c == '[') {
            const char *end = strchr(str + i, ']');
            if (!end) {
                context->FreeCString(str);
                return -1;
            }
            hasAnnotation = 1;
            {
                const char *content = str + i + 1;
                size_t contentLength = (size_t)(end - content);
                int j;
                int isBang = 0;
                if (contentLength > 0 && content[0] == '!') {
                    isBang = 1;
                    content++;
                    contentLength--;
                }
                if (contentLength >= 5 && !memcmp(content, "u-ca=", 5)) {
                    cal = content + 5;
                    calendarLength = contentLength - 5;
                } else if (looksLikeIso) {
                    if (isBang) {
                        context->FreeCString(str);
                        return -1;
                    }
                } else {
                    if (contentLength == 0) {
                        context->FreeCString(str);
                        return -1;
                    }
                    {
                        char k0 = content[0];
                        if (!(islower((unsigned char)k0) || k0 == '_')) {
                            context->FreeCString(str);
                            return -1;
                        }
                    }
                    for (j = 0; j < (int)contentLength; j++) {
                        char kc = content[j];
                        if (kc == '=') {
                            break;
                        }
                        if (!(islower((unsigned char)kc) || isdigit((unsigned char)kc) || kc == '_' || kc == '-')) {
                            context->FreeCString(str);
                            return -1;
                        }
                    }
                }
            }
            i = (size_t)(end - str);
        }
    }

    if (!looksLikeIso) {
        if (hasAnnotation) {
            context->FreeCString(str);
            return -1;
        }
        cal = str;
        calendarLength = length;
    } else {
        if (cal == NULL) {
            context->FreeCString(str);
            *out = CAL_ISO8601;
            return 0;
        }
    }

    if (cal == NULL || calendarLength == 0) {
        context->FreeCString(str);
        return -1;
    }

    {
        char *lower = (char*)jsMalloc(context, calendarLength + 1);
        if (!lower) {
            context->FreeCString(str);
            return -1;
        }
        for (i = 0; i < calendarLength; i++) {
            char c = cal[i];
            lower[i] = (c >= 'A' && c <= 'Z') ? (c + ('a' - 'A')) : c;
        }
        lower[calendarLength] = '\0';

        if (!strcmp(lower, "ethiopic-amete-alem"))
            *out = CAL_ETHIOAA;
        else if (!strcmp(lower, "islamicc"))
            *out = CAL_ISLAMIC_CIVIL;
        else
            *out = tiCalendarStringToEnum(lower);

        jsFree(context, lower);
    }

    context->FreeCString(str);
    if (*out == CAL_UNKNOWN)
        return -1;
    return 0;
}

/* Shared ISO date/time string parser for Temporal.
   Parses date, time, timezone offset/Z, and bracket annotations.
   Returns 0 on success, -1 on error (RangeError). */
int tiParseIsoDatetimeString(JSContext *context, const char *str, TISODateTimeParseResult *out, int flags)
{
    const char *p = str;
    int hasSign = 0;
    int sign = 1;
    int i;

    memset(out, 0, sizeof(*out));

    /* Reject non-ASCII */
    for (i = 0; str[i]; i++) {
        if ((unsigned char)str[i] > 127)
            goto error;
    }

    /* Reject empty string */
    if (*p == '\0')
        goto error;

    /* Check for sign */
    if (*p == '+' || *p == '-') {
        hasSign = 1;
        sign = (*p == '-') ? -1 : 1;
        p++;
    }

    /* Try to parse date part */
    {
        const char *dateStart = p;
        int yearLength = 0;
        int monthLength = 0;
        int dayLength = 0;

        if ((flags & TI_PARSE_PLAIN_TIME)) {
            const char *q = str;
            while (*q && *q != '[') {
                if (*q == 'T' || *q == 't' || *q == ' ')
                    break;
                q++;
            }
            if (!*q || *q == '[')
                goto noDate;
        }

        if ((flags & TI_PARSE_PLAIN_MONTHDAY) && !hasSign) {
            /* MM-DD or MMDD */
            if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9' &&
                p[2] == '-' &&
                p[3] >= '0' && p[3] <= '9' && p[4] >= '0' && p[4] <= '9') {
                const char *q = p + 5;
                if (*q == '\0' || *q == 'T' || *q == 't' || *q == '[') {
                    out->hasMonthday = 1;
                    out->month = (p[0]-'0')*10 + (p[1]-'0');
                    out->day = (p[3]-'0')*10 + (p[4]-'0');
                    p = q;
                    goto noDate;
                }
            } else if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9' &&
                       p[2] >= '0' && p[2] <= '9' && p[3] >= '0' && p[3] <= '9') {
                const char *q = p + 4;
                if (*q == '\0' || *q == 'T' || *q == 't' || *q == '[') {
                    out->hasMonthday = 1;
                    out->month = (p[0]-'0')*10 + (p[1]-'0');
                    out->day = (p[2]-'0')*10 + (p[3]-'0');
                    p = q;
                    goto noDate;
                }
            }
        }

        if ((flags & TI_PARSE_PLAIN_MONTHDAY) && hasSign && sign == -1 && p[0] == '-') {
            /* --MM-DD or --MMDD */
            const char *q = p + 1;
            if (q[0] >= '0' && q[0] <= '9' && q[1] >= '0' && q[1] <= '9' &&
                q[2] == '-' &&
                q[3] >= '0' && q[3] <= '9' && q[4] >= '0' && q[4] <= '9') {
                const char *r = q + 5;
                if (*r == '\0' || *r == 'T' || *r == 't' || *r == '[') {
                    out->hasMonthday = 1;
                    out->month = (q[0]-'0')*10 + (q[1]-'0');
                    out->day = (q[3]-'0')*10 + (q[4]-'0');
                    p = r;
                    goto noDate;
                }
            } else if (q[0] >= '0' && q[0] <= '9' && q[1] >= '0' && q[1] <= '9' &&
                       q[2] >= '0' && q[2] <= '9' && q[3] >= '0' && q[3] <= '9') {
                const char *r = q + 4;
                if (*r == '\0' || *r == 'T' || *r == 't' || *r == '[') {
                    out->hasMonthday = 1;
                    out->month = (q[0]-'0')*10 + (q[1]-'0');
                    out->day = (q[2]-'0')*10 + (q[3]-'0');
                    p = r;
                    goto noDate;
                }
            }
            /* Not a valid --MM-DD, rewind and continue as normal date parsing */
            p = dateStart - 1;
            hasSign = 0;
        }

        /* Count leading digits */
        while (*p >= '0' && *p <= '9') {
            yearLength++;
            p++;
        }

        if (yearLength == 4 && !hasSign) {
            /* Four-digit year without sign */
            if (*p == '-') {
                p++;
                /* Count month digits */
                while (*p >= '0' && *p <= '9') {
                    monthLength++;
                    p++;
                }
                if (monthLength == 2) {
                    if (*p == '-') {
                        p++;
                        /* Count day digits */
                        while (*p >= '0' && *p <= '9') {
                            dayLength++;
                            p++;
                        }
                        if (dayLength == 2) {
                            /* YYYY-MM-DD */
                            out->hasDate = 1;
                            out->year = ((dateStart[0]-'0')*1000 + (dateStart[1]-'0')*100 +
                                         (dateStart[2]-'0')*10 + (dateStart[3]-'0'));
                            out->month = ((dateStart[5]-'0')*10 + (dateStart[6]-'0'));
                            out->day = ((dateStart[8]-'0')*10 + (dateStart[9]-'0'));
                        } else {
                            goto error;
                        }
                    } else if (*p == '\0' || *p == 'T' || *p == 't' || *p == ' ' || *p == '[') {
                        /* YYYY-MM - yearmonth only, no day */
                        /* Don't consume, rewind to after year-month part */
                        p = dateStart + 4 + 1 + 2; /* after YYYY-MM */
                        out->hasYearmonth = 1;
                        out->year = ((dateStart[0]-'0')*1000 + (dateStart[1]-'0')*100 +
                                     (dateStart[2]-'0')*10 + (dateStart[3]-'0'));
                        out->month = ((dateStart[5]-'0')*10 + (dateStart[6]-'0'));
                        out->day = 1; /* default */
                    } else {
                        goto error;
                    }
                } else {
                    goto error;
                }
            } else if (yearLength == 4) {
                /* No separator after 4-digit year: check for compact YYYYMMDD */
                if (*p == '\0' || *p == 'T' || *p == 't' || *p == ' ') {
                    /* Only 4 digits - not enough for compact date */
                    /* This could be just a year, not a date */
                    p = dateStart;
                } else {
                    /* Trailing junk after year */
                    p = dateStart;
                }
            }
        } else if (yearLength == 6 && hasSign) {
            /* Signed extended year: ±YYYYYY */
            if (*p == '-') {
                p++;
                while (*p >= '0' && *p <= '9') {
                    monthLength++;
                    p++;
                }
                if (monthLength == 2) {
                    if (*p == '-') {
                        p++;
                        while (*p >= '0' && *p <= '9') {
                            dayLength++;
                            p++;
                        }
                        if (dayLength == 2) {
                            out->hasDate = 1;
                            out->year = sign * ((dateStart[0]-'0')*100000 + (dateStart[1]-'0')*10000 +
                                                (dateStart[2]-'0')*1000 + (dateStart[3]-'0')*100 +
                                                (dateStart[4]-'0')*10 + (dateStart[5]-'0'));
                            if (out->year == 0 && sign < 0)
                                goto error;
                            out->month = (dateStart[7]-'0')*10 + (dateStart[8]-'0');
                            out->day = (dateStart[10]-'0')*10 + (dateStart[11]-'0');
                        } else {
                            goto error;
                        }
                    } else if (*p == '\0' || *p == 'T' || *p == 't' || *p == ' ' || *p == '[') {
                        /* ±YYYYYY-MM - yearmonth only, no day */
                        p = dateStart + 6 + 1 + 2; /* after ±YYYYYY-MM */
                        out->hasYearmonth = 1;
                        out->year = sign * ((dateStart[0]-'0')*100000 + (dateStart[1]-'0')*10000 +
                                            (dateStart[2]-'0')*1000 + (dateStart[3]-'0')*100 +
                                            (dateStart[4]-'0')*10 + (dateStart[5]-'0'));
                        if (out->year == 0 && sign < 0)
                            goto error;
                        out->month = (dateStart[7]-'0')*10 + (dateStart[8]-'0');
                        out->day = 1; /* default */
                    } else {
                        goto error;
                    }
                } else {
                    goto error;
                }
            } else if (yearLength == 6) {
                /* ±YYYYYY with no separator: check for ±YYYYYYMMDD */
                if (*p == '\0' || *p == 'T' || *p == 't' || *p == ' ') {
                    /* Only 6 digits - not enough */
                    p = dateStart - 1; /* rewind to include sign */
                } else {
                    p = dateStart - 1;
                }
            }
        } else if (yearLength == 6 && !hasSign) {
            /* Compact YYYYMM without sign and without separators */
            out->hasYearmonth = 1;
            out->year = ((dateStart[0]-'0')*1000 + (dateStart[1]-'0')*100 +
                         (dateStart[2]-'0')*10 + (dateStart[3]-'0'));
            out->month = (dateStart[4]-'0')*10 + (dateStart[5]-'0');
            out->day = 1; /* default */
        } else if (yearLength == 8 && !hasSign) {
            /* Compact YYYYMMDD without sign and without separators */
            /* We already consumed 8 digits. Validate positions. */
            out->hasDate = 1;
            out->year = ((dateStart[0]-'0')*1000 + (dateStart[1]-'0')*100 +
                         (dateStart[2]-'0')*10 + (dateStart[3]-'0'));
            out->month = (dateStart[4]-'0')*10 + (dateStart[5]-'0');
            out->day = (dateStart[6]-'0')*10 + (dateStart[7]-'0');
            /* Don't rewind - p is already after 8 digits */
        } else if (yearLength == 8 && hasSign) {
            /* Compact ±YYYYYYMM without separators */
            out->hasYearmonth = 1;
            out->year = sign * ((dateStart[0]-'0')*100000 + (dateStart[1]-'0')*10000 +
                                (dateStart[2]-'0')*1000 + (dateStart[3]-'0')*100 +
                                (dateStart[4]-'0')*10 + (dateStart[5]-'0'));
            if (out->year == 0 && sign < 0)
                goto error;
            out->month = (dateStart[6]-'0')*10 + (dateStart[7]-'0');
            out->day = 1; /* default */
        } else if (yearLength == 10 && hasSign) {
            /* Compact ±YYYYYYMMDD */
            out->hasDate = 1;
            out->year = sign * ((dateStart[0]-'0')*100000 + (dateStart[1]-'0')*10000 +
                                (dateStart[2]-'0')*1000 + (dateStart[3]-'0')*100 +
                                (dateStart[4]-'0')*10 + (dateStart[5]-'0'));
            if (out->year == 0 && sign < 0)
                goto error;
            out->month = (dateStart[6]-'0')*10 + (dateStart[7]-'0');
            out->day = (dateStart[8]-'0')*10 + (dateStart[9]-'0');
        } else {
            /* Not a recognizable date prefix */
            if (hasSign)
                p = dateStart - 1;
            else
                p = dateStart;
        }

    noDate:;
    }

    /* Check for time separator and parse time */
    if (*p == 'T' || *p == 't' || (*p == ' ' && out->hasDate)) {
        p++;
        {
            int h1 = 0, h2 = 0, m1 = 0, m2 = 0, s1 = 0, s2 = 0;
            int hasExplicitSeconds = 0;

            /* Try extended format HH:MM:SS or HH:MM */
            if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
                h1 = p[0]-'0'; h2 = p[1]-'0';
                p += 2;
                if (*p == ':') {
                    p++;
                    if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
                        m1 = p[0]-'0'; m2 = p[1]-'0';
                        p += 2;
                        if (*p == ':') {
                            p++;
                            if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
                                s1 = p[0]-'0'; s2 = p[1]-'0';
                                p += 2;
                                hasExplicitSeconds = 1;
                                out->hasTime = 1;
                                out->hour = h1*10 + h2;
                                out->minute = m1*10 + m2;
                                out->second = s1*10 + s2;
                            } else {
                                goto error;
                            }
                        } else {
                            /* HH:MM */
                            out->hasTime = 1;
                            out->hour = h1*10 + h2;
                            out->minute = m1*10 + m2;
                            out->second = 0;
                        }
                    } else {
                        goto error;
                    }
                } else {
                    /* Could be compact HHMMSS or HHMM after T */
                    /* We already consumed HH, now check for MM and SS */
                    if (*p >= '0' && *p <= '9' && p[1] >= '0' && p[1] <= '9') {
                        m1 = p[0]-'0'; m2 = p[1]-'0';
                        p += 2;
                        if (*p >= '0' && *p <= '9' && p[1] >= '0' && p[1] <= '9') {
                            s1 = p[0]-'0'; s2 = p[1]-'0';
                            p += 2;
                            hasExplicitSeconds = 1;
                            out->hasTime = 1;
                            out->hour = h1*10 + h2;
                            out->minute = m1*10 + m2;
                            out->second = s1*10 + s2;
                        } else {
                            out->hasTime = 1;
                            out->hour = h1*10 + h2;
                            out->minute = m1*10 + m2;
                            out->second = 0;
                        }
                    } else {
                        out->hasTime = 1;
                        out->hour = h1*10 + h2;
                        out->minute = 0;
                        out->second = 0;
                    }
                }
            } else if (p[0] >= '0' && p[0] <= '9') {
                /* Single digit hour */
                h1 = p[0]-'0';
                p += 1;
                if (*p == ':') {
                    p++;
                    if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
                        m1 = p[0]-'0'; m2 = p[1]-'0';
                        p += 2;
                        out->hasTime = 1;
                        out->hour = h1;
                        out->minute = m1*10 + m2;
                        out->second = 0;
                    } else {
                        goto error;
                    }
                } else {
                    goto error;
                }
            } else {
                goto error;
            }

            if (out->hasTime) {
                if (out->hour < 0 || out->hour > 23 || out->minute < 0 || out->minute > 59 || out->second < 0 || out->second > 60)
                    goto error;
                if (out->second == 60)
                    out->second = 59;
            }

            /* Fractional seconds */
            if (*p == '.' || *p == ',') {
                if (!hasExplicitSeconds)
                    goto error;
                int frac[9] = {0};
                int fracLength = 0;
                p++;
                while (*p >= '0' && *p <= '9' && fracLength < 9) {
                    frac[fracLength++] = *p - '0';
                    p++;
                }
                if (fracLength == 0)
                    goto error;
                for (i = fracLength; i < 9; i++) frac[i] = 0;
                out->millisecond = frac[0]*100 + frac[1]*10 + frac[2];
                out->microsecond = frac[3]*100 + frac[4]*10 + frac[5];
                out->nanosecond = frac[6]*100 + frac[7]*10 + frac[8];
            }
        }
    } else if (!out->hasDate) {
        /* No date - try bare time (unambiguous) */
        /* This is for PlainTime strings without date prefix */
        int hasExplicitSeconds = 0;
        if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
            int h1 = p[0]-'0', h2 = p[1]-'0';
            p += 2;
            if (*p == ':') {
                p++;
                if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
                    int m1 = p[0]-'0', m2 = p[1]-'0';
                    p += 2;
                    if (*p == ':') {
                        p++;
                        if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
                            int s1 = p[0]-'0', s2 = p[1]-'0';
                            p += 2;
                            hasExplicitSeconds = 1;
                            out->hasTime = 1;
                            out->hour = h1*10 + h2;
                            out->minute = m1*10 + m2;
                            out->second = s1*10 + s2;
                        } else {
                            goto error;
                        }
                    } else {
                        out->hasTime = 1;
                        out->hour = h1*10 + h2;
                        out->minute = m1*10 + m2;
                        out->second = 0;
                    }
                } else {
                    goto error;
                }
            } else {
                /* Could be compact HHMMSS or HHMM */
                if (*p >= '0' && *p <= '9' && p[1] >= '0' && p[1] <= '9') {
                    int m1 = p[0]-'0', m2 = p[1]-'0';
                    p += 2;
                    if (*p >= '0' && *p <= '9' && p[1] >= '0' && p[1] <= '9') {
                        int s1 = p[0]-'0', s2 = p[1]-'0';
                        p += 2;
                        hasExplicitSeconds = 1;
                        out->hasTime = 1;
                        out->hour = h1*10 + h2;
                        out->minute = m1*10 + m2;
                        out->second = s1*10 + s2;
                    } else {
                        out->hasTime = 1;
                        out->hour = h1*10 + h2;
                        out->minute = m1*10 + m2;
                        out->second = 0;
                    }
                } else {
                    out->hasTime = 1;
                    out->hour = h1*10 + h2;
                    out->minute = 0;
                    out->second = 0;
                }
            }

            if (out->hasTime) {
                if (out->hour < 0 || out->hour > 23 || out->minute < 0 || out->minute > 59 || out->second < 0 || out->second > 60)
                    goto error;
                if (out->second == 60)
                    out->second = 59;
            }

            /* Fractional seconds for bare time */
            if (*p == '.' || *p == ',') {
                if (!hasExplicitSeconds)
                    goto error;
                int frac[9] = {0};
                int fracLength = 0;
                p++;
                while (*p >= '0' && *p <= '9' && fracLength < 9) {
                    frac[fracLength++] = *p - '0';
                    p++;
                }
                if (fracLength == 0)
                    goto error;
                for (i = fracLength; i < 9; i++) frac[i] = 0;
                out->millisecond = frac[0]*100 + frac[1]*10 + frac[2];
                out->microsecond = frac[3]*100 + frac[4]*10 + frac[5];
                out->nanosecond = frac[6]*100 + frac[7]*10 + frac[8];
            }
        } else if (p[0] >= '0' && p[0] <= '9') {
            /* Single digit hour */
            int h1 = p[0]-'0';
            p += 1;
            if (*p == ':') {
                p++;
                if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
                    int m1 = p[0]-'0', m2 = p[1]-'0';
                    p += 2;
                    out->hasTime = 1;
                    out->hour = h1;
                    out->minute = m1*10 + m2;
                    out->second = 0;
                } else {
                    goto error;
                }
            } else {
                out->hasTime = 1;
                out->hour = h1;
                out->minute = 0;
                out->second = 0;
            }

            if (out->hasTime) {
                if (out->hour < 0 || out->hour > 23 || out->minute < 0 || out->minute > 59 || out->second < 0 || out->second > 60)
                    goto error;
                if (out->second == 60)
                    out->second = 59;
            }
        } else {
            /* Not a time string either */
        }
    }

    /* Timezone offset or Z */
    if (*p == 'Z' || *p == 'z') {
        out->hasUtc = 1;
        p++;
    } else if (*p == '+' || *p == '-') {
        int timeZoneSign = (*p == '-') ? -1 : 1;
        p++;
        if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
            int th = (p[0]-'0')*10 + (p[1]-'0');
            p += 2;
            if (*p == ':') {
                p++;
                if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
                    int tm = (p[0]-'0')*10 + (p[1]-'0');
                    p += 2;
                    if (*p == ':') {
                        p++;
                        if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
                            int ts = (p[0]-'0')*10 + (p[1]-'0');
                            p += 2;
                            if (th > 23 || tm > 59 || ts > 59)
                                goto error;
                            out->hasTimeZoneOffset = 1;
                            out->timeZoneOffsetHasSeconds = 1;
                            out->timeZoneOffsetSeconds = timeZoneSign * (th * 3600 + tm * 60 + ts);
                        } else {
                            goto error;
                        }
                    } else {
                        if (th > 23 || tm > 59)
                            goto error;
                        out->hasTimeZoneOffset = 1;
                        out->timeZoneOffsetSeconds = timeZoneSign * (th * 3600 + tm * 60);
                    }
                } else {
                    goto error;
                }
            } else if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
                /* HHMM compact offset */
                int tm = (p[0]-'0')*10 + (p[1]-'0');
                p += 2;
                if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9') {
                    /* HHMMSS */
                    int ts = (p[0]-'0')*10 + (p[1]-'0');
                    p += 2;
                    if (th > 23 || tm > 59 || ts > 59)
                        goto error;
                    out->hasTimeZoneOffset = 1;
                    out->timeZoneOffsetHasSeconds = 1;
                    out->timeZoneOffsetSeconds = timeZoneSign * (th * 3600 + tm * 60 + ts);
                } else {
                    if (th > 23 || tm > 59)
                        goto error;
                    out->hasTimeZoneOffset = 1;
                    out->timeZoneOffsetSeconds = timeZoneSign * (th * 3600 + tm * 60);
                }
            } else {
                /* HH offset only */
                if (th > 23)
                    goto error;
                out->hasTimeZoneOffset = 1;
                out->timeZoneOffsetSeconds = timeZoneSign * (th * 3600);
            }
        } else {
            goto error;
        }

        /* Fractional timezone offsets */
        if (*p == '.' || *p == ',') {
            int fracCount = 0;
            int fracValue = 0;
            p++;
            while (*p >= '0' && *p <= '9' && fracCount < 9) {
                fracValue = fracValue * 10 + (*p - '0');
                fracCount++;
                p++;
            }
            if (fracCount == 0)
                goto error;
            for (i = fracCount; i < 9; i++)
                fracValue *= 10;
            out->timeZoneOffsetNanoseconds = timeZoneSign * fracValue;
        }
    }

    /* Bracket annotations */
    {
        int timeZoneAnnotationCount = 0;
        int calendarAnnotationCount = 0;
        int hasCriticalCalendar = 0;

        while (*p == '[') {
            int isCritical = 0;
            const char *keyStart;
            int key_len;
            const char *valueStart;
            int valueLength;

            p++;
            if (*p == '!') {
                isCritical = 1;
                p++;
            }
            keyStart = p;
            while (*p && *p != '=' && *p != ']') p++;
            key_len = (int)(p - keyStart);
            if (*p == '=') {
                p++;
                valueStart = p;
                while (*p && *p != ']') p++;
                if (*p != ']')
                    goto error;
                valueLength = (int)(p - valueStart);

                /* Validate key characters */
                {
                    int valid = 1;
                    for (i = 0; i < key_len; i++) {
                        char c = keyStart[i];
                        if (i == 0) {
                            if (!((c >= 'a' && c <= 'z') || c == '_'))
                                valid = 0;
                        } else {
                            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
                                valid = 0;
                        }
                    }
                    if (!valid)
                        goto error;
                }

                if (key_len == 4 && memcmp(keyStart, "u-ca", 4) == 0) {
                    calendarAnnotationCount++;
                    if (isCritical)
                        hasCriticalCalendar = 1;
                    if (!out->hasCalendar && valueLength > 0 && valueLength < 64) {
                        char calendarBuffer[64];
                        int j;
                        memcpy(calendarBuffer, valueStart, (size_t)valueLength);
                        calendarBuffer[valueLength] = '\0';
                        for (j = 0; j < valueLength; j++) {
                            char c = calendarBuffer[j];
                            calendarBuffer[j] = (c >= 'A' && c <= 'Z') ? (c + ('a' - 'A')) : c;
                        }
                        out->calendar = tiCalendarStringToEnumWithAliases(calendarBuffer);
                        out->hasCalendar = 1;
                        out->calendarCritical = isCritical;
                    }
                } else {
                    if (isCritical)
                        goto error;
                }
            } else if (*p == ']') {
                timeZoneAnnotationCount++;
                if (!out->hasTimeZoneAnnotation && key_len > 0 && key_len < 64) {
                    /* Reject sub-minute offsets in timezone annotations */
                    if (keyStart[0] == '+' || keyStart[0] == '-') {
                        int colonCount = 0;
                        int j;
                        for (j = 0; j < key_len; j++) {
                            if (keyStart[j] == ':')
                                colonCount++;
                        }
                        if (colonCount >= 2 || (colonCount == 0 && key_len > 5))
                            goto error;
                    }
                    memcpy(out->timeZoneAnnotation, keyStart, (size_t)key_len);
                    out->timeZoneAnnotation[key_len] = '\0';
                    out->hasTimeZoneAnnotation = 1;
                }
            } else {
                goto error;
            }
            p++;
        }
        if (calendarAnnotationCount > 1 && hasCriticalCalendar)
            goto error;
        if (timeZoneAnnotationCount > 1)
            goto error;
    }

    /* Trailing junk */
    if (*p != '\0')
        goto error;

    if (flags & TI_PARSE_PLAIN_TIME) {
        if (!out->hasTime)
            goto error;
        if (out->hasUtc)
            goto error;
        {
            const char *q = str;
            int hasT = 0;
            while (*q && *q != '[') {
                if (*q == 'T' || *q == 't') {
                    hasT = 1;
                    break;
                }
                q++;
            }
            if (!hasT) {
                const char *q2 = str;
                while (*q2 && ((*q2 >= '0' && *q2 <= '9') || *q2 == '-')) q2++;
                int coreLength = (int)(q2 - str);
                if (coreLength == 4) {
                    int mm = (str[0]-'0')*10 + (str[1]-'0');
                    int dd = (str[2]-'0')*10 + (str[3]-'0');
                    int maximumDay[13] = {0,31,29,31,30,31,30,31,31,30,31,30,31};
                    if (mm >= 1 && mm <= 12 && dd >= 1 && dd <= maximumDay[mm])
                        goto error;
                } else if (coreLength == 6) {
                    int mm = (str[4]-'0')*10 + (str[5]-'0');
                    if (mm >= 1 && mm <= 12)
                        goto error;
                } else if (coreLength == 5 && str[2] == '-') {
                    int mm = (str[0]-'0')*10 + (str[1]-'0');
                    int dd = (str[3]-'0')*10 + (str[4]-'0');
                    int maximumDay[13] = {0,31,29,31,30,31,30,31,31,30,31,30,31};
                    if (mm >= 1 && mm <= 12 && dd >= 1 && dd <= maximumDay[mm])
                        goto error;
                } else if (coreLength == 7 && str[4] == '-') {
                    int mm = (str[5]-'0')*10 + (str[6]-'0');
                    if (mm >= 1 && mm <= 12)
                        goto error;
                }
            }
        }
    }

    if (flags & TI_PARSE_PLAIN_MONTHDAY) {
        if (!out->hasMonthday && !out->hasDate)
            goto error;
        if (out->hasMonthday) {
            if (out->month < 1 || out->month > 12 || out->day < 1 || out->day > 31)
                goto error;
        }
        /* Time is only allowed with a full date (YYYY-MM-DD) */
        if (out->hasTime && !out->hasDate)
            goto error;
        /* UTC designator is never allowed for PlainMonthDay */
        if (out->hasUtc)
            goto error;
        /* Numeric offsets are only allowed with time */
        if (out->hasTimeZoneOffset && !out->hasTime)
            goto error;
    }

    return 0;

error:
    return -1;
}

/* Get a string option from an options object and validate it against a list of allowed values.
   Returns the index of the matched value, or default_index if the property is undefined.
   Returns -1 on error (exception thrown).
   Uses JS_ToCStringLen for exact length comparison to handle embedded null bytes. */
int tiGetStringOption(JSContext *context, JSValueConst options, CString property,
                          const CString *validValues, int num_values, int defaultIndex)
{
    JSValue value;
    size_t slen;
    const char *str;
    int i;

    if (JS_IsUndefined(options))
        return defaultIndex;

    value = context->GetPropertyStr(options, property);

    if (JS_IsException(value))
        return -1;
    if (JS_IsUndefined(value))
        return defaultIndex;

    str = context->ToCStringLen(&slen, value);
    context->FreeValue(value);
    if (!str)
        return -1;

    for (i = 0; i < num_values; i++) {
        if (validValues[i].Equals(str, slen)) {
            context->FreeCString(str);
            return i;
        }
    }

    context->ThrowRangeError("invalid %.*s", (int)property.length, property.p);
    context->FreeCString(str);
    return -1;
}

/* Get the "overflow" option from an options object.
   Returns 1 for "constrain", 0 for "reject".
   Returns -1 on error (exception thrown).
   Default is "constrain" (returns 1). */
int tiGetOverflowOption(JSContext *context, JSValueConst options, int *overflowConstrain)
{
    static const CString overflowValues[] = { CSTR("reject"), CSTR("constrain") };
    int index = tiGetStringOption(context, options, CSTR("overflow"), overflowValues, 2, 1);
    if (index < 0)
        return -1;
    *overflowConstrain = index; /* 0 = reject, 1 = constrain */
    return 0;
}

TIUnit tiStringToUnit(const char *str, size_t length)
{
    static const CString unitStrings[] = {
        CSTR("year"), CSTR("month"), CSTR("week"), CSTR("day"), CSTR("hour"), CSTR("minute"), CSTR("second"),
        CSTR("millisecond"), CSTR("microsecond"), CSTR("nanosecond")
    };
    int i;
    for (i = 0; i < (int)(sizeof(unitStrings) / sizeof(unitStrings[0])); i++) {
        size_t unitLength = unitStrings[i].length;
        if (length == unitLength && memcmp(str, unitStrings[i].p, unitLength) == 0)
            return (TIUnit)(TI_UNIT_YEAR + i);
        if (length == unitLength + 1 && str[length - 1] == 's' && memcmp(str, unitStrings[i].p, unitLength) == 0)
            return (TIUnit)(TI_UNIT_YEAR + i);
    }
    return TI_UNIT_INVALID;
}

/* Parse a unit option (smallestUnit, largestUnit, unit) from an options object.
   Returns 0 on success, -1 on error (exception thrown).
   flags: bitwise OR of TI_UNIT_OPT_ALLOW_UNDEFINED and/or TI_UNIT_OPT_ALLOW_AUTO.
   If ALLOW_UNDEFINED is set and the property is undefined, *out = default_unit.
   If ALLOW_AUTO is set and the value is "auto", *out = TI_UNIT_AUTO.
   Otherwise throws RangeError for undefined or invalid strings. */
int tiParseUnitOption(JSContext *context, JSValueConst options, CString property,
                          TIUnit *out, int flags, TIUnit defaultUnit)
{
    JSValue value = context->GetPropertyStr(options, property);
    size_t length;
    const char *str;
    TIUnit unit;

    if (JS_IsException(value))
        return -1;
    if (JS_IsUndefined(value)) {
        context->FreeValue(value);
        if (flags & TI_UNIT_OPT_ALLOW_UNDEFINED) {
            *out = defaultUnit;
            return 0;
        }
        context->ThrowRangeError("%s is required", property);
        return -1;
    }

    str = context->ToCStringLen(&length, value);
    context->FreeValue(value);
    if (!str)
        return -1;

    if ((flags & TI_UNIT_OPT_ALLOW_AUTO) && length == 4 && memcmp(str, "auto", 4) == 0) {
        context->FreeCString(str);
        *out = TI_UNIT_AUTO;
        return 0;
    }

    unit = tiStringToUnit(str, length);
    context->FreeCString(str);
    if (unit == TI_UNIT_INVALID) {
        context->ThrowRangeError("invalid %s", property);
        return -1;
    }
    *out = unit;
    return 0;
}

int64_t tiUnitToNanoseconds(TIUnit unit)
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

/* Read the roundingIncrement option from an options object.
   Returns 0 on success, -1 on error (exception thrown).
   If the property is undefined, *out is left unchanged. */
int tiGetRoundingIncrementOption(JSContext *context, JSValueConst options, int64_t *out)
{
    JSValue value = context->GetPropertyStr(options, CSTR("roundingIncrement"));
    double d;
    int64_t ri;

    if (JS_IsException(value))
        return -1;
    if (JS_IsUndefined(value)) {
        context->FreeValue(value);
        return 0;
    }
    if (context->ToFloat64(&d, value) < 0) {
        context->FreeValue(value);
        return -1;
    }
    context->FreeValue(value);
    /* the value is truncated before the range check: check it before the
       cast, as NaN and out of range doubles are UB */
    if (!(d >= 1 && d < 1000000001.0)) {
        context->ThrowRangeError("invalid roundingIncrement");
        return -1;
    }
    ri = (int64_t)d;
    *out = ri;
    return 0;
}

/* Read the roundingMode option from an options object.
   Returns 0 on success, -1 on error (exception thrown).
   If default_mode is -1, uses ROUND_HALF_EXPAND as default. */
int tiGetRoundingModeOptionDefault(JSContext *context, JSValueConst options, TIRoundingMode *out, int defaultMode)
{
    JSValue value = context->GetPropertyStr(options, CSTR("roundingMode"));
    int returnValue;

    if (JS_IsException(value))
        return -1;

    if (JS_IsUndefined(value)) {
        *out = (defaultMode < 0) ? ROUND_HALF_EXPAND : (TIRoundingMode)defaultMode;
        context->FreeValue(value);
        return 0;
    }

    returnValue = tiParseRoundingMode(context, value, out);
    context->FreeValue(value);
    return returnValue;
}

int tiGetRoundingModeOption(JSContext *context, JSValueConst options, TIRoundingMode *out)
{
    return tiGetRoundingModeOptionDefault(context, options, out, -1);
}

/* Read the "calendarName" option from an options object.
   Returns 0 on success, -1 on error (exception thrown).
   *out is set to: 0=auto, 1=always, 2=critical, 3=never.
   Leaves *out unchanged if property is undefined. */
int tiGetCalendarNameOption(JSContext *context, JSValueConst options, int *out)
{
    JSValue v = context->GetPropertyStr(options, CSTR("calendarName"));
    size_t length;
    const char *str;
    if (JS_IsException(v))
        return -1;
    if (JS_IsUndefined(v)) {
        context->FreeValue(v);
        return 0;
    }
    str = context->ToCStringLen(&length, v);
    context->FreeValue(v);
    if (!str)
        return -1;
    if (length == 6 && memcmp(str, "always", 6) == 0)
        *out = 1;
    else if (length == 8 && memcmp(str, "critical", 8) == 0)
        *out = 2;
    else if (length == 5 && memcmp(str, "never", 5) == 0)
        *out = 3;
    else if (length == 4 && memcmp(str, "auto", 4) == 0)
        *out = 0;
    else {
        context->FreeCString(str);
        context->ThrowRangeError("invalid calendarName");
        return -1;
    }
    context->FreeCString(str);
    return 0;
}

/* GetTemporalFractionalSecondDigitsOption as specified in Temporal spec.
   Returns 0 on success, -1 on error (exception thrown).
   *out is set to -1 for "auto" or 0-9 for a digit count.
   Leaves *out unchanged if property is undefined. */
int tiGetFractionalSecondDigitsOption(JSContext *context, JSValueConst options, int *out)
{
    JSValue v = context->GetPropertyStr(options, CSTR("fractionalSecondDigits"));
    if (JS_IsException(v))
        return -1;
    if (JS_IsUndefined(v)) {
        *out = -1;
        return 0;
    }
    if (JS_IsNumber(v)) {
        double d;
        if (context->ToFloat64(&d, v) < 0)
            goto fail;
        context->FreeValue(v);
        if (isnan(d) || isinf(d)) {
            context->ThrowRangeError("invalid fractionalSecondDigits");
            return -1;
        }
        int digitCount = (int)floor(d);
        if (digitCount < 0 || digitCount > 9) {
            context->ThrowRangeError("invalid fractionalSecondDigits");
            return -1;
        }
        *out = digitCount;
        return 0;
    } else {
        JSValue str = context->ToString(v);
        context->FreeValue(v);
        if (JS_IsException(str))
            return -1;
        size_t length;
        const char *p = context->ToCStringLen(&length, str);
        if (!p) {
            context->FreeValue(str);
            return -1;
        }
        int ok = (length == 4 && memcmp(p, "auto", 4) == 0);
        context->FreeCString(p);
        context->FreeValue(str);
        if (!ok) {
            context->ThrowRangeError("invalid fractionalSecondDigits");
            return -1;
        }
        *out = -1;
        return 0;
    }
fail:
    context->FreeValue(v);
    return -1;
}

/* NegateRoundingMode as specified in GetDifferenceSettings step 6.
   For since operations, the rounding mode is inverted. */
TIRoundingMode tiNegateRoundingMode(TIRoundingMode mode)
{
    switch (mode) {
    case ROUND_CEIL: return ROUND_FLOOR;
    case ROUND_FLOOR: return ROUND_CEIL;
    case ROUND_HALF_CEIL: return ROUND_HALF_FLOOR;
    case ROUND_HALF_FLOOR: return ROUND_HALF_CEIL;
    default: return mode;
    }
}

/* ------------------------------------------------------------------ */
/* PrepareCalendarFields-like implementation                          */
/* ------------------------------------------------------------------ */

static void tiPreparedFieldsInitialize(TIPreparedFields *fields)
{
    memset(fields, 0, sizeof(*fields));
    fields->calendar = CAL_ISO8601;
}

/* Helper to convert a JSValue to integer with truncation.
   Returns 0 on success, -1 on exception. */
static int tiToIntegerWithTruncation(JSContext *context, JSValue v, int64_t *out)
{
    double d;
    if (context->ToFloat64(&d, v) < 0)
        return -1;
    if (!isfinite(d)) {
        context->ThrowRangeError("value must be finite");
        return -1;
    }
    *out = (int64_t)d;
    return 0;
}

/* Helper to convert a JSValue to positive integer with truncation.
   Returns 0 on success, -1 on exception. */
static int tiToPositiveIntegerWithTruncation(JSContext *context, JSValue v, int *out)
{
    double d;
    if (context->ToFloat64(&d, v) < 0)
        return -1;
    if (!isfinite(d) || d <= 0) {
        context->ThrowRangeError("value must be a finite positive number");
        return -1;
    }
    *out = (int)d;
    return 0;
}

/* Resolve a calendar JSValue to a CalendarType.
   Returns 0 on success, -1 on exception. */
int tiResolveCalendarValue(JSContext *context, JSValue calendarV, CalendarType *out)
{
    if (JS_IsString(calendarV)) {
        int calendarResult;
        size_t calendarLength;
        const char *calendarRaw = context->ToCStringLen(&calendarLength, calendarV);
        if (!calendarRaw)
            return -1;
        int looksTemporal = 0;
        if (calendarLength > 0) {
            char first = calendarRaw[0];
            if (isdigit((unsigned char)first) || first == '+' || first == '-')
                looksTemporal = 1;
            else if ((first == 'T' || first == 't') && calendarLength > 1 && isdigit((unsigned char)calendarRaw[1]))
                looksTemporal = 1;
        }
        if (looksTemporal) {
            calendarResult = tiParseTemporalCalendarString(context, calendarV, out);
        } else {
            calendarResult = tiCanonicalizeCalendar(context, calendarV, out);
        }
        context->FreeCString(calendarRaw);
        if (calendarResult == -2) {
            context->ThrowTypeError("invalid calendar");
            return -1;
        }
        if (calendarResult < 0) {
            context->ThrowRangeError("invalid calendar ID");
            return -1;
        }
    } else if (JS_IsObject(calendarV)) {
        JSPlainDateData *pd = (JSPlainDateData*)JS_GetOpaque(calendarV, jsPlaindateClassId);
        JSPlainDateTimeData *pdt = (JSPlainDateTimeData*)JS_GetOpaque(calendarV, jsPlaindatetimeClassId);
        JSPlainMonthDayData *pmd = (JSPlainMonthDayData*)JS_GetOpaque(calendarV, jsPlainmonthdayClassId);
        JSPlainYearMonthData *pym = (JSPlainYearMonthData*)JS_GetOpaque(calendarV, jsPlainyearmonthClassId);
        JSZonedDateTimeData *zdt = jsZoneddatetimeClassId ? (JSZonedDateTimeData *)JS_GetOpaque(calendarV, jsZoneddatetimeClassId) : NULL;
        if (pd) *out = pd->calendar;
        else if (pdt) *out = pdt->calendar;
        else if (pmd) *out = pmd->calendar;
        else if (pym) *out = pym->calendar;
        else if (zdt) *out = zdt->calendar;
        else {
            context->ThrowTypeError("invalid calendar");
            return -1;
        }
    } else {
        context->ThrowTypeError("invalid calendar");
        return -1;
    }
    return 0;
}

/* Read the calendar property from an object and resolve it.
   Returns 0 on success, -1 on exception. Default is CAL_ISO8601. */
int tiResolveCalendarFromObject(JSContext *context, JSValueConst object, CalendarType *out)
{
    JSValue calendarV = context->GetPropertyStr(object, CSTR("calendar"));
    if (JS_IsException(calendarV))
        return -1;
    if (JS_IsUndefined(calendarV)) {
        *out = CAL_ISO8601;
        return 0;
    }
    int returnValue = tiResolveCalendarValue(context, calendarV, out);
    context->FreeValue(calendarV);
    return returnValue;
}

/* Check if obj is a partial Temporal object suitable for .with() methods.
   Returns 0 on success, -1 on exception (TypeError already thrown).
   Rejects non-objects, Temporal internal slot objects, and objects with
   calendar or timeZone properties. */
int tiIsPartialTemporalObject(JSContext *context, JSValueConst object)
{
    JSValue v;
    if (!JS_IsObject(object))
        return context->ThrowTypeError("expected an object"), -1;
    if (JS_GetOpaque(object, jsPlaindateClassId) ||
        JS_GetOpaque(object, jsPlaintimeClassId) ||
        JS_GetOpaque(object, jsPlaindatetimeClassId) ||
        JS_GetOpaque(object, jsPlainmonthdayClassId) ||
        JS_GetOpaque(object, jsPlainyearmonthClassId) ||
        JS_GetOpaque(object, jsZoneddatetimeClassId))
        return context->ThrowTypeError("object must not be a Temporal instance"), -1;
    v = context->GetPropertyStr(object, CSTR("calendar"));
    if (JS_IsException(v)) {
        context->FreeValue(v);
        return -1;
    }
    if (!JS_IsUndefined(v)) {
        context->FreeValue(v);
        return context->ThrowTypeError("object must not have a calendar property"), -1;
    }
    context->FreeValue(v);
    v = context->GetPropertyStr(object, CSTR("timeZone"));
    if (JS_IsException(v)) {
        context->FreeValue(v);
        return -1;
    }
    if (!JS_IsUndefined(v)) {
        context->FreeValue(v);
        return context->ThrowTypeError("object must not have a timeZone property"), -1;
    }
    context->FreeValue(v);
    return 0;
}

/* Month code formatting helper */
JSValue tiGetMonthCode(JSContext *context, CalendarType cal, int year, int month)
{
    char buffer[8];
    int mc, hasL;
    tiCalendarMonthToMonthCode(cal, year, month, &mc, &hasL);
    snprintf(buffer, sizeof(buffer), "M%02d%s", mc, hasL ? "L" : "");
    return context->NewString(CString::FromArray(buffer));
}

/* Read fields from a property bag according to field_mask.
   required_mask: fields that MUST be present (throw TypeError if missing).
   partial: if true, at least one field must be present (like ~partial~ in spec).
   calendar: the resolved calendar type (used to determine if era/eraYear should be read).
   Returns 0 on success, -1 on exception. */
int tiPrepareCalendarFields(JSContext *context, JSValueConst object,
                                uint32_t fieldMask, uint32_t requiredMask,
                                int partial, TIPreparedFields *out,
                                CalendarType calendar)
{
    JSValue v;
    tiPreparedFieldsInitialize(out);
    out->calendar = calendar;

    if (!JS_IsObject(object)) {
        context->ThrowTypeError("expected an object");
        return -1;
    }

    if (calendar != CAL_ISO8601)
        fieldMask |= TI_FIELD_ERA | TI_FIELD_ERA_YEAR;

    /* Read fields in alphabetical order */

    /* day */
    if (fieldMask & TI_FIELD_DAY) {
        v = context->GetPropertyStr(object, CSTR("day"));
        if (JS_IsException(v))
            goto fail;
        if (!JS_IsUndefined(v)) {
            if (tiToPositiveIntegerWithTruncation(context, v, &out->day) < 0) {
                goto fail;
            }
            out->presentMask |= TI_FIELD_DAY;
        }
        context->FreeValue(v);
        v = JS_UNDEFINED;
    }

    /* era */
    if (fieldMask & TI_FIELD_ERA) {
        v = context->GetPropertyStr(object, CSTR("era"));
        if (JS_IsException(v))
            goto fail;
        if (!JS_IsUndefined(v)) {
            const char *eraString = context->ToCString(v);
            if (!eraString)
                goto fail;
            out->era = tiStringToEra(eraString);
            context->FreeCString(eraString);
            out->presentMask |= TI_FIELD_ERA;
        }
        context->FreeValue(v);
        v = JS_UNDEFINED;
    }

    /* eraYear */
    if (fieldMask & TI_FIELD_ERA_YEAR) {
        v = context->GetPropertyStr(object, CSTR("eraYear"));
        if (JS_IsException(v))
            goto fail;
        if (!JS_IsUndefined(v)) {
            if (tiToIntegerWithTruncation(context, v, &out->eraYear) < 0) {
                goto fail;
            }
            out->presentMask |= TI_FIELD_ERA_YEAR;
        }
        context->FreeValue(v);
        v = JS_UNDEFINED;
    }

    /* hour */
    if (fieldMask & TI_FIELD_HOUR) {
        v = context->GetPropertyStr(object, CSTR("hour"));
        if (JS_IsException(v))
            goto fail;
        if (!JS_IsUndefined(v)) {
            int64_t temporary;
            if (tiToIntegerWithTruncation(context, v, &temporary) < 0) {
                goto fail;
            }
            out->hour = (int)temporary;
            out->presentMask |= TI_FIELD_HOUR;
        }
        context->FreeValue(v);
        v = JS_UNDEFINED;
    }

    /* microsecond */
    if (fieldMask & TI_FIELD_MICROSECOND) {
        v = context->GetPropertyStr(object, CSTR("microsecond"));
        if (JS_IsException(v))
            goto fail;
        if (!JS_IsUndefined(v)) {
            int64_t temporary;
            if (tiToIntegerWithTruncation(context, v, &temporary) < 0) {
                goto fail;
            }
            out->microsecond = (int)temporary;
            out->presentMask |= TI_FIELD_MICROSECOND;
        }
        context->FreeValue(v);
        v = JS_UNDEFINED;
    }

    /* millisecond */
    if (fieldMask & TI_FIELD_MILLISECOND) {
        v = context->GetPropertyStr(object, CSTR("millisecond"));
        if (JS_IsException(v))
            goto fail;
        if (!JS_IsUndefined(v)) {
            int64_t temporary;
            if (tiToIntegerWithTruncation(context, v, &temporary) < 0) {
                goto fail;
            }
            out->millisecond = (int)temporary;
            out->presentMask |= TI_FIELD_MILLISECOND;
        }
        context->FreeValue(v);
        v = JS_UNDEFINED;
    }

    /* minute */
    if (fieldMask & TI_FIELD_MINUTE) {
        v = context->GetPropertyStr(object, CSTR("minute"));
        if (JS_IsException(v))
            goto fail;
        if (!JS_IsUndefined(v)) {
            int64_t temporary;
            if (tiToIntegerWithTruncation(context, v, &temporary) < 0) {
                goto fail;
            }
            out->minute = (int)temporary;
            out->presentMask |= TI_FIELD_MINUTE;
        }
        context->FreeValue(v);
        v = JS_UNDEFINED;
    }

    /* month */
    if (fieldMask & TI_FIELD_MONTH) {
        v = context->GetPropertyStr(object, CSTR("month"));
        if (JS_IsException(v))
            goto fail;
        if (!JS_IsUndefined(v)) {
            if (tiToPositiveIntegerWithTruncation(context, v, &out->month) < 0) {
                goto fail;
            }
            out->presentMask |= TI_FIELD_MONTH;
        }
        context->FreeValue(v);
        v = JS_UNDEFINED;
    }

    /* monthCode */
    if (fieldMask & TI_FIELD_MONTH_CODE) {
        v = context->GetPropertyStr(object, CSTR("monthCode"));
        if (JS_IsException(v))
            goto fail;
        if (!JS_IsUndefined(v)) {
            JSValue prim = context->ToPrimitive(v, JS_HINT_STRING);
            context->FreeValue(v);
            v = JS_UNDEFINED;
            if (JS_IsException(prim)) {
                context->FreeValue(prim);
                goto fail;
            }
            if (!JS_IsString(prim)) {
                context->FreeValue(prim);
                context->ThrowTypeError("monthCode must be a string");
                goto fail;
            }
            {
                const char *mc = context->ToCString(prim);
                if (!mc) {
                    context->FreeValue(prim);
                    goto fail;
                }
                /* Validate monthCode format: M## or M##L */
                if (mc[0] == 'M' && isdigit((unsigned char)mc[1]) && isdigit((unsigned char)mc[2])) {
                    if (mc[3] == '\0') {
                        out->monthFromCode = atoi(mc + 1);
                        out->monthCodeHasL = 0;
                    } else if (mc[3] == 'L' && mc[4] == '\0') {
                        out->monthFromCode = atoi(mc + 1);
                        out->monthCodeHasL = 1;
                    } else {
                        context->FreeCString(mc);
                        context->FreeValue(prim);
                        context->ThrowRangeError("monthCode is not well-formed");
                        goto fail;
                    }
                } else {
                    context->FreeCString(mc);
                    context->FreeValue(prim);
                    context->ThrowRangeError("monthCode is not well-formed");
                    goto fail;
                }
                context->FreeCString(mc);
            }
            context->FreeValue(prim);
            out->presentMask |= TI_FIELD_MONTH_CODE;
        }
    }

    /* nanosecond */
    if (fieldMask & TI_FIELD_NANOSECOND) {
        v = context->GetPropertyStr(object, CSTR("nanosecond"));
        if (JS_IsException(v))
            goto fail;
        if (!JS_IsUndefined(v)) {
            int64_t temporary;
            if (tiToIntegerWithTruncation(context, v, &temporary) < 0) {
                goto fail;
            }
            out->nanosecond = (int)temporary;
            out->presentMask |= TI_FIELD_NANOSECOND;
        }
        context->FreeValue(v);
        v = JS_UNDEFINED;
    }

    /* offset */
    if (fieldMask & TI_FIELD_OFFSET) {
        v = context->GetPropertyStr(object, CSTR("offset"));
        if (JS_IsException(v))
            goto fail;
        if (!JS_IsUndefined(v)) {
            JSValue prim = context->ToPrimitive(v, JS_HINT_STRING);
            context->FreeValue(v);
            v = JS_UNDEFINED;
            if (JS_IsException(prim)) {
                context->FreeValue(prim);
                goto fail;
            }
            if (!JS_IsString(prim)) {
                context->FreeValue(prim);
                context->ThrowTypeError("offset must be a string");
                goto fail;
            }
            {
                const char *str = context->ToCString(prim);
                size_t length;
                int sign;
                if (!str) {
                    context->FreeValue(prim);
                    goto fail;
                }
                length = strlen(str);
                if (length == 1 && (str[0] == 'Z' || str[0] == 'z')) {
                    out->offsetNanoseconds = 0;
                    context->FreeCString(str);
                    context->FreeValue(prim);
                    out->presentMask |= TI_FIELD_OFFSET;
                    goto offsetDone;
                }
                if (!tiIsValidPlainOffsetString(str)) {
                    context->FreeCString(str);
                    context->FreeValue(prim);
                    context->ThrowRangeError("invalid offset string");
                    goto fail;
                }
                sign = (str[0] == '-') ? -1 : 1;
                if (length == 3) {
                    int h = (str[1] - '0') * 10 + (str[2] - '0');
                    out->offsetNanoseconds = sign * h * 3600LL * 1000000000LL;
                } else if (length == 5) {
                    int h = (str[1] - '0') * 10 + (str[2] - '0');
                    int m = (str[3] - '0') * 10 + (str[4] - '0');
                    out->offsetNanoseconds = sign * (h * 3600LL + m * 60LL) * 1000000000LL;
                } else if (length == 6) {
                    int h = (str[1] - '0') * 10 + (str[2] - '0');
                    int m = (str[4] - '0') * 10 + (str[5] - '0');
                    out->offsetNanoseconds = sign * (h * 3600LL + m * 60LL) * 1000000000LL;
                } else if (length >= 9) {
                    int h = (str[1] - '0') * 10 + (str[2] - '0');
                    int m = (str[4] - '0') * 10 + (str[5] - '0');
                    int s = (str[7] - '0') * 10 + (str[8] - '0');
                    int frac = 0, i;
                    out->offsetNanoseconds = sign * ((h * 3600LL + m * 60LL + s) * 1000000000LL);
                    if (length > 9) {
                        int fracCount = 0;
                        for (i = 10; i < (int)length; i++) {
                            frac = frac * 10 + (str[i] - '0');
                            fracCount++;
                        }
                        for (i = fracCount; i < 9; i++)
                            frac *= 10;
                        out->offsetNanoseconds += sign * frac;
                    }
                }
                context->FreeCString(str);
            }
            context->FreeValue(prim);
            out->presentMask |= TI_FIELD_OFFSET;
        }
    }
offsetDone:

    /* second */
    if (fieldMask & TI_FIELD_SECOND) {
        v = context->GetPropertyStr(object, CSTR("second"));
        if (JS_IsException(v))
            goto fail;
        if (!JS_IsUndefined(v)) {
            int64_t temporary;
            if (tiToIntegerWithTruncation(context, v, &temporary) < 0) {
                goto fail;
            }
            out->second = (int)temporary;
            out->presentMask |= TI_FIELD_SECOND;
        }
        context->FreeValue(v);
        v = JS_UNDEFINED;
    }

    /* timeZone */
    if (fieldMask & TI_FIELD_TIMEZONE) {
        v = context->GetPropertyStr(object, CSTR("timeZone"));
        if (JS_IsException(v))
            goto fail;
        if (!JS_IsUndefined(v)) {
            if (!JS_IsString(v) && !JS_IsObject(v)) {
                context->ThrowTypeError("timeZone must be a string or object");
                goto fail;
            }
            if (JS_IsString(v)) {
                const char *tz = context->ToCString(v);
                int64_t timeZoneOffsetNanoseconds;
                if (!tz || *tz == '\0') {
                    context->FreeCString(tz);
                    context->ThrowRangeError("invalid timeZone");
                    goto fail;
                }
                if (tiIsMinusZeroYear(tz)) {
                    context->FreeCString(tz);
                    context->ThrowRangeError("minus zero year is not allowed");
                    goto fail;
                }
                if (tiParseTemporalTimezoneString(tz, &timeZoneOffsetNanoseconds) < 0) {
                    context->FreeCString(tz);
                    context->ThrowRangeError("invalid timeZone");
                    goto fail;
                }
                pstrcpy(out->time_zone, sizeof(out->time_zone), tz);
                context->FreeCString(tz);
            } else if (JS_IsObject(v)) {
                JSZonedDateTimeData *zdt = (JSZonedDateTimeData*)JS_GetOpaque(v, jsZoneddatetimeClassId);
                if (!zdt) {
                    context->ThrowTypeError("timeZone must be a string or object");
                    goto fail;
                }
                pstrcpy(out->time_zone, sizeof(out->time_zone), zdt->timeZone);
            }
            context->FreeValue(v);
            v = JS_UNDEFINED;
            out->presentMask |= TI_FIELD_TIMEZONE;
        }
    }

    /* year */
    if (fieldMask & TI_FIELD_YEAR) {
        v = context->GetPropertyStr(object, CSTR("year"));
        if (JS_IsException(v))
            goto fail;
        if (!JS_IsUndefined(v)) {
            if (tiIsMinusZero(v)) {
                context->ThrowRangeError("minus zero year is not allowed");
                goto fail;
            }
            if (tiToIntegerWithTruncation(context, v, &out->year) < 0) {
                goto fail;
            }
            out->presentMask |= TI_FIELD_YEAR;
        }
        context->FreeValue(v);
        v = JS_UNDEFINED;
    }

    /* Check required fields */
    {
        static const CString fieldNames[] = {
            CSTR("year"), CSTR("month"), CSTR("monthCode"), CSTR("day"), CSTR("hour"), CSTR("minute"), CSTR("second"),
            CSTR("millisecond"), CSTR("microsecond"), CSTR("nanosecond"), CSTR("offset"), CSTR("timeZone"),
            CSTR("calendar"), CSTR("era"), CSTR("eraYear")
        };
        uint32_t missing = requiredMask & ~out->presentMask;
        if (missing) {
            int i = __builtin_ctz(missing);
            context->ThrowTypeError("missing %s", fieldNames[i]);
            goto fail;
        }
    }

    /* Check partial requirement */
    if (partial && !out->presentMask) {
        context->ThrowTypeError("object must contain at least one property");
        goto fail;
    }

    return 0;

fail:
    context->FreeValue(v);
    return -1;
}

/* Create a PlainDate from prepared fields */
/* Resolve year, month, day from prepared fields.
   Sets *year, *month, *day. Returns 0 on success, -1 on exception. */
int tiResolveDateFromFields(JSContext *context, TIPreparedFields *fields, int overflowConstrain,
                                 int *year, int *month, int *day, BOOL requireDay)
{
    int hasYear = (fields->presentMask & TI_FIELD_YEAR) != 0;
    int hasEra = (fields->presentMask & TI_FIELD_ERA) != 0;
    int has_eraYear = (fields->presentMask & TI_FIELD_ERA_YEAR) != 0;

    *year = (int)fields->year;

    if (fields->calendar != CAL_ISO8601) {
        if (hasEra || has_eraYear) {
            if (!hasEra || !has_eraYear) {
                context->ThrowTypeError("era and eraYear must both be present");
                return -1;
            }
            if (!tiCalendarRequiresEra(fields->calendar)) {
                if (!hasYear) {
                    context->ThrowTypeError("era and eraYear cannot replace year for calendar not using eras");
                    return -1;
                }
                /* year is present: ignore era/eraYear */
            } else {
                int calendarYearFromEra;
                if (tiCalendarEraToCalendarYear(fields->calendar, fields->era, (int)fields->eraYear, &calendarYearFromEra) < 0) {
                    context->ThrowRangeError("invalid era");
                    return -1;
                }
                if (hasYear && *year != calendarYearFromEra) {
                    context->ThrowRangeError("year and era/eraYear must agree");
                    return -1;
                }
                *year = calendarYearFromEra;
                hasYear = 1;
            }
        }
    }

    if (!hasYear) {
        context->ThrowTypeError("missing required property");
        return -1;
    }
    if (requireDay && !(fields->presentMask & TI_FIELD_DAY)) {
        context->ThrowTypeError("missing required property");
        return -1;
    }
    if (!(fields->presentMask & (TI_FIELD_MONTH | TI_FIELD_MONTH_CODE))) {
        context->ThrowTypeError("missing required property");
        return -1;
    }

    *month = (fields->presentMask & TI_FIELD_MONTH) ? fields->month : 0;
    if (requireDay)
        *day = fields->day;

    if (fields->presentMask & TI_FIELD_MONTH_CODE) {
        if (!tiCalendarValidateMonthCode(fields->calendar, fields->monthFromCode, fields->monthCodeHasL)) {
            context->ThrowRangeError("monthCode is not valid for this calendar");
            return -1;
        }
        {
            int resolved = tiCalendarMonthCodeToMonth(fields->calendar, *year, fields->monthFromCode, fields->monthCodeHasL);
            if (fields->presentMask & TI_FIELD_MONTH) {
                if (resolved >= 0 && fields->month != resolved) {
                    context->ThrowRangeError("month and monthCode must agree");
                    return -1;
                }
            } else {
                *month = resolved;
            }
        }
    }

    {
        int maximumMonth = tiCalendarMonthsInYear(fields->calendar, *year);
        if (*month > maximumMonth) {
            if (!overflowConstrain) {
                context->ThrowRangeError("invalid date");
                return -1;
            }
            *month = maximumMonth;
        } else if (*month < 1) {
            if (!overflowConstrain) {
                context->ThrowRangeError("invalid date");
                return -1;
            }
            *month = 1;
        }
        if (requireDay) {
            int dim = tiCalendarDaysInMonth(fields->calendar, *year, *month);
            if (*day > dim) {
                if (!overflowConstrain) {
                    context->ThrowRangeError("invalid date");
                    return -1;
                }
                *day = dim;
            } else if (*day < 1) {
                if (!overflowConstrain) {
                    context->ThrowRangeError("invalid date");
                    return -1;
                }
                *day = 1;
            }
        }
    }

    return 0;
}


/* ------------------------------------------------------------------ */
/* ISO calendar date arithmetic helpers for CalendarDateUntil etc.     */
/* ------------------------------------------------------------------ */

/* CalendarDateUntil for ISO8601 calendar as specified in calendar.html.
   This uses direct arithmetic instead of loops for performance. */
void tiIsoCalendarDateUntil(int oneYear, int oneMonth, int oneDay,
                                 int twoYear, int twoMonth, int twoDay,
                                 TIUnit largestUnit,
                                 int64_t *outYears, int64_t *outMonths,
                                 int64_t *outWeeks, int64_t *outDays)
{
    int sign;
    int64_t years = 0, months = 0, weeks = 0, days = 0;
    int iy, im, id;
    int64_t remainingDays;

    /* CompareISODate */
    if (oneYear < twoYear) sign = -1;
    else if (oneYear > twoYear) sign = 1;
    else if (oneMonth < twoMonth) sign = -1;
    else if (oneMonth > twoMonth) sign = 1;
    else if (oneDay < twoDay) sign = -1;
    else if (oneDay > twoDay) sign = 1;
    else sign = 0;

    if (outYears) *outYears = 0;
    if (outMonths) *outMonths = 0;
    if (outWeeks) *outWeeks = 0;
    if (outDays) *outDays = 0;
    if (sign == 0)
        return;

    sign = -sign;

    if (largestUnit == TI_UNIT_YEAR) {
        years = (int64_t)twoYear - (int64_t)oneYear;
        if (sign == 1 && (twoMonth < oneMonth || (twoMonth == oneMonth && twoDay < oneDay)))
            years -= 1;
        else if (sign == -1 && (twoMonth > oneMonth || (twoMonth == oneMonth && twoDay > oneDay)))
            years += 1;
    }

    if (largestUnit == TI_UNIT_YEAR || largestUnit == TI_UNIT_MONTH) {
        int64_t iy64 = (int64_t)oneYear + years;
        int64_t im64 = (int64_t)oneMonth;
        im64 = ((im64 - 1) % 12) + 1;
        /* Balance year if months went out of range */
        iy64 += (int64_t)floorDiv64((int)(im64 - 1), 12);
        im64 = ((im64 - 1) - floorDiv64((int)(im64 - 1), 12) * 12) + 1;
        months = ((int64_t)twoYear - iy64) * 12 + ((int64_t)twoMonth - im64);
        if (sign == 1 && twoDay < oneDay)
            months -= 1;
        else if (sign == -1 && twoDay > oneDay)
            months += 1;
    }

    /* Compute intermediate date after adding years and months */
    iy = oneYear + (int)years;
    im = oneMonth + (int)months;
    /* BalanceISOYearMonth */
    iy += (int)floorDiv64(im - 1, 12);
    im = (im - 1) - (int)floorDiv64(im - 1, 12) * 12 + 1;
    /* RegulateISODate with constrain */
    id = oneDay;
    if (id < 1) id = 1;
    if (id > plainDateDaysInMonth(iy, im)) id = plainDateDaysInMonth(iy, im);

    remainingDays = plainDateTimeToOrdinalDays(twoYear, twoMonth, twoDay) -
                     plainDateTimeToOrdinalDays(iy, im, id);

    if (largestUnit == TI_UNIT_WEEK) {
        weeks = remainingDays / 7;
        days = remainingDays % 7;
    } else {
        days = remainingDays;
    }

    if (outYears) *outYears = years;
    if (outMonths) *outMonths = months;
    if (outWeeks) *outWeeks = weeks;
    if (outDays) *outDays = days;
}

int tiIsoCalendarDateAdd(int year, int month, int day,
                              int64_t years, int64_t months, int64_t weeks, int64_t days,
                              int *outYear, int *outMonth, int *outDay)
{
    int64_t y = (int64_t)year + years;
    int64_t m = (int64_t)month + months;
    int64_t d = (int64_t)day;

    /* BalanceISOYearMonth */
    y += floorDiv64(m - 1, 12);
    m = (m - 1) - floorDiv64(m - 1, 12) * 12 + 1;

    /* RegulateISODate (constrain): clamp day to month length */
    int dim = plainDateDaysInMonth((int)y, (int)m);
    if (d > dim) d = dim;
    if (d < 1) d = 1;

    /* Add weeks and days, then BalanceISODate */
    {
        jsInt128T delta = (jsInt128T)weeks * 7 + days;
        if (y < INT_MIN || y > INT_MAX)
            return -1;
        jsInt128T ordinal = plainDateTimeToOrdinalDays((int)y, (int)m, 1);
        ordinal += (d - 1) + delta;
        if (ordinal < INT64_MIN || ordinal > INT64_MAX)
            return -1;
        {
            int fy, fm, functionDefinition;
            plainDateTimeFromOrdinalDays((int64_t)ordinal, &fy, &fm, &functionDefinition);
            y = fy;
            m = fm;
            d = functionDefinition;
        }
    }

    *outYear = (int)y;
    *outMonth = (int)m;
    *outDay = (int)d;
    return 0;
}

/* Add a duration to an ISO datetime, handling time overflow into days */
int tiIsoDatetimeAddDuration(
    int year, int month, int day,
    int hour, int minute, int second, int ms, int us, int ns,
    int64_t dyears, int64_t dmonths, int64_t dweeks, int64_t ddays,
    int64_t dhours, int64_t dminutes, int64_t dseconds,
    int64_t dms, jsInt128T dus, jsInt128T dns,
    int *outYear, int *outMonth, int *outDay,
    int *outHour, int *outMinute, int *outSecond,
    int *outMilliseconds, int *outMicroseconds, int *outNanoseconds)
{
    int64_t baseSecond = hour * 3600LL + minute * 60LL + second;
    jsInt128T totalNanoseconds = (jsInt128T)baseSecond * 1000000000LL + (jsInt128T)ms * 1000000LL + (jsInt128T)us * 1000LL + ns;
    int64_t durSecond = dhours * 3600LL + dminutes * 60LL + dseconds;
    jsInt128T durNanoseconds = (jsInt128T)durSecond * 1000000000LL + (jsInt128T)dms * 1000000LL + dus * 1000LL + dns;
    totalNanoseconds += durNanoseconds;

    int64_t deltaDays = (int64_t)(totalNanoseconds / 86400000000000LL);
    jsInt128T remainderNanoseconds = totalNanoseconds % 86400000000000LL;
    if (remainderNanoseconds < 0) {
        deltaDays--;
        remainderNanoseconds += 86400000000000LL;
    }

    *outHour = (int)(remainderNanoseconds / 3600000000000LL);
    remainderNanoseconds %= 3600000000000LL;
    *outMinute = (int)(remainderNanoseconds / 60000000000LL);
    remainderNanoseconds %= 60000000000LL;
    *outSecond = (int)(remainderNanoseconds / 1000000000LL);
    remainderNanoseconds %= 1000000000LL;
    *outMilliseconds = (int)(remainderNanoseconds / 1000000LL);
    remainderNanoseconds %= 1000000LL;
    *outMicroseconds = (int)(remainderNanoseconds / 1000LL);
    *outNanoseconds = (int)(remainderNanoseconds % 1000LL);

    return tiIsoCalendarDateAdd(year, month, day, dyears, dmonths, dweeks, ddays + deltaDays,
                             outYear, outMonth, outDay);
}

/* DifferenceISODateTime for ISO calendar (no timezone) */
int tiIsoDatetimeDifference(
    int y1, int m1, int d1, int h1, int min1, int s1, int ms1, int us1, int ns1,
    int y2, int m2, int d2, int h2, int min2, int s2, int ms2, int us2, int ns2,
    TIUnit largestUnit,
    JSDurationData *out)
{
    int64_t time1Second = h1 * 3600LL + min1 * 60LL + s1;
    int64_t time2Second = h2 * 3600LL + min2 * 60LL + s2;
    jsInt128T time1Nanoseconds = (jsInt128T)time1Second * 1000000000LL + (jsInt128T)ms1 * 1000000LL + (jsInt128T)us1 * 1000LL + ns1;
    jsInt128T time2Nanoseconds = (jsInt128T)time2Second * 1000000000LL + (jsInt128T)ms2 * 1000000LL + (jsInt128T)us2 * 1000LL + ns2;
    jsInt128T timeDiff = time2Nanoseconds - time1Nanoseconds;
    int timeSign = (timeDiff > 0) ? 1 : (timeDiff < 0) ? -1 : 0;

    int64_t ord1 = plainDateTimeToOrdinalDays(y1, m1, d1);
    int64_t ord2 = plainDateTimeToOrdinalDays(y2, m2, d2);
    int dateSign = (ord1 < ord2) ? -1 : (ord1 > ord2) ? 1 : 0;

    int ay = y2, am = m2, ad = d2;

    if (dateSign != 0 && dateSign == timeSign) {
        /* AddDaysToISODate: use BalanceISODate, not constrain */
        ad = d2 + timeSign;
        am = m2;
        ay = y2;
        while (ad < 1) {
            am--;
            if (am < 1) { am = 12; ay--; }
            ad += plainDateDaysInMonth(ay, am);
        }
        while (ad > plainDateDaysInMonth(ay, am)) {
            ad -= plainDateDaysInMonth(ay, am);
            am++;
            if (am > 12) { am = 1; ay++; }
        }
        timeDiff -= (jsInt128T)timeSign * 86400000000000LL;
    }

    TIUnit dateLargestUnit = (largestUnit <= TI_UNIT_DAY) ? largestUnit : TI_UNIT_DAY;

    int64_t years = 0, months = 0, weeks = 0, days = 0;
    tiIsoCalendarDateUntil(y1, m1, d1, ay, am, ad, dateLargestUnit,
                                &years, &months, &weeks, &days);

    if (largestUnit != dateLargestUnit) {
        /* For time-unit largestUnit, convert all calendar units to nanoseconds.
           Use the ordinal day difference for exact conversion. */
        int64_t totalDays = plainDateTimeToOrdinalDays(ay, am, ad) - ord1;
        timeDiff += (jsInt128T)totalDays * 86400000000000LL;
        years = months = weeks = days = 0;
    }

    memset(out, 0, sizeof(*out));
    out->years = years;
    out->months = months;
    out->weeks = weeks;
    out->days = days;

    if (timeDiff < 0) {
        jsInt128T abs_time = -timeDiff;
        out->hours = -(int64_t)(abs_time / 3600000000000LL);
        abs_time %= 3600000000000LL;
        out->minutes = -(int64_t)(abs_time / 60000000000LL);
        abs_time %= 60000000000LL;
        out->seconds = -(int64_t)(abs_time / 1000000000LL);
        abs_time %= 1000000000LL;
        out->milliseconds = -(int64_t)(abs_time / 1000000LL);
        abs_time %= 1000000LL;
        out->microseconds.int128Value = -(abs_time / 1000LL);
        out->nanoseconds.int128Value = -(abs_time % 1000LL);
    } else {
        out->hours = (int64_t)(timeDiff / 3600000000000LL);
        timeDiff %= 3600000000000LL;
        out->minutes = (int64_t)(timeDiff / 60000000000LL);
        timeDiff %= 60000000000LL;
        out->seconds = (int64_t)(timeDiff / 1000000000LL);
        timeDiff %= 1000000000LL;
        out->milliseconds = (int64_t)(timeDiff / 1000000LL);
        timeDiff %= 1000000LL;
        out->microseconds.int128Value = timeDiff / 1000LL;
        out->nanoseconds.int128Value = timeDiff % 1000LL;
    }

    return 0;
}

/* Balance time fields in a JSDurationData based on largestUnit, matching
   TemporalDurationFromInternal behavior. */
void tiBalanceTimeDuration(JSDurationData *d, TIUnit largestUnit)
{
    jsInt128T totalNanoseconds = tiDurationTimeFieldsToNanoseconds(d);
    if (largestUnit > TI_UNIT_DAY)
        totalNanoseconds += (jsInt128T)d->days * 86400000000000LL;
    int sign = (totalNanoseconds < 0) ? -1 : (totalNanoseconds > 0) ? 1 : 0;
    jsInt128T absNanoseconds = totalNanoseconds >= 0 ? totalNanoseconds : -totalNanoseconds;

    d->hours = 0;
    d->minutes = 0;
    d->seconds = 0;
    d->milliseconds = 0;
    d->microseconds.int128Value = 0;
    d->nanoseconds.int128Value = 0;

    if (sign == 0) return;

    if (largestUnit <= TI_UNIT_DAY) {
        /* Date category: balance up to days */
        jsInt128T totalSeconds = absNanoseconds / 1000000000LL;
        jsInt128T ns = absNanoseconds % 1000000000LL;
        jsInt128T totalMinutes = totalSeconds / 60;
        jsInt128T seconds = totalSeconds % 60;
        jsInt128T totalHours = totalMinutes / 60;
        jsInt128T minutes = totalMinutes % 60;
        jsInt128T days = totalHours / 24;
        jsInt128T hours = totalHours % 24;
        d->days += sign * (int64_t)days;
        d->hours = sign * (int64_t)hours;
        d->minutes = sign * (int64_t)minutes;
        d->seconds = sign * (int64_t)seconds;
        d->milliseconds = sign * (int64_t)(ns / 1000000LL);
        ns %= 1000000LL;
        d->microseconds.int128Value = sign * (ns / 1000LL);
        d->nanoseconds.int128Value = sign * (ns % 1000LL);
    } else if (largestUnit == TI_UNIT_HOUR) {
        jsInt128T totalSeconds = absNanoseconds / 1000000000LL;
        jsInt128T ns = absNanoseconds % 1000000000LL;
        jsInt128T totalMinutes = totalSeconds / 60;
        jsInt128T seconds = totalSeconds % 60;
        jsInt128T hours = totalMinutes / 60;
        jsInt128T minutes = totalMinutes % 60;
        d->hours = sign * (int64_t)hours;
        d->minutes = sign * (int64_t)minutes;
        d->seconds = sign * (int64_t)seconds;
        d->milliseconds = sign * (int64_t)(ns / 1000000LL);
        ns %= 1000000LL;
        d->microseconds.int128Value = sign * (ns / 1000LL);
        d->nanoseconds.int128Value = sign * (ns % 1000LL);
    } else if (largestUnit == TI_UNIT_MINUTE) {
        jsInt128T totalSeconds = absNanoseconds / 1000000000LL;
        jsInt128T ns = absNanoseconds % 1000000000LL;
        jsInt128T minutes = totalSeconds / 60;
        jsInt128T seconds = totalSeconds % 60;
        d->minutes = sign * (int64_t)minutes;
        d->seconds = sign * (int64_t)seconds;
        d->milliseconds = sign * (int64_t)(ns / 1000000LL);
        ns %= 1000000LL;
        d->microseconds.int128Value = sign * (ns / 1000LL);
        d->nanoseconds.int128Value = sign * (ns % 1000LL);
    } else if (largestUnit == TI_UNIT_SECOND) {
        jsInt128T totalMilliseconds = absNanoseconds / 1000000LL;
        jsInt128T ns = absNanoseconds % 1000000LL;
        jsInt128T seconds = totalMilliseconds / 1000;
        jsInt128T ms = totalMilliseconds % 1000;
        d->seconds = sign * (int64_t)seconds;
        d->milliseconds = sign * (int64_t)ms;
        d->microseconds.int128Value = sign * (ns / 1000LL);
        d->nanoseconds.int128Value = sign * (ns % 1000LL);
    } else if (largestUnit == TI_UNIT_MILLISECOND) {
        jsInt128T totalMicroseconds = absNanoseconds / 1000LL;
        jsInt128T ns = absNanoseconds % 1000LL;
        jsInt128T ms = totalMicroseconds / 1000;
        jsInt128T us = totalMicroseconds % 1000;
        d->milliseconds = sign * (int64_t)ms;
        d->microseconds.int128Value = sign * us;
        d->nanoseconds.int128Value = sign * ns;
    } else if (largestUnit == TI_UNIT_MICROSECOND) {
        jsInt128T us = absNanoseconds / 1000LL;
        jsInt128T ns = absNanoseconds % 1000LL;
        d->microseconds.int128Value = sign * us;
        d->nanoseconds.int128Value = sign * ns;
    } else {
        /* Nanosecond largestUnit: keep total in nanoseconds */
        d->nanoseconds.int128Value = sign * absNanoseconds;
    }
}

/* Calendar-aware datetime difference for non-ISO calendars.
   The date fields are interpreted as calendar fields. */
int tiCalendarDatetimeDifference(
    CalendarType cal,
    int y1, int m1, int d1, int h1, int min1, int s1, int ms1, int us1, int ns1,
    int y2, int m2, int d2, int h2, int min2, int s2, int ms2, int us2, int ns2,
    TIUnit largestUnit,
    JSDurationData *out)
{
    int64_t time1Second = h1 * 3600LL + min1 * 60LL + s1;
    int64_t time2Second = h2 * 3600LL + min2 * 60LL + s2;
    jsInt128T time1Nanoseconds = (jsInt128T)time1Second * 1000000000LL + (jsInt128T)ms1 * 1000000LL + (jsInt128T)us1 * 1000LL + ns1;
    jsInt128T time2Nanoseconds = (jsInt128T)time2Second * 1000000000LL + (jsInt128T)ms2 * 1000000LL + (jsInt128T)us2 * 1000LL + ns2;
    jsInt128T timeDiff = time2Nanoseconds - time1Nanoseconds;
    int timeSign = (timeDiff > 0) ? 1 : (timeDiff < 0) ? -1 : 0;

    int dateSign;
    if (y1 != y2) dateSign = (y1 < y2) ? -1 : 1;
    else if (m1 != m2) dateSign = (m1 < m2) ? -1 : 1;
    else if (d1 != d2) dateSign = (d1 < d2) ? -1 : 1;
    else dateSign = 0;

    int ay = y2, am = m2, ad = d2;

    if (dateSign != 0 && dateSign == timeSign) {
        ad = d2 + timeSign;
        if (timeSign > 0) {
            int dim = tiCalendarDaysInMonth(cal, y2, m2);
            if (ad > dim) {
                ad = 1;
                am = m2 + 1;
                if (am > tiCalendarMonthsInYear(cal, y2)) {
                    am = 1;
                    ay = y2 + 1;
                }
            }
        } else {
            if (ad < 1) {
                am = m2 - 1;
                if (am < 1) {
                    ay = y2 - 1;
                    am = tiCalendarMonthsInYear(cal, ay);
                }
                ad = tiCalendarDaysInMonth(cal, ay, am);
            }
        }
        timeDiff -= (jsInt128T)timeSign * 86400000000000LL;
    }

    TIUnit dateLargestUnit = (largestUnit <= TI_UNIT_DAY) ? largestUnit : TI_UNIT_DAY;

    int64_t years = 0, months = 0, weeks = 0, days = 0;

    if ((cal == CAL_CHINESE || cal == CAL_DANGI || cal == CAL_HEBREW) &&
        (largestUnit == TI_UNIT_YEAR || largestUnit == TI_UNIT_MONTH)) {
        int mc1, hasL1, mc2, hasL2;
        tiCalendarMonthToMonthCode(cal, y1, m1, &mc1, &hasL1);
        tiCalendarMonthToMonthCode(cal, ay, am, &mc2, &hasL2);
        tiCalendarDateUntilWithMonthcode(cal,
            y1, m1, d1, mc1, 1, hasL1,
            ay, am, ad, mc2, 1, hasL2, dateLargestUnit,
            &years, &months, &weeks, &days);
    } else if (cal != CAL_ISO8601 && cal != CAL_GREGORY) {
        tiCalendarDateUntil(cal, y1, m1, d1, ay, am, ad, dateLargestUnit,
            &years, &months, &weeks, &days);
    } else {
        tiIsoCalendarDateUntil(y1, m1, d1, ay, am, ad, dateLargestUnit,
            &years, &months, &weeks, &days);
    }

    if (largestUnit != dateLargestUnit) {
        int64_t totalDays = 0;
        int64_t dummyY = 0, dummyM = 0, dummyW = 0;
        if (cal == CAL_CHINESE || cal == CAL_DANGI || cal == CAL_HEBREW) {
            int mc1, hasL1, mc2, hasL2;
            tiCalendarMonthToMonthCode(cal, y1, m1, &mc1, &hasL1);
            tiCalendarMonthToMonthCode(cal, ay, am, &mc2, &hasL2);
            tiCalendarDateUntilWithMonthcode(cal,
                y1, m1, d1, mc1, 1, hasL1,
                ay, am, ad, mc2, 1, hasL2, TI_UNIT_DAY,
                &dummyY, &dummyM, &dummyW, &totalDays);
        } else {
            tiCalendarDateUntil(cal, y1, m1, d1, ay, am, ad, TI_UNIT_DAY,
                &dummyY, &dummyM, &dummyW, &totalDays);
        }
        timeDiff += (jsInt128T)totalDays * 86400000000000LL;
        years = months = weeks = days = 0;
    }

    memset(out, 0, sizeof(*out));
    out->years = years;
    out->months = months;
    out->weeks = weeks;
    out->days = days;

    if (timeDiff < 0) {
        jsInt128T abs_time = -timeDiff;
        out->hours = -(int64_t)(abs_time / 3600000000000LL);
        abs_time %= 3600000000000LL;
        out->minutes = -(int64_t)(abs_time / 60000000000LL);
        abs_time %= 60000000000LL;
        out->seconds = -(int64_t)(abs_time / 1000000000LL);
        abs_time %= 1000000000LL;
        out->milliseconds = -(int64_t)(abs_time / 1000000LL);
        abs_time %= 1000000LL;
        out->microseconds.int128Value = -(abs_time / 1000LL);
        out->nanoseconds.int128Value = -(abs_time % 1000LL);
    } else {
        out->hours = (int64_t)(timeDiff / 3600000000000LL);
        timeDiff %= 3600000000000LL;
        out->minutes = (int64_t)(timeDiff / 60000000000LL);
        timeDiff %= 60000000000LL;
        out->seconds = (int64_t)(timeDiff / 1000000000LL);
        timeDiff %= 1000000000LL;
        out->milliseconds = (int64_t)(timeDiff / 1000000LL);
        timeDiff %= 1000000LL;
        out->microseconds.int128Value = timeDiff / 1000LL;
        out->nanoseconds.int128Value = timeDiff % 1000LL;
    }

    return 0;
}

/* Round a duration relative to an ISO datetime. For ISO calendar only. */
int tiRoundRelativeDurationIso(
    JSContext *context,
    int relativeYear, int relativeMonth, int relativeDay,
    int relativeHour, int relativeMinute, int relativeSecond,
    int relativeMilliseconds, int relativeMicroseconds, int relativeNanoseconds,
    const JSDurationData *duration,
    TIUnit largestUnit, TIUnit smallestUnit,
    int64_t increment, TIRoundingMode roundingMode,
    BOOL has_timeZone,
    JSDurationData *out)
{
    int endYear, endMonth, endDay, endHour, endMinute, endSecond, endMilliseconds, endMicroseconds, endNanoseconds;
    jsInt128T microsecondsValue = duration->microseconds.int128Value;
    jsInt128T nanosecondsValue = duration->nanoseconds.int128Value;
    JSDurationData rounded = {0};

    /* Compute end = relativeTo + duration */
    if (tiIsoDatetimeAddDuration(
        relativeYear, relativeMonth, relativeDay, relativeHour, relativeMinute, relativeSecond, relativeMilliseconds, relativeMicroseconds, relativeNanoseconds,
        duration->years, duration->months, duration->weeks, duration->days,
        duration->hours, duration->minutes, duration->seconds,
        duration->milliseconds, microsecondsValue, nanosecondsValue,
        &endYear, &endMonth, &endDay, &endHour, &endMinute, &endSecond, &endMilliseconds, &endMicroseconds, &endNanoseconds) < 0) {
        context->ThrowRangeError("rounded date outside valid ISO range");
        return -1;
    }

    if (!tiIsDateWithinIsoLimits(endYear, endMonth, endDay)) {
        context->ThrowRangeError("rounded date outside valid ISO range");
        return -1;
    }

    if (smallestUnit == TI_UNIT_YEAR || smallestUnit == TI_UNIT_MONTH ||
        smallestUnit == TI_UNIT_WEEK || (has_timeZone && smallestUnit == TI_UNIT_DAY)) {
        /* Calendar unit rounding (day is only a calendar unit for ZonedDateTime) */
        int64_t ry, rm, rw, rd;
        int64_t relativeTimeNanoseconds = (relativeHour * 3600LL + relativeMinute * 60LL + relativeSecond) * 1000000000LL
                            + relativeMilliseconds * 1000000LL + relativeMicroseconds * 1000LL + relativeNanoseconds;
        int64_t destinationTimeNanoseconds = (endHour * 3600LL + endMinute * 60LL + endSecond) * 1000000000LL
                             + endMilliseconds * 1000000LL + endMicroseconds * 1000LL + endNanoseconds;

        /* Compute the normalized difference between rel and end, then round
           that. This is necessary because the input duration may not be in
           normalized form (e.g. P5Y6M7W8D from Duration.prototype.round). */
        JSDurationData diff = {0};
        tiIsoDatetimeDifference(relativeYear, relativeMonth, relativeDay, relativeHour, relativeMinute, relativeSecond, relativeMilliseconds, relativeMicroseconds, relativeNanoseconds,
                                    endYear, endMonth, endDay, endHour, endMinute, endSecond, endMilliseconds, endMicroseconds, endNanoseconds,
                                    largestUnit, &diff);

        if (tiRoundIsoDateDuration(context, relativeYear, relativeMonth, relativeDay,
                                        endYear, endMonth, endDay,
                                        relativeTimeNanoseconds, destinationTimeNanoseconds,
                                        diff.years, diff.months, diff.weeks, diff.days,
                                        largestUnit, smallestUnit, increment, roundingMode,
                                        0,
                                        has_timeZone,
                                        &ry, &rm, &rw, &rd) < 0)
            return -1;

        memset(&rounded, 0, sizeof(rounded));
        rounded.years = ry;
        rounded.months = rm;
        rounded.weeks = rw;
        rounded.days = rd;
    } else {
        /* Time unit rounding */
        jsInt128T dayTimeNanoseconds;
        if (has_timeZone) {
            /* For ZonedDateTime, days are kept separate because day length
               varies due to timezone offsets. Only round the time part. */
            dayTimeNanoseconds = tiDurationTimeFieldsToNanoseconds(duration);
        } else {
            dayTimeNanoseconds = (jsInt128T)duration->days * 86400000000000LL;
            dayTimeNanoseconds += tiDurationTimeFieldsToNanoseconds(duration);
        }

        jsInt128T unitNanoseconds;
        switch (smallestUnit) {
        case TI_UNIT_DAY: unitNanoseconds = 86400000000000LL; break;
        case TI_UNIT_HOUR: unitNanoseconds = 3600000000000LL; break;
        case TI_UNIT_MINUTE: unitNanoseconds = 60000000000LL; break;
        case TI_UNIT_SECOND: unitNanoseconds = 1000000000LL; break;
        case TI_UNIT_MILLISECOND: unitNanoseconds = 1000000LL; break;
        case TI_UNIT_MICROSECOND: unitNanoseconds = 1000LL; break;
        case TI_UNIT_NANOSECOND: unitNanoseconds = 1LL; break;
        default: unitNanoseconds = 1LL; break;
        }

        jsInt128T roundedNanoseconds = tiRoundToIncrement128(dayTimeNanoseconds, unitNanoseconds * increment, roundingMode);

        int64_t newDays;
        jsInt128T newTimeNanoseconds;
        if (largestUnit <= TI_UNIT_DAY) {
            /* Date category: split into days and time using truncate toward zero */
            newDays = (int64_t)(roundedNanoseconds / 86400000000000LL);
            newTimeNanoseconds = roundedNanoseconds % 86400000000000LL;
        } else {
            /* Time category: keep everything in time */
            newDays = 0;
            newTimeNanoseconds = roundedNanoseconds;
        }

        memset(&rounded, 0, sizeof(rounded));
        rounded.years = duration->years;
        rounded.months = duration->months;
        rounded.weeks = duration->weeks;
        if (has_timeZone) {
            rounded.days = duration->days + newDays;
        } else {
            rounded.days = newDays;
        }

        if (newTimeNanoseconds < 0) {
            jsInt128T abs_time = -newTimeNanoseconds;
            if (TI_UNIT_HOUR >= largestUnit) {
                rounded.hours = -(int64_t)(abs_time / 3600000000000LL);
                abs_time %= 3600000000000LL;
            }
            if (TI_UNIT_MINUTE >= largestUnit) {
                rounded.minutes = -(int64_t)(abs_time / 60000000000LL);
                abs_time %= 60000000000LL;
            }
            if (TI_UNIT_SECOND >= largestUnit) {
                rounded.seconds = -(int64_t)(abs_time / 1000000000LL);
                abs_time %= 1000000000LL;
            }
            if (TI_UNIT_MILLISECOND >= largestUnit) {
                rounded.milliseconds = -(int64_t)(abs_time / 1000000LL);
                abs_time %= 1000000LL;
            }
            if (TI_UNIT_MICROSECOND >= largestUnit) {
                rounded.microseconds.int128Value = -(abs_time / 1000LL);
            }
            if (TI_UNIT_NANOSECOND >= largestUnit) {
                if (largestUnit == TI_UNIT_NANOSECOND && smallestUnit == TI_UNIT_NANOSECOND)
                    rounded.nanoseconds.int128Value = -abs_time;
                else
                    rounded.nanoseconds.int128Value = -(abs_time % 1000LL);
            }
        } else {
            if (TI_UNIT_HOUR >= largestUnit) {
                rounded.hours = (int64_t)(newTimeNanoseconds / 3600000000000LL);
                newTimeNanoseconds %= 3600000000000LL;
            }
            if (TI_UNIT_MINUTE >= largestUnit) {
                rounded.minutes = (int64_t)(newTimeNanoseconds / 60000000000LL);
                newTimeNanoseconds %= 60000000000LL;
            }
            if (TI_UNIT_SECOND >= largestUnit) {
                rounded.seconds = (int64_t)(newTimeNanoseconds / 1000000000LL);
                newTimeNanoseconds %= 1000000000LL;
            }
            if (TI_UNIT_MILLISECOND >= largestUnit) {
                rounded.milliseconds = (int64_t)(newTimeNanoseconds / 1000000LL);
                newTimeNanoseconds %= 1000000LL;
            }
            if (TI_UNIT_MICROSECOND >= largestUnit) {
                rounded.microseconds.int128Value = newTimeNanoseconds / 1000LL;
            }
            if (TI_UNIT_NANOSECOND >= largestUnit) {
                if (largestUnit == TI_UNIT_NANOSECOND && smallestUnit == TI_UNIT_NANOSECOND)
                    rounded.nanoseconds.int128Value = newTimeNanoseconds;
                else
                    rounded.nanoseconds.int128Value = newTimeNanoseconds % 1000LL;
            }
        }
    }

    if (largestUnit <= TI_UNIT_DAY) {
        /* Date category largestUnit: recompute by adding rounded duration back
           to relativeTo so that calendar constraints and unit conversions are
           applied correctly (e.g., days -> years). */
        /* For calendar-unit rounding (year/month/week), return the rounded
           duration directly. Recomputing via CalendarDateUntil can collapse
           the rounded unit due to calendar constraints (e.g. Feb 29 + 1 year
           becomes Feb 28, and diffing gives 11 months 30 days instead of 1
           year). The spec's NudgeToCalendarUnit returns the nudged duration
           directly, not via a diff recomputation. */
        if (smallestUnit == TI_UNIT_YEAR || smallestUnit == TI_UNIT_MONTH ||
            smallestUnit == TI_UNIT_WEEK) {
            /* ISO calendar balancing: bubble months into years when
               largestUnit permits. */
            if (largestUnit == TI_UNIT_YEAR && rounded.months != 0) {
                int64_t yearsFromMonths = rounded.months / 12;
                rounded.years += yearsFromMonths;
                rounded.months -= yearsFromMonths * 12;
            }
            *out = rounded;
            return 0;
        }
        int ny, nm, nd, nh, nmin, ns, nms, nus, nns;
        jsInt128T rMicroseconds = rounded.microseconds.int128Value;
        jsInt128T rNanoseconds = rounded.nanoseconds.int128Value;
        if (tiIsoDatetimeAddDuration(
            relativeYear, relativeMonth, relativeDay, relativeHour, relativeMinute, relativeSecond, relativeMilliseconds, relativeMicroseconds, relativeNanoseconds,
            rounded.years, rounded.months, rounded.weeks, rounded.days,
            rounded.hours, rounded.minutes, rounded.seconds,
            rounded.milliseconds, rMicroseconds, rNanoseconds,
            &ny, &nm, &nd, &nh, &nmin, &ns, &nms, &nus, &nns) < 0) {
            context->ThrowRangeError("rounded date outside valid ISO range");
            return -1;
        }

        return tiIsoDatetimeDifference(
            relativeYear, relativeMonth, relativeDay, relativeHour, relativeMinute, relativeSecond, relativeMilliseconds, relativeMicroseconds, relativeNanoseconds,
            ny, nm, nd, nh, nmin, ns, nms, nus, nns,
            largestUnit, out);
    } else {
        /* Time category largestUnit: return directly */
        *out = rounded;
        return 0;
    }
}

int tiIsDateWithinIsoLimits(int year, int month, int day)
{
    if (year < -271821 || year > 275760) return 0;
    if (year == -271821 && (month < 4 || (month == 4 && day < 19))) return 0;
    if (year == 275760 && (month > 9 || (month == 9 && day > 13))) return 0;
    return 1;
}

int tiRoundIsoDateDuration(JSContext *context,
                                int oy, int om, int od,
                                int dy, int dm, int dd,
                                int64_t relativeTimeNanoseconds, int64_t destinationTimeNanoseconds,
                                int64_t years, int64_t months, int64_t weeks, int64_t days,
                                TIUnit largestUnit, TIUnit smallestUnit,
                                int64_t increment, TIRoundingMode roundingMode,
                                int doBubble,
                                BOOL has_timeZone,
                                int64_t *outYears, int64_t *outMonths,
                                int64_t *outWeeks, int64_t *outDays)
{
    int sign;
    int64_t r1, r2;
    int64_t startYears, startMonths, startWeeks, startDays;
    int64_t endYears, endMonths, endWeeks, endDays;
    int sy, sm, sd, ey, em, ed;
    int64_t startOrd, endOrd, destinationOrd;
    jsInt128T numerator, denominator;
    int cmp;
    int even;
    int64_t ry, rm, rw, rd;
    int choice;

    /* Determine sign from the relationship between rel and dest.
       Per spec RoundRelativeDuration step 2, if duration sign is 0, set sign to 1. */
    {
        int64_t relativeOrd = plainDateTimeToOrdinalDays(oy, om, od);
        int64_t innerDestinationOrd = plainDateTimeToOrdinalDays(dy, dm, dd);
        if (relativeOrd < innerDestinationOrd || (relativeOrd == innerDestinationOrd && relativeTimeNanoseconds < destinationTimeNanoseconds))
            sign = 1;
        else if (relativeOrd > innerDestinationOrd || (relativeOrd == innerDestinationOrd && relativeTimeNanoseconds > destinationTimeNanoseconds))
            sign = -1;
        else
            sign = 1;
    }

    /* Compute r1 (truncated toward zero) and r2 (next multiple in sign direction) */
    switch (smallestUnit) {
    case TI_UNIT_YEAR: {
        r1 = (years / increment) * increment;
        r2 = r1 + increment * sign;
        startYears = r1; startMonths = 0; startWeeks = 0; startDays = 0;
        endYears = r2; endMonths = 0; endWeeks = 0; endDays = 0;
        break;
    }
    case TI_UNIT_MONTH: {
        r1 = (months / increment) * increment;
        r2 = r1 + increment * sign;
        startYears = years; startMonths = r1; startWeeks = 0; startDays = 0;
        endYears = years; endMonths = r2; endWeeks = 0; endDays = 0;
        break;
    }
    case TI_UNIT_WEEK: {
        int wsy, wsm, wsd, wey, wem, wed;
        int64_t wweeks, wdays;
        /* weeksStart = origin + years + months */
        if (tiIsoCalendarDateAdd(oy, om, od, years, months, 0, 0, &wsy, &wsm, &wsd) < 0 ||
            tiIsoCalendarDateAdd(wsy, wsm, wsd, 0, 0, 0, days, &wey, &wem, &wed) < 0) {
            context->ThrowRangeError("rounded date outside valid ISO range");
            return -1;
        }
        /* CalendarDateUntil(weeksStart, weeksEnd, week) */
        tiIsoCalendarDateUntil(wsy, wsm, wsd, wey, wem, wed, TI_UNIT_WEEK,
                                    &wweeks, &wdays, NULL, NULL);
        r1 = ((weeks + wweeks) / increment) * increment;
        r2 = r1 + increment * sign;
        startYears = years; startMonths = months; startWeeks = r1; startDays = 0;
        endYears = years; endMonths = months; endWeeks = r2; endDays = 0;
        break;
    }
    case TI_UNIT_DAY: {
        r1 = (days / increment) * increment;
        r2 = r1 + increment * sign;
        startYears = years; startMonths = months; startWeeks = weeks; startDays = r1;
        endYears = years; endMonths = months; endWeeks = weeks; endDays = r2;
        break;
    }
    default:
        *outYears = years; *outMonths = months; *outWeeks = weeks; *outDays = days;
        return 0;
    }

    /* Convert startDuration and endDuration to ordinal days */
    if (tiIsoCalendarDateAdd(oy, om, od, startYears, startMonths, startWeeks, startDays, &sy, &sm, &sd) < 0 ||
        tiIsoCalendarDateAdd(oy, om, od, endYears, endMonths, endWeeks, endDays, &ey, &em, &ed) < 0) {
        context->ThrowRangeError("rounded date outside valid ISO range");
        return -1;
    }
    if (has_timeZone) {
        int64_t startEpochDays = plainDateTimeToOrdinalDays(sy, sm, sd) - 719162;
        int64_t endEpochDays = plainDateTimeToOrdinalDays(ey, em, ed) - 719162;
        int64_t timeSecond = relativeTimeNanoseconds / 1000000000LL;
        int timeNanosecond = (int)(relativeTimeNanoseconds % 1000000000LL);
        if (timeNanosecond < 0) {
            timeNanosecond += 1000000000;
            timeSecond--;
        }
        JSTimeSpec startTs = { startEpochDays * 86400LL + timeSecond, (uint32_t)timeNanosecond };
        JSTimeSpec endTs = { endEpochDays * 86400LL + timeSecond, (uint32_t)timeNanosecond };
        if (!isValidEpochTimespec(&startTs) || !isValidEpochTimespec(&endTs)) {
            context->ThrowRangeError("rounded date outside valid instant range");
            return -1;
        }
    } else {
        if (!tiIsDateWithinIsoLimits(sy, sm, sd) || !tiIsDateWithinIsoLimits(ey, em, ed)) {
            context->ThrowRangeError("rounded date outside valid ISO range");
            return -1;
        }
    }
    startOrd = plainDateTimeToOrdinalDays(sy, sm, sd);
    endOrd = plainDateTimeToOrdinalDays(ey, em, ed);
    destinationOrd = plainDateTimeToOrdinalDays(dy, dm, dd);

    /* Check if dest is within [start, end] (for sign=1) or [end, start] (for sign=-1).
       Loop until dest is bracketed, shifting r1/r2 by increment each time. */
    {
        int iterator = 0;
        if (sign == 1) {
            while (1) {
                int startLeDestination = (startOrd < destinationOrd) || (startOrd == destinationOrd && relativeTimeNanoseconds <= destinationTimeNanoseconds);
                int destinationLeEnd = (destinationOrd < endOrd) || (destinationOrd == endOrd && destinationTimeNanoseconds <= relativeTimeNanoseconds);
                if (startLeDestination && destinationLeEnd)
                    break;
                if (++iterator > 10000) {
                    context->ThrowRangeError("rounded date outside valid ISO range");
                    return -1;
                }
                r1 = r2;
                r2 = r1 + increment * sign;
                switch (smallestUnit) {
                case TI_UNIT_YEAR: startYears = r1; endYears = r2; break;
                case TI_UNIT_MONTH: startMonths = r1; endMonths = r2; break;
                case TI_UNIT_WEEK: startWeeks = r1; endWeeks = r2; break;
                case TI_UNIT_DAY: startDays = r1; endDays = r2; break;
                default: break;
                }
                if (tiIsoCalendarDateAdd(oy, om, od, startYears, startMonths, startWeeks, startDays, &sy, &sm, &sd) < 0 ||
                    tiIsoCalendarDateAdd(oy, om, od, endYears, endMonths, endWeeks, endDays, &ey, &em, &ed) < 0) {
                    context->ThrowRangeError("rounded date outside valid ISO range");
                    return -1;
                }
                if (has_timeZone) {
                    int64_t startEpochDays = plainDateTimeToOrdinalDays(sy, sm, sd) - 719162;
                    int64_t endEpochDays = plainDateTimeToOrdinalDays(ey, em, ed) - 719162;
                    int64_t timeSecond = relativeTimeNanoseconds / 1000000000LL;
                    int timeNanosecond = (int)(relativeTimeNanoseconds % 1000000000LL);
                    if (timeNanosecond < 0) {
                        timeNanosecond += 1000000000;
                        timeSecond--;
                    }
                    JSTimeSpec startTs = { startEpochDays * 86400LL + timeSecond, (uint32_t)timeNanosecond };
                    JSTimeSpec endTs = { endEpochDays * 86400LL + timeSecond, (uint32_t)timeNanosecond };
                    if (!isValidEpochTimespec(&startTs) || !isValidEpochTimespec(&endTs)) {
                        context->ThrowRangeError("rounded date outside valid instant range");
                        return -1;
                    }
                } else {
                    if (!tiIsDateWithinIsoLimits(sy, sm, sd) || !tiIsDateWithinIsoLimits(ey, em, ed)) {
                        context->ThrowRangeError("rounded date outside valid ISO range");
                        return -1;
                    }
                }
                startOrd = plainDateTimeToOrdinalDays(sy, sm, sd);
                endOrd = plainDateTimeToOrdinalDays(ey, em, ed);
            }
        } else {
            while (1) {
                int endLeDestination = (endOrd < destinationOrd) || (endOrd == destinationOrd && relativeTimeNanoseconds <= destinationTimeNanoseconds);
                int destinationLeStart = (destinationOrd < startOrd) || (destinationOrd == startOrd && destinationTimeNanoseconds <= relativeTimeNanoseconds);
                if (endLeDestination && destinationLeStart)
                    break;
                if (++iterator > 10000) {
                    context->ThrowRangeError("rounded date outside valid ISO range");
                    return -1;
                }
                r1 = r2;
                r2 = r1 + increment * sign;
                switch (smallestUnit) {
                case TI_UNIT_YEAR: startYears = r1; endYears = r2; break;
                case TI_UNIT_MONTH: startMonths = r1; endMonths = r2; break;
                case TI_UNIT_WEEK: startWeeks = r1; endWeeks = r2; break;
                case TI_UNIT_DAY: startDays = r1; endDays = r2; break;
                default: break;
                }
                if (tiIsoCalendarDateAdd(oy, om, od, startYears, startMonths, startWeeks, startDays, &sy, &sm, &sd) < 0 ||
                    tiIsoCalendarDateAdd(oy, om, od, endYears, endMonths, endWeeks, endDays, &ey, &em, &ed) < 0) {
                    context->ThrowRangeError("rounded date outside valid ISO range");
                    return -1;
                }
                if (has_timeZone) {
                    int64_t startEpochDays = plainDateTimeToOrdinalDays(sy, sm, sd) - 719162;
                    int64_t endEpochDays = plainDateTimeToOrdinalDays(ey, em, ed) - 719162;
                    int64_t timeSecond = relativeTimeNanoseconds / 1000000000LL;
                    int timeNanosecond = (int)(relativeTimeNanoseconds % 1000000000LL);
                    if (timeNanosecond < 0) {
                        timeNanosecond += 1000000000;
                        timeSecond--;
                    }
                    JSTimeSpec startTs = { startEpochDays * 86400LL + timeSecond, (uint32_t)timeNanosecond };
                    JSTimeSpec endTs = { endEpochDays * 86400LL + timeSecond, (uint32_t)timeNanosecond };
                    if (!isValidEpochTimespec(&startTs) || !isValidEpochTimespec(&endTs)) {
                        context->ThrowRangeError("rounded date outside valid instant range");
                        return -1;
                    }
                } else {
                    if (!tiIsDateWithinIsoLimits(sy, sm, sd) || !tiIsDateWithinIsoLimits(ey, em, ed)) {
                        context->ThrowRangeError("rounded date outside valid ISO range");
                        return -1;
                    }
                }
                startOrd = plainDateTimeToOrdinalDays(sy, sm, sd);
                endOrd = plainDateTimeToOrdinalDays(ey, em, ed);
            }
        }
    }

    if (startOrd == endOrd) {
        *outYears = startYears; *outMonths = startMonths; *outWeeks = startWeeks; *outDays = startDays;
        return 0;
    }

    /* Compute numerator and denominator in nanoseconds */
    {
        jsInt128T dayNanoseconds = 86400000000000LL;
        if (sign == 1) {
            numerator = (jsInt128T)(destinationOrd - startOrd) * dayNanoseconds + (destinationTimeNanoseconds - relativeTimeNanoseconds);
            denominator = (jsInt128T)(endOrd - startOrd) * dayNanoseconds;
        } else {
            numerator = (jsInt128T)(startOrd - destinationOrd) * dayNanoseconds + (relativeTimeNanoseconds - destinationTimeNanoseconds);
            denominator = (jsInt128T)(startOrd - endOrd) * dayNanoseconds;
        }
    }

    /* cmp = sign( abs(2*numerator) - abs(denominator) ) */
    {
        jsInt128T twiceNumber = numerator >= 0 ? numerator * 2 : -numerator * 2;
        jsInt128T absDen = denominator >= 0 ? denominator : -denominator;
        if (twiceNumber < absDen) cmp = -1;
        else if (twiceNumber > absDen) cmp = 1;
        else cmp = 0;
    }

    /* even = (abs(r1) / increment) % 2 == 0 */
    {
        int64_t absR1 = r1 >= 0 ? r1 : -r1;
        even = (absR1 / increment) % 2 == 0;
    }

    /* Apply unsigned rounding mode */
    {
        int unsignedMode;
        switch (roundingMode) {
        case ROUND_CEIL: unsignedMode = (sign < 0) ? 0 : 1; break;
        case ROUND_FLOOR: unsignedMode = (sign < 0) ? 1 : 0; break;
        case ROUND_EXPAND: unsignedMode = 1; break;
        case ROUND_TRUNC: unsignedMode = 0; break;
        case ROUND_HALF_CEIL: unsignedMode = (sign < 0) ? 2 : 3; break;
        case ROUND_HALF_FLOOR: unsignedMode = (sign < 0) ? 3 : 2; break;
        case ROUND_HALF_EXPAND: unsignedMode = 3; break;
        case ROUND_HALF_TRUNC: unsignedMode = 2; break;
        case ROUND_HALF_EVEN: unsignedMode = 4; break;
        default: unsignedMode = 3; break;
        }

        if (numerator == 0) {
            choice = 0;
        } else if (numerator == denominator) {
            choice = 1;
        } else {
            switch (unsignedMode) {
            case 0: /* zero */ choice = 0; break;
            case 1: /* infinity */ choice = 1; break;
            case 2: /* halfZero */
                if (cmp < 0) choice = 0;
                else if (cmp > 0) choice = 1;
                else choice = 0;
                break;
            case 3: /* halfInfinity */
                if (cmp < 0) choice = 0;
                else if (cmp > 0) choice = 1;
                else choice = 1;
                break;
            case 4: /* halfEven */
                if (cmp < 0) choice = 0;
                else if (cmp > 0) choice = 1;
                else choice = even ? 0 : 1;
                break;
            default: choice = 1; break;
            }
        }
    }

    if (choice == 0) {
        ry = startYears; rm = startMonths; rw = startWeeks; rd = startDays;
    } else {
        ry = endYears; rm = endMonths; rw = endWeeks; rd = endDays;
    }

    if (doBubble && choice == 1 && smallestUnit != TI_UNIT_WEEK && smallestUnit != TI_UNIT_DAY) {
        int by, bm, bd;
        if (tiIsoCalendarDateAdd(oy, om, od, ry, rm, rw, rd, &by, &bm, &bd) < 0 ||
            !tiIsDateWithinIsoLimits(by, bm, bd)) {
            context->ThrowRangeError("rounded date outside valid ISO range");
            return -1;
        }
        tiIsoCalendarDateUntil(oy, om, od, by, bm, bd, largestUnit,
                                    outYears, outMonths, outWeeks, outDays);
    } else {
        *outYears = ry;
        *outMonths = rm;
        *outWeeks = rw;
        *outDays = rd;
    }
    return 0;
}

static const JSCFunctionListEntry jsTemporalFunctions[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Temporal", JS_PROP_CONFIGURABLE),
};

static JSValue js_date_toTemporalInstant(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    double v;
    int64_t secs;
    int32_t nsecs;
    jsInt128T totalNanoseconds;
    JSTimeSpec ts;
    
    if (context->ThisDateValue(&v, thisValue))
        return JS_EXCEPTION;
    if (isnan(v))
        return context->ThrowRangeError("invalid Date");
    
    totalNanoseconds = (jsInt128T)(int64_t)v * 1000000LL;
    secs = (int64_t)(totalNanoseconds / 1000000000LL);
    nsecs = (int32_t)(totalNanoseconds % 1000000000LL);
    if (nsecs < 0) {
        secs--;
        nsecs += 1000000000;
    }
    ts.secs = secs;
    ts.nsecs = (uint32_t)nsecs;
    return jsCreateInstant(context, &ts);
}

/* Helper for Temporal.prototype.toLocaleString using Intl.DateTimeFormat.
   Falls back to toString_func if Intl is not available. */
JSValue ti_temporal_toLocaleString(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues,
                                    int defaultMode,
                                    JSValue (*toString_func)(JSContext *, JSValueConst, int, JSValueConst *))
{
    JSValue constructor = context->GetContextValue(JS_INTL_CTOR_DATETIMEFORMAT);
    JSValue newArgumentValues[2];
    JSValue dtf, method, returnValue;

    if (JS_IsNull(constructor) || JS_IsUndefined(constructor)) {
        context->FreeValue(constructor);
        return toString_func(context, thisValue, 0, NULL);
    }

    newArgumentValues[0] = argumentCount > 0 ? context->DupValue(argumentValues[0]) : JS_UNDEFINED;
    newArgumentValues[1] = argumentCount > 1 ? context->DupValue(argumentValues[1]) : JS_UNDEFINED;

    if (JS_IsUndefined(newArgumentValues[1]) || JS_IsNull(newArgumentValues[1])) {
        context->FreeValue(newArgumentValues[1]);
        newArgumentValues[1] = context->NewObject();
        if (JS_IsException(newArgumentValues[1])) {
            context->FreeValue(newArgumentValues[0]);
            context->FreeValue(constructor);
            return JS_EXCEPTION;
        }
    }

    if (JS_IsObject(newArgumentValues[1])) {
        int hasDate = jsIntlOptionsHasDateFields(context, newArgumentValues[1]);
        int hasTime = jsIntlOptionsHasTimeFields(context, newArgumentValues[1]);
        if (hasDate < 0 || hasTime < 0) {
            context->FreeValue(newArgumentValues[0]);
            context->FreeValue(newArgumentValues[1]);
            context->FreeValue(constructor);
            return JS_EXCEPTION;
        }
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

        /* Reject incompatible style options based on Temporal type */
        if (defaultMode == 1 && hasTs) { /* date types */
            context->FreeValue(newArgumentValues[0]);
            context->FreeValue(newArgumentValues[1]);
            context->FreeValue(constructor);
            return context->ThrowTypeError("timeStyle option is not allowed for this Temporal type");
        }
        if (defaultMode == 2 && hasDs) { /* time types */
            context->FreeValue(newArgumentValues[0]);
            context->FreeValue(newArgumentValues[1]);
            context->FreeValue(constructor);
            return context->ThrowTypeError("dateStyle option is not allowed for this Temporal type");
        }

        if (!hasDs && !hasTs) {
            if (defaultMode == 0) { /* any: Instant, PlainDateTime */
                if (!hasDate && !hasTime) {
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
            } else if (defaultMode == 1) { /* date: PlainDate, PlainYearMonth, PlainMonthDay */
                if (!hasDate) {
                    context->DefinePropertyValueStr(newArgumentValues[1], CSTR("year"),
                                               context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                    context->DefinePropertyValueStr(newArgumentValues[1], CSTR("month"),
                                               context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                    context->DefinePropertyValueStr(newArgumentValues[1], CSTR("day"),
                                               context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                }
            } else if (defaultMode == 2) { /* time: PlainTime */
                if (!hasTime) {
                    context->DefinePropertyValueStr(newArgumentValues[1], CSTR("hour"),
                                               context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                    context->DefinePropertyValueStr(newArgumentValues[1], CSTR("minute"),
                                               context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                    context->DefinePropertyValueStr(newArgumentValues[1], CSTR("second"),
                                               context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                }
            }
        }
    }

    dtf = context->CallConstructor(constructor, 2, newArgumentValues);
    context->FreeValue(constructor);
    if (JS_IsException(dtf)) {
        context->FreeValue(newArgumentValues[0]);
        context->FreeValue(newArgumentValues[1]);
        return dtf;
    }

    /* Calendar mismatch check for types with calendars */
    if (JS_GetOpaque(thisValue, jsPlaindateClassId) ||
        JS_GetOpaque(thisValue, jsPlaindatetimeClassId) ||
        JS_GetOpaque(thisValue, jsPlainyearmonthClassId) ||
        JS_GetOpaque(thisValue, jsPlainmonthdayClassId)) {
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
                    int mismatch;
                    if (JS_GetOpaque(thisValue, jsPlainyearmonthClassId) ||
                        JS_GetOpaque(thisValue, jsPlainmonthdayClassId)) {
                        /* PlainYearMonth and PlainMonthDay: no ISO exemption */
                        mismatch = (dateTimeFormatCalendar && objectCalendar && strcmp(objectCalendar, dateTimeFormatCalendar) != 0);
                    } else {
                        /* PlainDate and PlainDateTime: ISO calendar is exempt */
                        mismatch = (dateTimeFormatCalendar && objectCalendar && strcmp(objectCalendar, "iso8601") != 0 &&
                                    strcmp(dateTimeFormatCalendar, "iso8601") != 0 && strcmp(objectCalendar, dateTimeFormatCalendar) != 0);
                    }
                    if (mismatch) {
                        context->FreeCString(dateTimeFormatCalendar);
                        context->FreeCString(objectCalendar);
                        context->FreeValue(dateTimeFormatCalendarValue);
                        context->FreeValue(objectCalendarValue);
                        context->FreeValue(dtf);
                        context->FreeValue(newArgumentValues[0]);
                        context->FreeValue(newArgumentValues[1]);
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

    context->FreeValue(newArgumentValues[0]);
    context->FreeValue(newArgumentValues[1]);

    method = context->GetPropertyStr(dtf, CSTR("format"));
    if (JS_IsException(method)) {
        context->FreeValue(dtf);
        return method;
    }

    returnValue = context->Call(method, dtf, 1, &thisValue);
    context->FreeValue(method);
    context->FreeValue(dtf);
    return returnValue;
}

int JSContext::AddIntrinsicTemporal()
{
    JSContext *context = this;
    JSValue globalObject, temporalObject;
    int returnValue;
    
    globalObject = JS_GetGlobalObject(context);
    temporalObject = context->NewObject();
    if (JS_IsException(temporalObject))
        goto fail;
    
    returnValue = context->SetPropertyFunctionList(temporalObject, jsTemporalFunctions,
                                     countof(jsTemporalFunctions));
    if (returnValue < 0)
        goto fail;
    
    returnValue = jsAddInstant(context, temporalObject);
    if (returnValue < 0)
        goto fail;
    
    returnValue = jsAddDuration(context, temporalObject);
    if (returnValue < 0)
        goto fail;
    
    returnValue = jsAddPlaintime(context, temporalObject);
    if (returnValue < 0)
        goto fail;
    
    returnValue = jsAddNow(context, temporalObject);
    if (returnValue < 0)
        goto fail;
    
    returnValue = jsAddPlaindate(context, temporalObject);
    if (returnValue < 0)
        goto fail;
    
    returnValue = jsAddPlaindatetime(context, temporalObject);
    if (returnValue < 0)
        goto fail;
    
    returnValue = jsAddPlainyearmonth(context, temporalObject);
    if (returnValue < 0)
        goto fail;
    
    returnValue = jsAddPlainmonthday(context, temporalObject);
    if (returnValue < 0)
        goto fail;
    
    returnValue = jsAddZoneddatetime(context, temporalObject);
    if (returnValue < 0)
        goto fail;
    
    returnValue = context->DefinePropertyValueStr(globalObject, CSTR("Temporal"), temporalObject,
                                    JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    if (returnValue < 0)
        goto fail;
    
    {
        JSValue dateConstructor = context->GetPropertyStr(globalObject, CSTR("Date"));
        if (JS_IsException(dateConstructor))
            goto fail;
        if (!JS_IsUndefined(dateConstructor)) {
            JSValue datePrototype = context->GetPropertyStr(dateConstructor, CSTR("prototype"));
            if (JS_IsException(datePrototype)) {
                context->FreeValue(dateConstructor);
                goto fail;
            }
            if (!JS_IsUndefined(datePrototype)) {
                JSValue func = context->NewCFunction(js_date_toTemporalInstant, CSTR("toTemporalInstant"), 0);
                context->DefinePropertyValueStr(datePrototype, CSTR("toTemporalInstant"), func,
                                          JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
                context->FreeValue(datePrototype);
            }
            context->FreeValue(dateConstructor);
        }
    }
    
    context->FreeValue(globalObject);
    return 0;
    
fail:
    context->FreeValue(temporalObject);
    context->FreeValue(globalObject);
    return -1;
}
int tiIsMinusZeroYear(const char *str)
{
    /* Reject extended year -000000 (minus zero) per ISO 8601 / Temporal spec */
    if (str[0] == '-' && str[1] == '0' && str[2] == '0' &&
        str[3] == '0' && str[4] == '0' && str[5] == '0' && str[6] == '0') {
        char c = str[7];
        if (c == '\0' || c == '-' || c == 'T')
            return 1;
    }
    return 0;
}
static int tiIsValidPlainOffsetString(const char *str)
{
    size_t length = strlen(str);
    int h1, h2, m1, m2, s1, s2, i;
    
    if (length < 3 || length > 19)
        return 0;
    if (str[0] != '+' && str[0] != '-')
        return 0;

    if (length == 3) {
        /* ±HH */
        h1 = str[1] - '0';
        h2 = str[2] - '0';
        if (h1 < 0 || h1 > 9 || h2 < 0 || h2 > 9)
            return 0;
        if (h1 * 10 + h2 > 23)
            return 0;
        return 1;
    }
    
    if (length == 5) {
        /* ±HHMM */
        h1 = str[1] - '0';
        h2 = str[2] - '0';
        m1 = str[3] - '0';
        m2 = str[4] - '0';
        if (h1 < 0 || h1 > 9 || h2 < 0 || h2 > 9 || m1 < 0 || m1 > 5 || m2 < 0 || m2 > 9)
            return 0;
        if (h1 * 10 + h2 > 23)
            return 0;
        return 1;
    }
    
    if (length == 6) {
        /* ±HH:MM */
        if (str[3] != ':')
            return 0;
        h1 = str[1] - '0';
        h2 = str[2] - '0';
        m1 = str[4] - '0';
        m2 = str[5] - '0';
        if (h1 < 0 || h1 > 9 || h2 < 0 || h2 > 9 || m1 < 0 || m1 > 5 || m2 < 0 || m2 > 9)
            return 0;
        if (h1 * 10 + h2 > 23)
            return 0;
        return 1;
    }
    
    if (length >= 9) {
        /* ±HH:MM:SS or ±HH:MM:SS.fraction */
        if (str[3] != ':' || str[6] != ':')
            return 0;
        h1 = str[1] - '0';
        h2 = str[2] - '0';
        m1 = str[4] - '0';
        m2 = str[5] - '0';
        s1 = str[7] - '0';
        s2 = str[8] - '0';
        if (h1 < 0 || h1 > 9 || h2 < 0 || h2 > 9 || m1 < 0 || m1 > 5 || m2 < 0 || m2 > 9 ||
            s1 < 0 || s1 > 5 || s2 < 0 || s2 > 9)
            return 0;
        if (h1 * 10 + h2 > 23 || m1 * 10 + m2 > 59)
            return 0;
        if (length == 9)
            return 1;
        if (str[9] != '.')
            return 0;
        for (i = 10; i < (int)length; i++) {
            if (str[i] < '0' || str[i] > '9')
                return 0;
        }
        return 1;
    }
    
    return 0;
}
int tiIsMinusZero(JSValueConst v)
{
    /* Check if JS value is -0 (negative zero float64) */
    if (v.tag() == JS_TAG_FLOAT64) {
        double d = v.asFloat64();
        if (d == 0.0) {
            union { double d; uint64_t u; } u;
            u.d = d;
            if (u.u == 0x8000000000000000ULL)
                return 1;
        }
    }
    return 0;
}
void tiFormatCanonicalTimezone(int64_t offsetNanoseconds, int isUtc, char *out, size_t out_size)
{
    if (isUtc) {
        pstrcpy(out, (int)out_size, "UTC");
    } else {
        int64_t absNanoseconds = llabs(offsetNanoseconds);
        int hours = (int)(absNanoseconds / (3600LL * 1000000000LL));
        int minutes = (int)((absNanoseconds % (3600LL * 1000000000LL)) / (60LL * 1000000000LL));
        snprintf(out, out_size, "%c%02d:%02d", (offsetNanoseconds >= 0) ? '+' : '-', hours, minutes);
    }
}

/* Append calendar annotation to a string buffer.
   calendarName: 0=auto, 1=always, 2=critical, 3=never.
   Appends when calendarName is always/critical, or when auto and calendar is not ISO8601. */
void tiAppendCalendarAnnotation(char *buffer, int buf_size, CalendarType cal, int calendarName)
{
    const char *calendarString;
    if (calendarName == 3)
        return;
    if (calendarName == 0 && cal == CAL_ISO8601)
        return;
    calendarString = tiCalendarEnumToString(cal);
    if (!calendarString)
        return;
    if (calendarName == 2)
        pstrcat(buffer, buf_size, "[!u-ca=");
    else
        pstrcat(buffer, buf_size, "[u-ca=");
    pstrcat(buffer, buf_size, calendarString);
    pstrcat(buffer, buf_size, "]");
}

int tiCanonicalizeTimezoneIdentifier(const char *str, int64_t offsetNanoseconds, char *out, size_t out_size)
{
    size_t length = strlen(str);
    const char *bracketOpen = strchr(str, '[');
    if (bracketOpen) {
        const char *bracketClose = strchr(bracketOpen, ']');
        if (bracketClose && bracketClose[1] == '\0') {
            int innerLength = (int)(bracketClose - bracketOpen - 1);
            if (innerLength > 0 && innerLength < (int)out_size) {
                memcpy(out, bracketOpen + 1, (size_t)innerLength);
                out[innerLength] = '\0';
                if (out[0] == 'u' || out[0] == 'U') {
                    if ((out[1] == 't' || out[1] == 'T') &&
                        (out[2] == 'c' || out[2] == 'C') && out[3] == '\0')
                        pstrcpy(out, (int)out_size, "UTC");
                }
                return 0;
            }
        }
    } else {
        int isUtc = (length == 3 && (str[0] == 'U' || str[0] == 'u') &&
                      (str[1] == 'T' || str[1] == 't') &&
                      (str[2] == 'C' || str[2] == 'c'));
        if (!isUtc && length > 0 && (str[length - 1] == 'Z' || str[length - 1] == 'z'))
            isUtc = 1;
        if (!isUtc && offsetNanoseconds == 0 && length > 0 &&
            str[0] != '+' && str[0] != '-' && str[0] != 'Z' && str[0] != 'z') {
            /* Accept IANA time zone names */
            int isIana = 1;
            size_t i;
            for (i = 0; i < length; i++) {
                char c = str[i];
                if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                      (c >= '0' && c <= '9') || c == '/' || c == '_' || c == '-' || c == '+')) {
                    isIana = 0;
                    break;
                }
            }
            if (isIana) {
                pstrcpy(out, (int)out_size, str);
                return 0;
            }
            return -1;
        }
        tiFormatCanonicalTimezone(offsetNanoseconds, isUtc, out, out_size);
        if (out[0] == 'u' || out[0] == 'U') {
            if ((out[1] == 't' || out[1] == 'T') &&
                (out[2] == 'c' || out[2] == 'C') && out[3] == '\0')
                pstrcpy(out, (int)out_size, "UTC");
        }
        return 0;
    }
    return -1;
}
int tiValidateConstructorCalendar(JSContext *context, JSValueConst v, CalendarType *out)
{
    const char *cal;
    size_t length;
    char *lower;
    int i;

    if (JS_IsUndefined(v)) {
        *out = CAL_ISO8601;
        return 0;
    }

    if (!JS_IsString(v)) {
        context->ThrowTypeError("calendar must be a string");
        return -1;
    }

    cal = context->ToCString(v);
    if (!cal)
        return -1;
    length = strlen(cal);
    if (length == 0) {
        context->FreeCString(cal);
        return context->ThrowRangeError("invalid calendar ID"), -1;
    }

    lower = (char*)jsMalloc(context, length + 1);
    if (!lower) {
        context->FreeCString(cal);
        return -1;
    }
    for (i = 0; i < (int)length; i++) {
        char c = cal[i];
        lower[i] = (c >= 'A' && c <= 'Z') ? (c + ('a' - 'A')) : c;
    }
    lower[length] = '\0';

    if (!strcmp(lower, "ethiopic-amete-alem"))
        *out = CAL_ETHIOAA;
    else if (!strcmp(lower, "islamicc"))
        *out = CAL_ISLAMIC_CIVIL;
    else
        *out = tiCalendarStringToEnum(lower);

    jsFree(context, lower);
    context->FreeCString(cal);

    if (*out == CAL_UNKNOWN)
        return context->ThrowRangeError("invalid calendar ID"), -1;
    return 0;
}
int tiValidateTimezoneIdentifier(JSContext *context, JSValueConst v, const char **outString)
{
    const char *str;
    size_t length, i;

    if (JS_IsUndefined(v)) {
        *outString = NULL;
        return 0;
    }
    if (!JS_IsString(v)) {
        context->ThrowTypeError("timeZone must be a string");
        return -1;
    }
    str = context->ToCString(v);
    if (!str)
        return -1;
    length = strlen(str);
    if (length == 0) {
        context->FreeCString(str);
        return context->ThrowRangeError("invalid time zone"), -1;
    }
    /* Canonicalize UTC */
    if (length == 3 &&
        (str[0] == 'U' || str[0] == 'u') &&
        (str[1] == 'T' || str[1] == 't') &&
        (str[2] == 'C' || str[2] == 'c')) {
        context->FreeCString(str);
        {
            JSValue utcValue = context->NewString(CSTR("UTC"));
            *outString = context->ToCString(utcValue);
            context->FreeValue(utcValue);
        }
        return 1;
    }
    /* Reject strings that look like ISO date-time strings.
       ISO date-time strings start with a digit and contain 'T' with digits/colons.
       Plain IANA names like Etc/GMT+1 may contain 't' and digits but don't start with digits. */
    if (length > 0 && (str[0] >= '0' && str[0] <= '9')) {
        for (i = 0; i < length; i++) {
            char c = str[i];
            if (c == 'T' || c == 't') {
                int hasDigitOrColon = 0;
                size_t j;
                for (j = 0; j < length; j++) {
                    char d = str[j];
                    if ((d >= '0' && d <= '9') || d == ':') {
                        hasDigitOrColon = 1;
                        break;
                    }
                }
                if (hasDigitOrColon) {
                    context->FreeCString(str);
                    return context->ThrowRangeError("invalid time zone"), -1;
                }
                break;
            }
        }
    }
    /* Reject legacy non-IANA 3-letter abbreviations */
    if (length == 3 && str[0] >= 'A' && str[0] <= 'Z' &&
        str[1] >= 'A' && str[1] <= 'Z' && str[2] >= 'A' && str[2] <= 'Z') {
        static const CString legacyNonIana[] = {
            CSTR("ACT"), CSTR("AET"), CSTR("AGT"), CSTR("ART"), CSTR("AST"), CSTR("BET"), CSTR("BST"), CSTR("CAT"),
            CSTR("CNT"), CSTR("CST"), CSTR("CTT"), CSTR("EAT"), CSTR("ECT"), CSTR("IET"), CSTR("IST"), CSTR("JST"),
            CSTR("MIT"), CSTR("NET"), CSTR("NST"), CSTR("PLT"), CSTR("PNT"), CSTR("PRT"), CSTR("PST"), CSTR("SST"),
            CSTR("VST")
        };
        int isLegacy = 0;
        size_t j;
        for (j = 0; j < sizeof(legacyNonIana) / sizeof(legacyNonIana[0]); j++) {
            if (legacyNonIana[j].EqualsNul(str)) {
                isLegacy = 1;
                break;
            }
        }
        if (isLegacy) {
            context->FreeCString(str);
            return context->ThrowRangeError("invalid time zone"), -1;
        }
    }
    /* An offset time zone identifier or an available named time zone
       identifier (GetAvailableNamedTimeZoneIdentifier is not empty) */
    if (str[0] == '+' || str[0] == '-') {
        int64_t offsetNanoseconds;
        if (tiParseTemporalTimezoneString(str, &offsetNanoseconds) < 0) {
            context->FreeCString(str);
            return context->ThrowRangeError("invalid time zone"), -1;
        }
    }
    *outString = str;
    return 1;
}

int isValidEpochTimespec(const JSTimeSpec *ts)
{
    if (ts->secs > INSTANT_MAX_SECS || ts->secs < -INSTANT_MAX_SECS)
        return 0;
    if (ts->secs == INSTANT_MAX_SECS && ts->nsecs != 0)
        return 0;
    return 1;
}

JSValue tiTimespecToBigint(JSContext *context, const JSTimeSpec *ts)
{
    jsInt128T totalNanoseconds = tiTimespecToNanoseconds(ts);
    return context->NewBigInt128((uint64_t)totalNanoseconds, (uint64_t)(totalNanoseconds >> 64));
}

int tiBigintToTimespec(JSContext *context, JSValueConst value, JSTimeSpec *ts)
{
    uint64_t low, high;
    int returnValue;
    jsInt128T totalNanoseconds;

    returnValue = context->ToBigInt128(&low, &high, value);
    if (returnValue < 0)
        return -1;
    if (returnValue > 0) {
        context->ThrowRangeError("epochNanoseconds out of range");
        return -1;
    }
    totalNanoseconds = (jsInt128T)low + ((jsInt128T)(int64_t)high << 64);
    if (totalNanoseconds / 1000000000LL > INT64_MAX ||
        totalNanoseconds / 1000000000LL < INT64_MIN) {
        context->ThrowRangeError("epochNanoseconds out of range");
        return -1;
    }
    tiNanosecondsToTimespec(totalNanoseconds, ts);
    return 0;
}
