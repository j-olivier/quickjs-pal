#include <string.h>
#include <stdint.h>
#include "timezone.h"
#include "util/cutils.h"

static const char * const timeZoneAliases[][2] = {
    {"America/Atka", "America/Adak"},
    {"America/Knox_IN", "America/Indiana/Knox"},
    {"Asia/Ashkhabad", "Asia/Ashgabat"},
    {"Asia/Calcutta", "Asia/Kolkata"},
    {"Asia/Dacca", "Asia/Dhaka"},
    {"Asia/Istanbul", "Europe/Istanbul"},
    {"Asia/Macao", "Asia/Macau"},
    {"Asia/Saigon", "Asia/Ho_Chi_Minh"},
    {"Asia/Tel_Aviv", "Asia/Jerusalem"},
    {"Asia/Thimbu", "Asia/Thimphu"},
    {"Asia/Ujung_Pandang", "Asia/Makassar"},
    {"Asia/Ulan_Bator", "Asia/Ulaanbaatar"},
    {"Atlantic/Faeroe", "Atlantic/Faroe"},
    {"Australia/ACT", "Australia/Sydney"},
    {"Australia/Canberra", "Australia/Sydney"},
    {"Australia/LHI", "Australia/Lord_Howe"},
    {"Australia/North", "Australia/Darwin"},
    {"Australia/NSW", "Australia/Sydney"},
    {"Australia/Queensland", "Australia/Brisbane"},
    {"Australia/South", "Australia/Adelaide"},
    {"Australia/Tasmania", "Australia/Hobart"},
    {"Australia/Victoria", "Australia/Melbourne"},
    {"Australia/West", "Australia/Perth"},
    {"Australia/Yancowinna", "Australia/Broken_Hill"},
    {"Brazil/Acre", "America/Rio_Branco"},
    {"Brazil/DeNoronha", "America/Noronha"},
    {"Brazil/East", "America/Sao_Paulo"},
    {"Brazil/West", "America/Manaus"},
    {"Canada/Atlantic", "America/Halifax"},
    {"Canada/Central", "America/Winnipeg"},
    {"Canada/Eastern", "America/Toronto"},
    {"Canada/Mountain", "America/Edmonton"},
    {"Canada/Newfoundland", "America/St_Johns"},
    {"Canada/Pacific", "America/Vancouver"},
    {"Canada/Saskatchewan", "America/Regina"},
    {"Canada/Yukon", "America/Whitehorse"},
    {"Chile/Continental", "America/Santiago"},
    {"Chile/EasterIsland", "Pacific/Easter"},
    {"Cuba", "America/Havana"},
    {"Egypt", "Africa/Cairo"},
    {"Eire", "Europe/Dublin"},
    {"Europe/Belfast", "Europe/London"},
    {"Europe/Tiraspol", "Europe/Chisinau"},
    {"Hongkong", "Asia/Hong_Kong"},
    {"Iceland", "Atlantic/Reykjavik"},
    {"Iran", "Asia/Tehran"},
    {"Israel", "Asia/Jerusalem"},
    {"Jamaica", "America/Jamaica"},
    {"Japan", "Asia/Tokyo"},
    {"Kwajalein", "Pacific/Kwajalein"},
    {"Libya", "Africa/Tripoli"},
    {"Mexico/BajaNorte", "America/Tijuana"},
    {"Mexico/BajaSur", "America/Mazatlan"},
    {"Mexico/General", "America/Mexico_City"},
    {"NZ", "Pacific/Auckland"},
    {"NZ-CHAT", "Pacific/Chatham"},
    {"Navajo", "America/Denver"},
    {"Pacific/Samoa", "Pacific/Pago_Pago"},
    {"Poland", "Europe/Warsaw"},
    {"Portugal", "Europe/Lisbon"},
    {"PRC", "Asia/Shanghai"},
    {"ROC", "Asia/Taipei"},
    {"ROK", "Asia/Seoul"},
    {"Singapore", "Asia/Singapore"},
    {"Turkey", "Europe/Istanbul"},
    {"US/Alaska", "America/Anchorage"},
    {"US/Aleutian", "America/Adak"},
    {"US/Arizona", "America/Phoenix"},
    {"US/Central", "America/Chicago"},
    {"US/East-Indiana", "America/Indiana/Indianapolis"},
    {"US/Eastern", "America/New_York"},
    {"US/Hawaii", "Pacific/Honolulu"},
    {"US/Indiana-Starke", "America/Indiana/Knox"},
    {"US/Michigan", "America/Detroit"},
    {"US/Mountain", "America/Denver"},
    {"US/Pacific", "America/Los_Angeles"},
    {"US/Samoa", "Pacific/Pago_Pago"},
    {"W-SU", "Europe/Moscow"},
};

