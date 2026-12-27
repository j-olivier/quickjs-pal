#ifndef TIMEZONE_H
#define TIMEZONE_H

#include <stdint.h>
#include "util/cutils.h"

typedef struct {
    int64_t startSecond;
    int32_t offset_sec;
} TZTransition;

typedef struct {
    const char *canonical_name;
    const TZTransition *transitions;
    int transitionCount;
} TZData;

typedef struct {
    const char *alias;
    int canonicalId;
} TZAlias;

/* Generated data (in tzdata_generated.c) */
extern const int tiTimeZoneZoneCount;
extern const TZData tiTimeZoneZoneData[];
extern const TZAlias tiTimeZoneAliases[];
extern const int tiTimeZoneAliasCount;
extern const char * const tiTimeZoneNames[];
extern const int tiTimeZoneNameCount;

typedef struct {
    const char *region;
    const char *zones; /* zone names, zero separated, sorted */
} TiTzRegion;
extern const TiTzRegion tiTimeZoneRegionTable[];
extern const int tiTimeZoneRegionCount;

/* Lookup functions */
int tiTimeZoneFindId(const char *name);
int tiTimeZoneOffsetAtSecond(int timeZoneId, int64_t epochSecond);
int tiTimeZonePreviousOffsetAtSecond(int timeZoneId, int64_t epochSecond);
int64_t tiTimeZoneNextTransitionSecond(int timeZoneId, int64_t epochSecond);
int64_t tiTimeZoneNextTransitionAt(int timeZoneId, int64_t epochSecond, int epochNanosecond);
int64_t tiTimeZonePreviousTransitionAt(int timeZoneId, int64_t epochSecond, int epochNanosecond);


/* Timezone alias canonicalization and equality */
const char *tiCanonicalizeTimezoneAlias(const char *tz);
int tiTimezonesAreEqual(const char *tz1, const char *tz2);

/* Return TRUE if the named time zone identifier is available, i.e. it is a
   primary or non-primary (alias) identifier known to the database. */
BOOL tiTimeZoneCanBeNamed(const char *name);

/* Convert local wall-clock time to UTC epoch for a named timezone.
   dis_idx: 0=earlier, 1=later, 2=compatible, 3=reject.
   Returns 0 on success, -1 if reject disambiguation throws (caller should throw RangeError).
   On success, *out_utc_sec and *out_offset_sec are set. */
int tiTimeZoneLocalToUtc(int timeZoneId, int64_t localSecond, int disIndex,
                        int64_t *outUtcSecond, int *outOffsetSecond);
int64_t tiGetStartOfDaySecond(int timeZoneId, int64_t localDayStartSecond);

#endif