static const char *tiTimeZoneCanonicalName(int timeZoneId) {
    if (timeZoneId < 0 || timeZoneId >= tiTimeZoneZoneCount)
        return NULL;
    return tiTimeZoneZoneData[timeZoneId].canonical_name;
}

const char *tiCanonicalizeTimezoneAlias(const char *tz)
{
    int i;
    int n = (int)(sizeof(timeZoneAliases) / sizeof(timeZoneAliases[0]));
    for (i = 0; i < n; i++) {
        if (strcmp(tz, timeZoneAliases[i][0]) == 0)
            return timeZoneAliases[i][1];
        if (strcmp(tz, timeZoneAliases[i][1]) == 0)
            return timeZoneAliases[i][1];
    }
    int id = tiTimeZoneFindId(tz);
    if (id >= 0) {
        const char *canon = tiTimeZoneCanonicalName(id);
        if (canon)
            return canon;
    }
    return tz;
}

BOOL tiTimezonesAreEqual(const char *tz1, const char *tz2)
{
    if (strcmp(tz1, tz2) == 0)
        return TRUE;
    if (strcasecmp(tz1, tz2) == 0)
        return TRUE;
    const char *c1 = tiCanonicalizeTimezoneAlias(tz1);
    const char *c2 = tiCanonicalizeTimezoneAlias(tz2);
    return strcmp(c1, c2) == 0;
}

int tiTimeZoneFindId(const char *name) {
    int i;
    for (i = 0; i < tiTimeZoneAliasCount; i++) {
        if (strcasecmp(name, tiTimeZoneAliases[i].alias) == 0)
            return tiTimeZoneAliases[i].canonicalId;
    }
    for (i = 0; i < tiTimeZoneZoneCount; i++) {
        if (strcasecmp(name, tiTimeZoneZoneData[i].canonical_name) == 0)
            return i;
    }
    return -1;
}

/* Return TRUE if the named time zone identifier is available, i.e. it is a
   primary or non-primary (alias) identifier known to the database. */
BOOL tiTimeZoneCanBeNamed(const char *name)
{
    int i, n;

    n = tiTimeZoneNameCount;
    for (i = 0; i < n; i++) {
        if (strcasecmp(name, tiTimeZoneNames[i]) == 0)
            return TRUE;
    }
    /* fallback for the aliases maintained below in case zoneinfo lacks them */
    n = (int)(sizeof(timeZoneAliases) / sizeof(timeZoneAliases[0]));
    for (i = 0; i < n; i++) {
        if (strcasecmp(name, timeZoneAliases[i][0]) == 0 ||
            strcasecmp(name, timeZoneAliases[i][1]) == 0)
            return TRUE;
    }
    return FALSE;
}

int tiTimeZoneOffsetAtSecond(int timeZoneId, int64_t epochSecond) {
    const TZData *tz;
    const TZTransition *tr;
    int n, lo, hi, mid;
    if (timeZoneId < 0 || timeZoneId >= tiTimeZoneZoneCount)
        return 0;
    tz = &tiTimeZoneZoneData[timeZoneId];
    tr = tz->transitions;
    n = tz->transitionCount;
    lo = 0;
    hi = n;
    while (lo < hi) {
        mid = (lo + hi) >> 1;
        if (tr[mid].startSecond <= epochSecond)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo > 0)
        return tr[lo - 1].offset_sec;
    return 0;
}

int64_t tiTimeZoneNextTransitionSecond(int timeZoneId, int64_t epochSecond) {
    const TZData *tz;
    const TZTransition *tr;
    int n, lo, hi, mid;
    if (timeZoneId < 0 || timeZoneId >= tiTimeZoneZoneCount)
        return INT64_MIN;
    tz = &tiTimeZoneZoneData[timeZoneId];
    tr = tz->transitions;
    n = tz->transitionCount;
    lo = 0;
    hi = n;
    while (lo < hi) {
        mid = (lo + hi) >> 1;
        if (tr[mid].startSecond <= epochSecond)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < n)
        return tr[lo].startSecond;
    return INT64_MIN;
}

int64_t tiTimeZoneNextTransitionAt(int timeZoneId, int64_t epochSecond, int epochNanosecond) {
    const TZData *tz;
    const TZTransition *tr;
    int n, lo, hi, mid;
    if (timeZoneId < 0 || timeZoneId >= tiTimeZoneZoneCount)
        return INT64_MIN;
    tz = &tiTimeZoneZoneData[timeZoneId];
    tr = tz->transitions;
    n = tz->transitionCount;
    lo = 0;
    hi = n;
    while (lo < hi) {
        mid = (lo + hi) >> 1;
        if (tr[mid].startSecond < epochSecond || (tr[mid].startSecond == epochSecond && epochNanosecond >= 0))
            lo = mid + 1;
        else
            hi = mid;
    }
    /* Skip no-op transitions where the offset doesn't change */
    while (lo < n && tr[lo].offset_sec == tr[lo - 1].offset_sec)
        lo++;
    if (lo < n)
        return tr[lo].startSecond;
    return INT64_MIN;
}

int64_t tiTimeZonePreviousTransitionAt(int timeZoneId, int64_t epochSecond, int epochNanosecond) {
    const TZData *tz;
    const TZTransition *tr;
    int n, lo, hi, mid;
    if (timeZoneId < 0 || timeZoneId >= tiTimeZoneZoneCount)
        return INT64_MIN;
    tz = &tiTimeZoneZoneData[timeZoneId];
    tr = tz->transitions;
    n = tz->transitionCount;
    lo = 0;
    hi = n;
    while (lo < hi) {
        mid = (lo + hi) >> 1;
        if (tr[mid].startSecond < epochSecond || (tr[mid].startSecond == epochSecond && epochNanosecond > 0))
            lo = mid + 1;
        else
            hi = mid;
    }
    /* Skip no-op transitions where the offset doesn't change */
    {
        int i = lo - 1;
        while (i >= 1 && tr[i].offset_sec == tr[i - 1].offset_sec)
            i--;
        if (i >= 1)
            return tr[i].startSecond;
    }
    return INT64_MIN;
}

int tiTimeZonePreviousOffsetAtSecond(int timeZoneId, int64_t epochSecond) {
    const TZData *tz;
    const TZTransition *tr;
    int n, lo, hi, mid;
    if (timeZoneId < 0 || timeZoneId >= tiTimeZoneZoneCount)
        return 0;
    tz = &tiTimeZoneZoneData[timeZoneId];
    tr = tz->transitions;
    n = tz->transitionCount;
    lo = 0;
    hi = n;
    while (lo < hi) {
        mid = (lo + hi) >> 1;
        if (tr[mid].startSecond <= epochSecond)
            lo = mid + 1;
        else
            hi = mid;
    }
    /* lo-1 is the active transition, lo-2 is the previous one */
    if (lo > 1)
        return tr[lo - 2].offset_sec;
    return tr[0].offset_sec;
}

/* Convert local wall-clock time to UTC epoch for a named timezone.
   dis_idx: 0=earlier, 1=later, 2=compatible, 3=reject.
   Returns 0 on success, -1 if reject disambiguation throws (caller should throw RangeError).
   On success, *out_utc_sec and *out_offset_sec are set. */
int tiTimeZoneLocalToUtc(int timeZoneId, int64_t localSecond, int disIndex,
                        int64_t *outUtcSecond, int *outOffsetSecond)
{
    int64_t guessSecond = localSecond;
    int iterator;
    int converged = 0;
    int64_t utc1 = 0;
    int offset1 = 0;

    for (iterator = 0; iterator < 4; iterator++) {
        int offset_sec = tiTimeZoneOffsetAtSecond(timeZoneId, guessSecond);
        int64_t newSecond = localSecond - offset_sec;
        if (newSecond == guessSecond) {
            utc1 = guessSecond;
            offset1 = offset_sec;
            converged = 1;
            break;
        }
        guessSecond = newSecond;
    }

    if (converged) {
        /* Check for ambiguity (overlap): another candidate with prev offset */
        int previousOffset = tiTimeZonePreviousOffsetAtSecond(timeZoneId, utc1);
        if (previousOffset != offset1) {
            int64_t cand2 = localSecond - previousOffset;
            if (cand2 != utc1 && tiTimeZoneOffsetAtSecond(timeZoneId, cand2) == previousOffset) {
                /* Two candidates - sort by UTC time */
                int64_t earlierUtc, laterUtc;
                int earlierOffset, laterOffset;
                if (cand2 < utc1) {
                    earlierUtc = cand2;
                    earlierOffset = previousOffset;
                    laterUtc = utc1;
                    laterOffset = offset1;
                } else {
                    earlierUtc = utc1;
                    earlierOffset = offset1;
                    laterUtc = cand2;
                    laterOffset = previousOffset;
                }
                if (disIndex == 3) /* reject */
                    return -1;
                if (disIndex == 1) { /* later */
                    *outUtcSecond = laterUtc;
                    *outOffsetSecond = laterOffset;
                } else { /* compatible / earlier */
                    *outUtcSecond = earlierUtc;
                    *outOffsetSecond = earlierOffset;
                }
                return 0;
            }
        }
        /* Single candidate */
        *outUtcSecond = utc1;
        *outOffsetSecond = offset1;
        return 0;
    } else {
        /* Gap - no converged value */
        int64_t guess1 = guessSecond;
        int offsetGuess1 = tiTimeZoneOffsetAtSecond(timeZoneId, guess1);
        int64_t guess2 = localSecond - offsetGuess1;
        int offsetGuess2 = tiTimeZoneOffsetAtSecond(timeZoneId, guess2);
        int64_t mappedLocal1 = guess1 + offsetGuess1;
        int64_t mappedLocal2 = guess2 + offsetGuess2;

        if (disIndex == 3) /* reject */
            return -1;

        if (disIndex == 0) { /* earlier: use candidate mapping to earlier local time */
            if (mappedLocal1 < mappedLocal2) {
                *outUtcSecond = guess1;
                *outOffsetSecond = offsetGuess1;
            } else {
                *outUtcSecond = guess2;
                *outOffsetSecond = offsetGuess2;
            }
        } else { /* compatible / later */
            if (mappedLocal1 > mappedLocal2) {
                *outUtcSecond = guess1;
                *outOffsetSecond = offsetGuess1;
            } else {
                *outUtcSecond = guess2;
                *outOffsetSecond = offsetGuess2;
            }
        }
        return 0;
    }
}

/* GetStartOfDay: return the UTC epoch for the start of a local day.
   Uses the spec GetStartOfDay algorithm:
   - Try earlier disambiguation for midnight local time
   - If midnight maps back correctly, that's the start of day
   - Otherwise (gap at midnight), return the next transition after (midnight - 1 day)
   Returns the UTC epoch, or INT64_MIN on error (should not happen for valid days). */
int64_t tiGetStartOfDaySecond(int timeZoneId, int64_t localDayStartSecond)
{
    int64_t utcSecond;
    int outOffsetSecond;
    if (tiTimeZoneLocalToUtc(timeZoneId, localDayStartSecond, 0, &utcSecond, &outOffsetSecond) < 0)
        return INT64_MIN;
    if (utcSecond + tiTimeZoneOffsetAtSecond(timeZoneId, utcSecond) == localDayStartSecond)
        return utcSecond;
    /* Gap at midnight: return the next transition after (midnight - 1 day) */
    {
        int64_t nextTrans = tiTimeZoneNextTransitionSecond(timeZoneId, localDayStartSecond - 86400LL);
        if (nextTrans != INT64_MIN)
            return nextTrans;
    }
    return utcSecond;
}
