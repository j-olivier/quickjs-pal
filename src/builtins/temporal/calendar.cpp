/*
 * QuickJS Temporal calendar arithmetic and properties
 */

#include <string.h>
#include "util/cutils.h"
#include "calendar.h"
#include "temporal_private.h"

const int tiIsoMonthDays[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

/* List of built-in calendar identifiers per spec AvailableCalendars().
   Order matches the CalendarType enum. */
const CString tiCalendarNames[] = {
    CSTR("buddhist"), CSTR("chinese"), CSTR("coptic"), CSTR("dangi"), CSTR("ethioaa"), CSTR("ethiopic"),
    CSTR("gregory"), CSTR("hebrew"), CSTR("indian"), CSTR("islamic-civil"), CSTR("islamic-tbla"),
    CSTR("islamic-umalqura"), CSTR("iso8601"), CSTR("japanese"), CSTR("persian"), CSTR("roc")
};

CalendarType tiCalendarStringToEnum(const char *str)
{
    int i;
    for (i = 0; i < CAL_COUNT; i++) {
        if (tiCalendarNames[i].EqualsNul(str))
            return (CalendarType)i;
    }
    if (!strcmp(str, "ethiopic-amete-alem"))
        return CAL_ETHIOAA;
    if (!strcmp(str, "islamicc"))
        return CAL_ISLAMIC_CIVIL;
    return CAL_UNKNOWN;
}

/* the names are built from string literals, so .p is nul-terminated */
const char *tiCalendarEnumToString(CalendarType cal)
{
    if (cal >= 0 && cal < CAL_COUNT)
        return tiCalendarNames[cal].p;
    return NULL;
}

CString tiCalendarName(CalendarType cal)
{
    if (cal >= 0 && cal < CAL_COUNT)
        return tiCalendarNames[cal];
    return CString();
}

/* Compressed Chinese/Dangi calendar data (3 bytes per entry) */
typedef struct {
    uint8_t data[3];
} ChineseCalendarEntry;

static inline int cceCnyMonth(const ChineseCalendarEntry *e) {
    return (e->data[0] & 1) + 1;
}
static inline int cceCnyDay(const ChineseCalendarEntry *e) {
    return ((e->data[0] >> 1) & 0x1F) + 1;
}
static inline int cceLeapMonth(const ChineseCalendarEntry *e) {
    return ((e->data[0] >> 6) & 3) | ((e->data[1] & 3) << 2);
}
static inline int cceNumberMonths(const ChineseCalendarEntry *e) {
    return cceLeapMonth(e) ? 13 : 12;
}
static inline uint32_t cceMonthBitmap(const ChineseCalendarEntry *e) {
    return ((e->data[1] >> 2) & 0x3F) | ((uint32_t)(e->data[2] & 0x7F) << 6);
}
static inline int cceMonthLength(const ChineseCalendarEntry *e, int monthIndex) {
    return (cceMonthBitmap(e) & (1U << monthIndex)) ? 30 : 29;
}

/* ============================================================================
   Chinese calendar data
   ============================================================================ */

static const ChineseCalendarEntry chineseCalendarData[] = {
    {{48, 181, 42}}, {{25, 88, 43}}, {{5, 80, 23}}, {{172, 164, 54}}, {{21, 36, 59}}, 
    {{252, 41, 58}}, {{35, 44, 26}}, {{13, 156, 52}}, {{118, 89, 37}}, {{27, 108, 37}}, 
    {{7, 104, 43}}, {{240, 80, 91}}, {{25, 80, 29}}, {{1, 36, 29}}, {{168, 44, 90}}, 
    {{17, 76, 42}}, {{184, 173, 84}}, {{31, 180, 20}}, {{9, 180, 37}}, {{50, 169, 45}}, 
    {{27, 168, 54}}, {{5, 144, 46}}, {{236, 20, 109}}, {{21, 36, 53}}, {{252, 85, 106}}, 
    {{35, 84, 42}}, {{13, 180, 20}}, {{116, 181, 42}}, {{29, 212, 42}}, {{7, 168, 54}}, 
    {{48, 145, 118}}, {{25, 144, 58}}, {{67, 42, 117}}, {{39, 40, 53}}, {{17, 88, 42}}, 
    {{184, 217, 84}}, {{33, 104, 21}}, {{9, 84, 43}}, {{50, 41, 91}}, {{27, 72, 29}}, 
    {{5, 148, 58}}, {{236, 40, 53}}, {{19, 44, 25}}, {{250, 93, 42}}, {{35, 172, 42}}, 
    {{13, 104, 21}}, {{116, 85, 45}}, {{29, 164, 46}}, {{9, 72, 29}}, {{46, 149, 108}}, 
    {{23, 148, 44}}, {{1, 46, 105}}, {{39, 52, 37}}, {{15, 180, 42}}, {{248, 169, 85}}, 
    {{33, 208, 22}}, {{11, 164, 54}}, {{114, 73, 117}}, {{27, 72, 54}}, {{5, 148, 52}}, 
    {{236, 52, 105}}, {{19, 88, 41}}, {{58, 214, 74}}, {{35, 88, 43}}, {{15, 80, 27}}, 
    {{116, 165, 54}}, {{29, 36, 59}}, {{9, 72, 58}}, {{48, 153, 52}}, {{21, 172, 20}}, 
    {{188, 94, 41}}, {{37, 108, 37}}, {{17, 104, 45}}, {{184, 81, 91}}, {{33, 80, 29}}, 
    {{11, 36, 29}}, {{114, 77, 90}}, {{25, 76, 42}}, {{3, 172, 20}}, {{234, 108, 41}}, 
    {{19, 180, 41}}, {{250, 169, 45}}, {{35, 168, 54}}, {{15, 144, 46}}, {{118, 37, 109}}, 
    {{29, 36, 53}}, {{7, 84, 42}}, {{46, 181, 84}}, {{23, 180, 20}}, {{60, 180, 42}}, 
    {{168, 168, 85}}, {{17, 168, 54}}, {{186, 145, 118}}, {{33, 144, 58}}, {{11, 40, 53}}, 
    {{114, 85, 42}}, {{25, 92, 42}}, {{3, 88, 21}}, {{234, 212, 42}}, {{19, 84, 43}}, 
    {{60, 74, 91}}, {{37, 72, 29}}, {{15, 148, 58}}, {{120, 41, 89}}, {{31, 44, 25}}, 
    {{7, 108, 42}}, {{48, 105, 85}}, {{25, 168, 21}}, {{3, 100, 45}}, {{170, 72, 93}}, 
    {{19, 72, 29}}, {{186, 149, 108}}, {{35, 148, 44}}, {{11, 44, 41}}, {{114, 173, 82}}, 
    {{27, 180, 10}}, {{5, 172, 21}}, {{172, 164, 45}}, {{21, 164, 54}}, {{193, 73, 118}}, 
    {{39, 72, 58}}, {{15, 148, 52}}, {{118, 53, 105}}, {{31, 88, 41}}, {{9, 216, 10}}, 
    {{46, 213, 86}}, {{25, 80, 27}}, {{3, 164, 58}}, {{172, 72, 122}}, {{19, 72, 58}}, 
    {{186, 153, 52}}, {{33, 172, 20}}, {{11, 92, 41}}, {{114, 217, 74}}, {{27, 104, 45}}, 
    {{7, 80, 27}}, {{238, 36, 59}}, {{21, 36, 29}}, {{252, 77, 90}}, {{37, 76, 42}}, 
    {{15, 172, 20}}, {{180, 109, 41}}, {{29, 180, 42}}, {{9, 168, 21}}, {{48, 85, 109}}, 
    {{25, 144, 46}}, {{3, 36, 45}}, {{170, 76, 106}}, {{19, 84, 42}}, {{248, 181, 84}}, 
    {{33, 216, 20}}, {{11, 180, 42}}, {{116, 169, 86}}, {{27, 200, 22}}, {{5, 148, 54}}, 
    {{238, 40, 117}}, {{23, 40, 53}}, {{60, 86, 42}}, {{35, 92, 42}}, {{15, 88, 21}}, 
    {{182, 213, 42}}, {{29, 84, 43}}, {{9, 72, 27}}, {{48, 149, 58}}, {{25, 148, 58}}, 
    {{3, 40, 25}}, {{232, 92, 50}}, {{17, 108, 42}}, {{250, 105, 85}}, {{33, 168, 21}}, 
    {{11, 164, 45}}, {{116, 73, 93}}, {{29, 72, 45}}, {{5, 148, 44}}, {{44, 45, 89}}, 
    {{21, 44, 41}}, {{60, 174, 82}}, {{35, 180, 10}}, {{13, 180, 21}}, {{182, 165, 45}}, 
    {{31, 164, 54}}, {{9, 72, 54}}, {{48, 149, 116}}, {{25, 148, 52}}, {{131, 54, 105}}, 
    {{39, 88, 41}}, {{17, 216, 10}}, {{184, 213, 22}}, {{33, 84, 27}}, {{11, 164, 58}}, 
    {{116, 73, 122}}, {{29, 72, 58}}, {{7, 152, 52}}, {{236, 88, 41}}, {{19, 92, 41}}, 
    {{60, 90, 83}}, {{37, 104, 13}}, {{13, 84, 27}}, {{118, 37, 91}}, {{31, 36, 29}}, 
    {{9, 76, 26}}, {{46, 173, 84}}, {{23, 172, 20}}, {{1, 108, 41}}, {{170, 104, 85}}, 
    {{17, 168, 21}}, {{248, 85, 109}}, {{35, 144, 46}}, {{13, 36, 45}}, {{114, 77, 106}}, 
    {{27, 84, 42}}, {{5, 180, 20}}, {{44, 181, 42}}, {{19, 212, 42}}, {{124, 170, 86}}, 
    {{37, 72, 23}}, {{15, 148, 54}}, {{182, 41, 117}}, {{31, 40, 53}}, {{9, 84, 50}}, 
    {{48, 185, 84}}, {{23, 88, 21}}, {{1, 212, 42}}, {{170, 200, 86}}, {{19, 72, 27}}, 
    {{184, 149, 58}}, {{33, 148, 28}}, {{11, 44, 25}}, {{114, 93, 50}}, {{25, 172, 50}}, 
    {{5, 104, 21}}, {{236, 88, 43}}, {{21, 164, 45}}, {{252, 74, 93}}, {{37, 72, 45}}, 
    {{15, 148, 44}}, {{182, 45, 105}}, {{29, 44, 41}}, {{7, 172, 18}}, {{110, 109, 21}}, 
    {{23, 180, 22}}, {{1, 168, 45}}, {{170, 72, 109}}, {{19, 72, 54}}, {{250, 149, 116}}, 
    {{33, 148, 52}}, {{11, 84, 41}}, {{114, 181, 82}}, {{27, 216, 18}}, {{3, 212, 22}}, 
    {{236, 168, 54}}, {{21, 36, 59}}, {{1, 74, 122}}, {{37, 72, 58}}, {{15, 152, 52}}, 
    {{182, 89, 41}}, {{29, 92, 41}}, {{7, 88, 21}}, {{46, 85, 27}}, {{23, 84, 29}}, {{3, 36, 29}}, 
    {{232, 76, 58}}, {{17, 76, 26}}, {{248, 173, 84}}, {{33, 172, 20}}, {{9, 108, 41}}, 
    {{114, 105, 85}}, {{27, 168, 21}}, {{5, 148, 45}}, {{44, 41, 93}}, {{21, 40, 45}}, 
    {{60, 86, 106}}, {{37, 84, 42}}, {{13, 180, 20}}, {{180, 181, 42}}, {{29, 212, 42}}, 
    {{9, 168, 22}}, {{46, 149, 46}}, {{23, 148, 54}}, {{3, 40, 53}}, {{234, 84, 114}}, 
    {{17, 88, 50}}, {{248, 57, 101}}, {{33, 88, 21}}, {{11, 212, 42}}, {{114, 201, 86}}, 
    {{27, 72, 27}}, {{5, 148, 58}}, {{46, 41, 57}}, {{19, 44, 26}}, {{58, 94, 50}}, 
    {{35, 172, 18}}, {{13, 108, 21}}, {{180, 89, 43}}, {{29, 168, 45}}, {{9, 72, 29}}, 
    {{48, 149, 92}}, {{23, 20, 45}}, {{1, 44, 42}}, {{168, 108, 82}}, {{17, 172, 18}}, 
    {{248, 109, 37}}, {{33, 180, 22}}, {{13, 168, 46}}, {{118, 73, 109}}, {{29, 72, 54}}, 
    {{7, 148, 52}}, {{46, 45, 105}}, {{23, 84, 41}}, {{124, 182, 82}}, {{37, 216, 18}}, 
    {{15, 212, 26}}, {{184, 169, 54}}, {{31, 36, 59}}, {{11, 72, 58}}, {{50, 153, 116}}, 
    {{27, 168, 52}}, {{3, 88, 41}}, {{234, 216, 82}}, {{19, 88, 21}}, {{250, 85, 43}}, 
    {{33, 84, 45}}, {{13, 40, 29}}, {{116, 77, 58}}, {{29, 84, 26}}, {{5, 172, 20}}, 
    {{44, 93, 41}}, {{21, 108, 42}}, {{193, 106, 101}}, {{37, 168, 21}}, {{15, 148, 45}}, 
    {{184, 41, 93}}, {{33, 40, 45}}, {{9, 84, 44}}, {{112, 173, 84}}, {{25, 52, 21}}, 
    {{3, 180, 42}}, {{170, 168, 85}}, {{19, 168, 22}}, {{250, 149, 46}}, {{35, 148, 54}}, 
    {{13, 40, 53}}, {{116, 85, 116}}, {{29, 88, 52}}, {{7, 56, 37}}, {{44, 181, 42}}, 
    {{21, 88, 43}}, {{193, 210, 102}}, {{39, 72, 27}}, {{15, 148, 58}}, {{184, 41, 58}}, 
    {{31, 44, 26}}, {{9, 92, 52}}, {{112, 89, 37}}, {{23, 108, 37}}, {{3, 104, 43}}, 
    {{236, 80, 91}}, {{19, 80, 29}}, {{250, 21, 93}}, {{35, 20, 45}}, {{13, 44, 42}}, 
    {{178, 173, 84}}, {{27, 180, 18}}, {{5, 172, 37}}, {{46, 105, 45}}, {{21, 168, 54}}, 
    {{129, 82, 109}}, {{39, 136, 54}}, {{17, 20, 53}}, {{182, 85, 106}}, {{31, 84, 42}}, 
    {{9, 180, 20}}, {{112, 181, 42}}, {{23, 212, 42}}, {{3, 168, 54}}, {{236, 144, 118}}, 
    {{21, 136, 58}}, {{250, 25, 117}}, {{35, 40, 53}}, {{13, 88, 42}}, {{180, 217, 84}}, 
    {{27, 104, 21}}, {{5, 84, 43}}, {{46, 41, 91}}, {{23, 72, 29}}, {{60, 148, 58}}, 
    {{168, 40, 53}}, {{15, 44, 21}}, {{182, 93, 42}}, {{29, 172, 42}}, {{9, 104, 21}}, 
    {{112, 85, 43}}, {{25, 148, 45}}, {{3, 72, 29}}, {{234, 148, 106}}, {{19, 148, 44}}, 
    {{250, 45, 105}}, {{33, 52, 37}}, {{11, 180, 42}}, {{180, 169, 85}}, {{29, 208, 22}}
};

/* Look up Chinese calendar data for a given Gregorian year (which contains CNY).
   Returns NULL if out of range. */
static const ChineseCalendarEntry *lookupChineseYear(int year)
{
    int index = year - 1800;
    if (index < 0 || index >= (int)(sizeof(chineseCalendarData) / sizeof(chineseCalendarData[0])))
        return NULL;
    return &chineseCalendarData[index];
}

/* ============================================================================
   Dangi (Korean lunisolar) calendar data
   ============================================================================ */

static const ChineseCalendarEntry dangiCalendarData[] = {
    {{112, 181, 42}}, {{25, 88, 43}}, {{5, 80, 23}}, {{172, 164, 54}}, {{21, 148, 58}}, 
    {{252, 41, 58}}, {{35, 44, 26}}, {{13, 156, 20}}, {{116, 93, 37}}, {{27, 108, 37}}, 
    {{7, 104, 43}}, {{240, 80, 91}}, {{25, 80, 29}}, {{193, 22, 93}}, {{39, 20, 45}}, 
    {{17, 44, 42}}, {{184, 173, 84}}, {{31, 180, 18}}, {{9, 180, 37}}, {{50, 169, 45}}, 
    {{27, 168, 46}}, {{5, 80, 46}}, {{236, 20, 109}}, {{21, 20, 53}}, {{252, 85, 106}}, 
    {{35, 84, 42}}, {{13, 180, 20}}, {{180, 181, 42}}, {{29, 212, 42}}, {{7, 168, 54}}, 
    {{48, 145, 118}}, {{25, 136, 58}}, {{67, 42, 117}}, {{39, 40, 53}}, {{17, 88, 42}}, 
    {{184, 217, 84}}, {{33, 104, 21}}, {{9, 84, 43}}, {{50, 41, 91}}, {{27, 72, 29}}, 
    {{5, 148, 58}}, {{236, 40, 85}}, {{19, 44, 21}}, {{250, 93, 42}}, {{35, 172, 42}}, 
    {{13, 104, 21}}, {{116, 85, 45}}, {{29, 164, 46}}, {{9, 72, 29}}, {{46, 149, 106}}, 
    {{23, 148, 44}}, {{1, 46, 105}}, {{39, 52, 37}}, {{15, 180, 42}}, {{248, 169, 85}}, 
    {{33, 208, 22}}, {{11, 164, 46}}, {{114, 73, 117}}, {{27, 72, 54}}, {{5, 148, 52}}, 
    {{236, 52, 105}}, {{19, 88, 37}}, {{58, 214, 74}}, {{35, 88, 43}}, {{15, 80, 27}}, 
    {{116, 165, 54}}, {{29, 36, 59}}, {{9, 72, 58}}, {{48, 153, 52}}, {{21, 156, 20}}, 
    {{188, 94, 41}}, {{37, 108, 37}}, {{17, 104, 45}}, {{184, 81, 91}}, {{33, 80, 29}}, 
    {{11, 36, 29}}, {{114, 77, 90}}, {{25, 76, 42}}, {{3, 172, 20}}, {{234, 108, 41}}, 
    {{19, 180, 37}}, {{250, 169, 45}}, {{35, 168, 54}}, {{15, 144, 46}}, {{118, 37, 109}}, 
    {{29, 36, 53}}, {{7, 84, 42}}, {{46, 173, 84}}, {{23, 180, 20}}, {{60, 183, 42}}, 
    {{37, 212, 42}}, {{17, 168, 54}}, {{186, 145, 118}}, {{33, 144, 58}}, {{11, 40, 53}}, 
    {{114, 85, 106}}, {{27, 88, 42}}, {{3, 88, 21}}, {{234, 212, 42}}, {{19, 84, 43}}, 
    {{60, 74, 91}}, {{37, 72, 29}}, {{15, 148, 58}}, {{120, 41, 89}}, {{31, 44, 25}}, 
    {{7, 108, 42}}, {{48, 89, 85}}, {{25, 168, 21}}, {{3, 100, 45}}, {{170, 72, 93}}, 
    {{19, 72, 29}}, {{186, 149, 108}}, {{35, 148, 44}}, {{11, 44, 41}}, {{114, 109, 74}}, 
    {{27, 180, 42}}, {{7, 168, 21}}, {{172, 164, 45}}, {{21, 164, 46}}, {{193, 73, 109}}, 
    {{39, 72, 54}}, {{15, 148, 52}}, {{118, 53, 105}}, {{31, 88, 37}}, {{9, 212, 10}}, 
    {{46, 181, 86}}, {{25, 80, 27}}, {{3, 164, 54}}, {{172, 72, 118}}, {{19, 72, 58}}, 
    {{186, 153, 52}}, {{33, 156, 20}}, {{11, 92, 41}}, {{114, 217, 74}}, {{27, 104, 43}}, 
    {{7, 80, 27}}, {{238, 164, 58}}, {{21, 36, 29}}, {{252, 77, 90}}, {{37, 76, 42}}, 
    {{15, 172, 20}}, {{180, 109, 41}}, {{29, 180, 37}}, {{9, 168, 45}}, {{50, 81, 109}}, 
    {{25, 144, 46}}, {{3, 36, 45}}, {{170, 76, 106}}, {{19, 84, 42}}, {{248, 173, 84}}, 
    {{33, 180, 20}}, {{11, 180, 42}}, {{116, 169, 85}}, {{27, 200, 54}}, {{7, 144, 54}}, 
    {{238, 36, 117}}, {{23, 40, 53}}, {{60, 86, 106}}, {{37, 88, 42}}, {{15, 88, 21}}, 
    {{182, 213, 42}}, {{29, 84, 43}}, {{9, 72, 27}}, {{48, 149, 58}}, {{25, 148, 58}}, 
    {{3, 40, 57}}, {{234, 88, 50}}, {{17, 108, 42}}, {{250, 89, 85}}, {{33, 168, 21}}, 
    {{11, 100, 45}}, {{116, 73, 93}}, {{29, 72, 29}}, {{5, 148, 28}}, {{44, 45, 89}}, 
    {{21, 44, 41}}, {{60, 174, 74}}, {{35, 180, 10}}, {{13, 172, 21}}, {{182, 165, 45}}, 
    {{31, 164, 54}}, {{9, 72, 54}}, {{48, 149, 108}}, {{25, 148, 52}}, {{131, 54, 105}}, 
    {{39, 88, 41}}, {{17, 216, 10}}, {{184, 181, 86}}, {{35, 80, 27}}, {{11, 164, 54}}, 
    {{116, 73, 118}}, {{29, 72, 58}}, {{7, 152, 52}}, {{236, 88, 41}}, {{19, 92, 41}}, 
    {{60, 218, 74}}, {{37, 104, 45}}, {{15, 80, 27}}, {{118, 37, 59}}, {{31, 36, 29}}, 
    {{9, 76, 26}}, {{46, 157, 84}}, {{23, 172, 20}}, {{1, 108, 41}}, {{170, 104, 85}}, 
    {{17, 168, 13}}, {{248, 85, 109}}, {{35, 144, 46}}, {{13, 36, 45}}, {{114, 77, 106}}, 
    {{27, 84, 42}}, {{5, 180, 20}}, {{236, 116, 41}}, {{19, 180, 42}}, {{124, 170, 86}}, 
    {{37, 72, 23}}, {{15, 148, 54}}, {{118, 37, 117}}, {{31, 40, 53}}, {{9, 84, 42}}, 
    {{48, 181, 84}}, {{23, 88, 21}}, {{1, 212, 42}}, {{170, 168, 86}}, {{19, 72, 27}}, 
    {{184, 149, 58}}, {{33, 148, 58}}, {{13, 40, 57}}, {{116, 89, 50}}, {{25, 108, 50}}, 
    {{5, 104, 21}}, {{236, 84, 43}}, {{21, 164, 45}}, {{252, 74, 93}}, {{37, 72, 29}}, 
    {{15, 148, 44}}, {{182, 45, 89}}, {{29, 44, 41}}, {{7, 172, 18}}, {{110, 109, 21}}, 
    {{23, 180, 21}}, {{1, 164, 45}}, {{170, 72, 109}}, {{19, 72, 54}}, {{250, 149, 116}}, 
    {{33, 148, 52}}, {{11, 52, 41}}, {{114, 181, 82}}, {{27, 216, 10}}, {{3, 212, 22}}, 
    {{236, 164, 54}}, {{21, 36, 55}}, {{1, 74, 118}}, {{37, 72, 58}}, {{15, 152, 52}}, 
    {{182, 89, 41}}, {{29, 92, 41}}, {{7, 88, 19}}, {{46, 213, 26}}, {{23, 84, 27}}, {{3, 36, 59}}, 
    {{234, 72, 58}}, {{17, 76, 26}}, {{248, 173, 84}}, {{33, 172, 20}}, {{9, 108, 41}}, 
    {{114, 105, 85}}, {{27, 168, 21}}, {{5, 84, 45}}, {{44, 37, 93}}, {{21, 36, 45}}, 
    {{60, 78, 106}}, {{37, 84, 42}}, {{13, 180, 20}}, {{180, 181, 42}}, {{29, 212, 42}}, 
    {{9, 168, 22}}, {{46, 149, 46}}, {{23, 148, 54}}, {{3, 40, 53}}, {{234, 84, 106}}, 
    {{17, 84, 50}}, {{248, 185, 84}}, {{33, 88, 21}}, {{11, 212, 42}}, {{114, 201, 86}}, 
    {{27, 72, 27}}, {{5, 148, 58}}, {{46, 41, 121}}, {{21, 40, 25}}, {{58, 94, 50}}, 
    {{35, 172, 50}}, {{15, 104, 21}}, {{180, 85, 43}}, {{29, 164, 45}}, {{9, 72, 29}}, 
    {{48, 149, 58}}, {{23, 148, 44}}, {{1, 44, 25}}, {{232, 92, 82}}, {{17, 172, 18}}, 
    {{248, 109, 21}}, {{33, 180, 22}}, {{13, 164, 45}}, {{118, 73, 109}}, {{29, 72, 54}}, 
    {{7, 148, 52}}, {{46, 45, 105}}, {{23, 84, 41}}, {{124, 182, 82}}, {{37, 216, 18}}, 
    {{15, 212, 22}}, {{184, 169, 54}}, {{31, 36, 59}}, {{11, 72, 58}}, {{50, 149, 116}}, 
    {{27, 152, 52}}, {{3, 88, 41}}, {{234, 184, 82}}, {{19, 88, 19}}, {{250, 85, 27}}, 
    {{33, 84, 27}}, {{13, 36, 59}}, {{118, 73, 58}}, {{29, 76, 26}}, {{5, 172, 20}}, 
    {{44, 93, 41}}, {{21, 108, 41}}, {{193, 106, 85}}, {{37, 168, 21}}, {{15, 148, 45}}, 
    {{184, 41, 93}}, {{33, 36, 45}}, {{9, 84, 42}}, {{112, 173, 84}}, {{25, 180, 20}}, 
    {{3, 180, 42}}, {{170, 168, 85}}, {{19, 168, 22}}, {{250, 149, 46}}, {{35, 148, 54}}, 
    {{13, 40, 53}}, {{116, 85, 114}}, {{29, 88, 50}}, {{7, 56, 37}}, {{44, 181, 42}}, 
    {{21, 212, 42}}, {{1, 200, 22}}, {{104, 148, 54}}, {{15, 148, 58}}, {{184, 41, 121}}, 
    {{33, 40, 26}}, {{9, 92, 50}}, {{112, 89, 37}}, {{23, 108, 21}}, {{3, 88, 43}}, 
    {{236, 80, 91}}, {{19, 72, 29}}, {{250, 149, 92}}, {{35, 20, 45}}, {{13, 44, 26}}, 
    {{178, 109, 82}}, {{27, 172, 18}}, {{5, 108, 37}}, {{46, 105, 45}}, {{21, 168, 46}}, 
    {{129, 74, 109}}, {{39, 136, 54}}, {{17, 20, 53}}, {{182, 45, 106}}, {{31, 84, 41}}, 
    {{9, 180, 18}}, {{48, 181, 37}}, {{23, 212, 22}}, {{3, 168, 54}}, {{236, 72, 118}}, 
    {{21, 136, 58}}, {{250, 21, 117}}, {{35, 168, 52}}, {{13, 88, 41}}, {{180, 217, 82}}, 
    {{27, 88, 21}}, {{5, 84, 43}}, {{46, 169, 54}}, {{23, 40, 29}}, {{60, 140, 58}}, 
    {{168, 24, 53}}, {{15, 172, 20}}, {{246, 93, 41}}, {{29, 108, 42}}, {{9, 104, 21}}, 
    {{112, 85, 43}}, {{25, 148, 45}}, {{3, 40, 29}}, {{234, 148, 90}}, {{19, 84, 42}}, 
    {{250, 173, 84}}, {{33, 52, 21}}, {{11, 180, 42}}, {{116, 169, 85}}, {{29, 168, 22}}
};

static const ChineseCalendarEntry *lookupDangiYear(int year)
{
    int index = year - 1800;
    if (index < 0 || index >= (int)(sizeof(dangiCalendarData) / sizeof(dangiCalendarData[0])))
        return NULL;
    return &dangiCalendarData[index];
}

/* Return the related Gregorian year for a Chinese/Dangi date.
   Returns iso_year if on/after Chinese New Year, iso_year - 1 otherwise.
   Falls back to iso_year if the year is not in the calendar data. */
int tiChineseRelatedYear(CalendarType cal, int isoYear, int isoMonth, int isoDay)
{
    const ChineseCalendarEntry *e;
    if (cal == CAL_DANGI)
        e = lookupDangiYear(isoYear);
    else
        e = lookupChineseYear(isoYear);
    if (e && (isoMonth < cceCnyMonth(e) ||
              (isoMonth == cceCnyMonth(e) && isoDay < cceCnyDay(e)))) {
        return isoYear - 1;
    }
    return isoYear;
}

/* ===== Chinese/Dangi calendar properties ===== */

int64_t plainDateTimeToOrdinalDays(int year, int month, int day)
{
    int64_t y = (int64_t)year - 1;
    int64_t days = y * 365 + floorDiv64(y, 4) - floorDiv64(y, 100) + floorDiv64(y, 400);
    int i;
    for (i = 1; i < month; i++)
        days += tiIsoMonthDays[i];
    if (month > 2 && ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0)))
        days++;
    days += day - 1;
    return days;
}

/* Inverse of pdt_to_ordinal_days: convert ordinal day count (from 0001-01-01 = 0)
   back to year, month, day. Uses 400/100/4/1 year cycles for direct computation. */
void plainDateTimeFromOrdinalDays(int64_t ordinal, int *year, int *month, int *day)
{
    int64_t r400, r100, r4, r1;
    int64_t n400 = floorDivrem64(&r400, ordinal, 146097);
    int64_t n100 = floorDivrem64(&r100, r400, 36524);
    int64_t n4, n1;
    int64_t y;
    int doy, i;

    if (n100 == 4) { n100 = 3; r100 = 36524; }
    y = 1 + n400 * 400 + n100 * 100;

    n4 = floorDivrem64(&r4, r100, 1461);
    y += n4 * 4;

    n1 = floorDivrem64(&r1, r4, 365);
    if (n1 == 4) { n1 = 3; r1 = 365; }
    y += n1;

    doy = (int)r1;
    for (i = 1; i <= 12; i++) {
        int dim = tiIsoMonthDays[i];
        if (i == 2 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0)))
            dim = 29;
        if (doy < dim) {
            *year = (int)y;
            *month = i;
            *day = doy + 1;
            return;
        }
        doy -= dim;
    }
    /* Should not reach here for valid ordinal */
    *year = (int)y;
    *month = 12;
    *day = 31;
}



static int tiCalendarIsLeapYearChinese(int year)
{
    const ChineseCalendarEntry *entry = lookupChineseYear(year);
    if (!entry)
        return 0;
    return cceNumberMonths(entry) == 13;
}

static int tiCalendarDaysInYearChinese(int year)
{
    const ChineseCalendarEntry *entry = lookupChineseYear(year);
    int i, days = 0;
    if (!entry)
        return 365;
    for (i = 0; i < cceNumberMonths(entry); i++)
        days += cceMonthLength(entry, i);
    return days;
}

static int tiCalendarMonthsInYearChinese(int year)
{
    const ChineseCalendarEntry *entry = lookupChineseYear(year);
    if (!entry)
        return 12;
    return cceNumberMonths(entry);
}

static int tiCalendarDaysInMonthChinese(int year, int month)
{
    const ChineseCalendarEntry *entry = lookupChineseYear(year);
    if (!entry || month < 1 || month > cceNumberMonths(entry))
        return 30;
    return cceMonthLength(entry, month - 1);
}

static int tiCalendarIsLeapYearDangi(int year)
{
    const ChineseCalendarEntry *entry = lookupDangiYear(year);
    if (!entry)
        return 0;
    return cceNumberMonths(entry) == 13;
}

static int tiCalendarDaysInYearDangi(int year)
{
    const ChineseCalendarEntry *entry = lookupDangiYear(year);
    int i, days = 0;
    if (!entry)
        return 365;
    for (i = 0; i < cceNumberMonths(entry); i++)
        days += cceMonthLength(entry, i);
    return days;
}

static int tiCalendarMonthsInYearDangi(int year)
{
    const ChineseCalendarEntry *entry = lookupDangiYear(year);
    if (!entry)
        return 12;
    return cceNumberMonths(entry);
}

static int tiCalendarDaysInMonthDangi(int year, int month)
{
    const ChineseCalendarEntry *entry = lookupDangiYear(year);
    if (!entry || month < 1 || month > cceNumberMonths(entry))
        return 30;
    return cceMonthLength(entry, month - 1);
}

/* ===== Coptic / Ethiopic / Ethioaa ===== */

static int copticEthiopicIsLeap(int year)
{
    int mod = year % 4;
    if (mod < 0) mod += 4;
    return mod == 3;
}

static int copticEthiopicDaysInYear(int year)
{
    return copticEthiopicIsLeap(year) ? 366 : 365;
}

static int copticEthiopicMonthsInYear(int year)
{
    (void)year;
    return 13;
}

static int copticEthiopicDaysInMonth(int year, int month)
{
    if (month < 1 || month > 13)
        return 30;
    if (month < 13)
        return 30;
    return copticEthiopicIsLeap(year) ? 6 : 5;
}

/* ===== Persian ===== */

static int persianIsLeap(int year)
{
    int64_t rem = (25LL * year + 11) % 33;
    if (rem < 0)
        rem += 33;
    return rem < 8;
}

static int persianDaysInYear(int year)
{
    return persianIsLeap(year) ? 366 : 365;
}

static int persianMonthsInYear(int year)
{
    (void)year;
    return 12;
}

static int persianDaysInMonth(int year, int month)
{
    static const int days[] = {31, 31, 31, 31, 31, 31, 30, 30, 30, 30, 30, 29};
    if (month < 1 || month > 12)
        return 30;
    if (month == 12 && persianIsLeap(year))
        return 30;
    return days[month - 1];
}

/* ===== Islamic civil / tbla ===== */

static int islamicCivilIsLeap(int year)
{
    int rem = year % 30;
    if (rem < 0)
        rem += 30;
    return rem == 2 || rem == 5 || rem == 7 || rem == 10 || rem == 13 ||
           rem == 16 || rem == 18 || rem == 21 || rem == 24 || rem == 26 ||
           rem == 29;
}

static int islamicCivilDaysInYear(int year)
{
    return islamicCivilIsLeap(year) ? 355 : 354;
}

static int islamicCivilMonthsInYear(int year)
{
    (void)year;
    return 12;
}

static int islamicCivilDaysInMonth(int year, int month)
{
    if (month < 1 || month > 12)
        return 30;
    if (month == 12)
        return islamicCivilIsLeap(year) ? 30 : 29;
    return (month % 2 == 1) ? 30 : 29;
}

/* ===== Indian ===== */

static int indianIsLeap(int year)
{
    int mod = year % 4;
    if (mod < 0) mod += 4;
    return mod == 2;
}

static int indianDaysInYear(int year)
{
    return indianIsLeap(year) ? 366 : 365;
}

static int indianMonthsInYear(int year)
{
    (void)year;
    return 12;
}

static int indianDaysInMonth(int year, int month)
{
    if (month < 1 || month > 12)
        return 30;
    if (month == 1)
        return indianIsLeap(year) ? 31 : 30;
    if (month <= 6)
        return 31;
    return 30;
}

static int tiIndianToIso(int indianYear, int indianMonth, int indianDay,
                             int *isoY, int *isoM, int *isoDirect)
{
    int gyear = indianYear + 78;
    int doy = indianDay - 1;
    int ml[12] = {30, 31, 31, 31, 31, 31, 30, 30, 30, 30, 30, 30};
    int64_t baseOrd;
    
    if (indianMonth < 1 || indianMonth > 12)
        return -1;
    if (indianIsLeap(indianYear))
        ml[0] = 31;
    if (indianDay < 1 || indianDay > ml[indianMonth - 1])
        return -1;
    
    for (int i = 0; i < indianMonth - 1; i++)
        doy += ml[i];
    
    baseOrd = plainDateTimeToOrdinalDays(gyear, 3, indianIsLeap(indianYear) ? 21 : 22);
    plainDateTimeFromOrdinalDays(baseOrd + doy, isoY, isoM, isoDirect);
    return 0;
}

static int tiIsoToIndian(int isoY, int isoM, int isoDirect,
                             int *indianY, int *indianM, int *indianDirect)
{
    int64_t isoOrd = plainDateTimeToOrdinalDays(isoY, isoM, isoDirect);
    int candidateY;
    
    for (candidateY = isoY - 79; candidateY <= isoY - 77; candidateY++) {
        int gyear = candidateY + 78;
        int baseDirect = indianIsLeap(candidateY) ? 21 : 22;
        int64_t baseOrd = plainDateTimeToOrdinalDays(gyear, 3, baseDirect);
        int yearLength = indianDaysInYear(candidateY);
        
        if (isoOrd >= baseOrd && isoOrd < baseOrd + yearLength) {
            int doy = (int)(isoOrd - baseOrd);
            int ml[12] = {30, 31, 31, 31, 31, 31, 30, 30, 30, 30, 30, 30};
            int m;
            if (indianIsLeap(candidateY))
                ml[0] = 31;
            for (m = 0; m < 12; m++) {
                if (doy < ml[m])
                    break;
                doy -= ml[m];
            }
            *indianY = candidateY;
            *indianM = m + 1;
            *indianDirect = doy + 1;
            return 0;
        }
    }
    return -1;
}

/* ===== Hebrew ===== */

static int hebrewIsLeap(int year)
{
    int mod = (7 * year + 1) % 19;
    if (mod < 0) mod += 19;
    return mod < 7;
}

static int hebrewMonthsInYear(int year)
{
    return hebrewIsLeap(year) ? 13 : 12;
}

/* Year type determines Heshvan and Kislev lengths:
 * Deficient: Heshvan 29, Kislev 29
 * Regular:   Heshvan 29, Kislev 30
 * Complete:  Heshvan 30, Kislev 30
 */

static int64_t hebrewStartOfYear(int year);

static int hebrewDaysInYear(int year)
{
    static const int hebrewYearLengths[80] = {
        383, 354, 355, 383, 355, 354, 385, 353, 384, 355,
        355, 383, 354, 355, 385, 354, 383, 355, 354, 383,
        355, 354, 385, 353, 355, 384, 355, 383, 354, 355,
        385, 353, 354, 385, 355, 383, 354, 355, 383, 354,
        355, 385, 354, 353, 385, 354, 385, 353, 354, 385,
        355, 353, 384, 355, 383, 355, 354, 385, 355, 354,
        383, 355, 354, 383, 355, 385, 354, 353, 385, 354,
        355, 383, 354, 385, 353, 355, 384, 355, 353, 384
    };
    static const int hebrewYearLengthsEpoch[11] = {
        384, 355, 355, 383, 354, 355, 385, 354, 383, 355, 354
    };
    if (year >= 0 && year <= 10)
        return hebrewYearLengthsEpoch[year];
    if (year >= 5730 && year <= 5809)
        return hebrewYearLengths[year - 5730];
    /* Fallback: compute actual length from start-of-year algorithm */
    return (int)(hebrewStartOfYear(year + 1) - hebrewStartOfYear(year));
}

static int hebrewDaysInMonth(int year, int month)
{
    int leap = hebrewIsLeap(year);
    int months = leap ? 13 : 12;
    int daysInYear = hebrewDaysInYear(year);
    int isDeficient, isComplete;

    if (month < 1 || month > months)
        return 30;

    if (leap) {
        isDeficient = (daysInYear == 383);
        isComplete = (daysInYear == 385);
    } else {
        isDeficient = (daysInYear == 353);
        isComplete = (daysInYear == 355);
    }

    if (month == 1) /* Tishri */
        return 30;
    if (month == 2) /* Heshvan */
        return isComplete ? 30 : 29;
    if (month == 3) /* Kislev */
        return isDeficient ? 29 : 30;
    if (month == 4) /* Tevet */
        return 29;
    if (month == 5) /* Shevat */
        return 30;

    if (!leap) {
        /* Common year */
        if (month == 6)  return 29; /* Adar */
        if (month == 7)  return 30; /* Nisan */
        if (month == 8)  return 29; /* Iyar */
        if (month == 9)  return 30; /* Sivan */
        if (month == 10) return 29; /* Tammuz */
        if (month == 11) return 30; /* Av */
        if (month == 12) return 29; /* Elul */
    } else {
        /* Leap year */
        if (month == 6)  return 30; /* Adar I */
        if (month == 7)  return 29; /* Adar II */
        if (month == 8)  return 30; /* Nisan */
        if (month == 9)  return 29; /* Iyar */
        if (month == 10) return 30; /* Sivan */
        if (month == 11) return 29; /* Tammuz */
        if (month == 12) return 30; /* Av */
        if (month == 13) return 29; /* Elul */
    }
    return 30;
}

/* ===== Hebrew ISO conversion (based on ICU) ===== */

/* Cumulative days to end of each month. Index 0 is placeholder. */
static const int16_t hebrewMonthStart[][3] = {
    /* Deficient  Normal     Complete */
    {    0,          0,          0  },
    {   30,         30,         30  },
    {   59,         59,         60  },
    {   88,         89,         90  },
    {  117,        118,        119  },
    {  147,        148,        149  },
    {  176,        177,        178  },
    {  206,        207,        208  },
    {  235,        236,        237  },
    {  265,        266,        267  },
    {  294,        295,        296  },
    {  324,        325,        326  },
    {  353,        354,        355  },
    {  353,        354,        355  },
};

static const int16_t hebrewLeapMonthStart[][3] = {
    /* Deficient  Normal     Complete */
    {    0,          0,          0  },
    {   30,         30,         30  },
    {   59,         59,         60  },
    {   88,         89,         90  },
    {  117,        118,        119  },
    {  147,        148,        149  },
    {  177,        178,        179  },
    {  206,        207,        208  },
    {  236,        237,        238  },
    {  265,        266,        267  },
    {  295,        296,        297  },
    {  324,        325,        326  },
    {  354,        355,        356  },
    {  383,        384,        385  },
};

#define HEBREW_HOUR_PARTS 1080
#define HEBREW_DAY_PARTS  (24 * HEBREW_HOUR_PARTS)
#define HEBREW_MONTH_FRACT (12 * HEBREW_HOUR_PARTS + 793)
#define HEBREW_MONTH_PARTS (29 * HEBREW_DAY_PARTS + HEBREW_MONTH_FRACT)
#define HEBREW_BAHARAD     (11 * HEBREW_HOUR_PARTS + 204)

/* Hebrew epoch offset for pdt_to_ordinal_days:
 * ICU startOfYear(1)=0 corresponds to 1 Tishri 1.
 * Mapping verified: d=1 -> ordinal=-1373427 (ISO -3760-09-08).
 * offset = 1 - (-1373427) = 1373428.
 */
#define HEBREW_EPOCH_OFFSET 1373428

static int64_t hebrewStartOfYear(int year)
{
    int64_t months = floorDiv64(235LL * year - 234, 19);
    int64_t frac = months * HEBREW_MONTH_FRACT + HEBREW_BAHARAD;
    int64_t fracDivide = floorDiv64(frac, HEBREW_DAY_PARTS);
    int64_t day = months * 29 + fracDivide;
    int wd;
    frac = frac - fracDivide * HEBREW_DAY_PARTS;
    wd = (int)((day % 7 + 7) % 7);
    if (wd == 2 || wd == 4 || wd == 6) {
        day += 1;
        wd = (int)((day % 7 + 7) % 7);
    } else if (wd == 1 && frac >= 15 * HEBREW_HOUR_PARTS + 204 && !hebrewIsLeap(year)) {
        day += 2;
    } else if (wd == 0 && frac >= 21 * HEBREW_HOUR_PARTS + 589 && hebrewIsLeap(year - 1)) {
        day += 1;
    }
    return day;
}

static int hebrewYearType(int year)
{
    int length = (int)(hebrewStartOfYear(year + 1) - hebrewStartOfYear(year));
    if (hebrewIsLeap(year))
        length -= 30;
    if (length == 353) return 0;
    if (length == 355) return 2;
    return 1;
}

static void tiHebrewDateToIso(int calendarYear, int calendarMonth, int calendarDay,
                                  int *isoYear, int *isoMonth, int *isoDay)
{
    int64_t d = hebrewStartOfYear(calendarYear) + calendarDay - 1;
    int i;
    int type = hebrewYearType(calendarYear);
    for (i = 1; i < calendarMonth; i++)
        d += hebrewIsLeap(calendarYear) ? hebrewLeapMonthStart[i][type] - hebrewLeapMonthStart[i - 1][type]
                                       : hebrewMonthStart[i][type] - hebrewMonthStart[i - 1][type];
    plainDateTimeFromOrdinalDays(d - HEBREW_EPOCH_OFFSET, isoYear, isoMonth, isoDay);
}

static void tiIsoToHebrewDate(int isoYear, int isoMonth, int isoDay,
                                  int *calendarYear, int *calendarMonth, int *calendarDay)
{
    int64_t ordinal = plainDateTimeToOrdinalDays(isoYear, isoMonth, isoDay);
    int64_t d = ordinal + HEBREW_EPOCH_OFFSET;
    /* Estimate year using the same formula as ICU:
     * months ≈ floor(d * DAY_PARTS / MONTH_PARTS)
     * year ≈ floor((19 * months + 234) / 235) + 1
     */
    int64_t estMonths = floorDiv64(d * HEBREW_DAY_PARTS, HEBREW_MONTH_PARTS);
    int year = (int)floorDiv64(19 * estMonths + 234, 235) + 1;
    if (year < 1) year = 1;
    while (d < hebrewStartOfYear(year)) year--;
    while (d > hebrewStartOfYear(year + 1)) year++;
    {
        int dayOfYear = (int)(d - hebrewStartOfYear(year)) + 1;
        int type = hebrewYearType(year);
        int is_leap = hebrewIsLeap(year);
        const int16_t (*table)[3] = is_leap ? hebrewLeapMonthStart : hebrewMonthStart;
        int month = 0;
        while (month < 13 && dayOfYear > table[month + 1][type]) month++;
        *calendarYear = year;
        *calendarMonth = month + 1;
        *calendarDay = dayOfYear - table[month][type];
    }
}

/* ===== Islamic umalqura ===== */
/* Table-based observational calendar for years 1300-1600.
   Outside this range, falls back to Islamic civil rules. */

#define UMALQURA_YEAR_START 1300
#define UMALQURA_YEAR_END   1600

static const int16_t umalquraYearLengths[301] = {
    0x0AAA, 0x0D54, 0x0EC9, 0x06D4, 0x06EA, 0x036C, 0x0AAD, 0x0555,
    0x06A9, 0x0792, 0x0BA9, 0x05D4, 0x0ADA, 0x055C, 0x0D2D, 0x0695,
    0x074A, 0x0B54, 0x0B6A, 0x05AD, 0x04AE, 0x0A4F, 0x0517, 0x068B,
    0x06A5, 0x0AD5, 0x02D6, 0x095B, 0x049D, 0x0A4D, 0x0D26, 0x0D95,
    0x05AC, 0x09B6, 0x02BA, 0x0A5B, 0x052B, 0x0A95, 0x06CA, 0x0AE9,
    0x02F4, 0x0976, 0x02B6, 0x0956, 0x0ACA, 0x0BA4, 0x0BD2, 0x05D9,
    0x02DC, 0x096D, 0x054D, 0x0AA5, 0x0B52, 0x0BA5, 0x05B4, 0x09B6,
    0x0557, 0x0297, 0x054B, 0x06A3, 0x0752, 0x0B65, 0x056A, 0x0AAB,
    0x052B, 0x0C95, 0x0D4A, 0x0DA5, 0x05CA, 0x0AD6, 0x0957, 0x04AB,
    0x094B, 0x0AA5, 0x0B52, 0x0B6A, 0x0575, 0x0276, 0x08B7, 0x045B,
    0x0555, 0x05A9, 0x05B4, 0x09DA, 0x04DD, 0x026E, 0x0936, 0x0AAA,
    0x0D54, 0x0DB2, 0x05D5, 0x02DA, 0x095B, 0x04AB, 0x0A55, 0x0B49,
    0x0B64, 0x0B71, 0x05B4, 0x0AB5, 0x0A55, 0x0D25, 0x0E92, 0x0EC9,
    0x06D4, 0x0AE9, 0x096B, 0x04AB, 0x0A93, 0x0D49, 0x0DA4, 0x0DB2,
    0x0AB9, 0x04BA, 0x0A5B, 0x052B, 0x0A95, 0x0B2A, 0x0B55, 0x055C,
    0x04BD, 0x023D, 0x091D, 0x0A95, 0x0B4A, 0x0B5A, 0x056D, 0x02B6,
    0x093B, 0x049B, 0x0655, 0x06A9, 0x0754, 0x0B6A, 0x056C, 0x0AAD,
    0x0555, 0x0B29, 0x0B92, 0x0BA9, 0x05D4, 0x0ADA, 0x055A, 0x0AAB,
    0x0595, 0x0749, 0x0764, 0x0BAA, 0x05B5, 0x02B6, 0x0A56, 0x0E4D,
    0x0B25, 0x0B52, 0x0B6A, 0x05AD, 0x02AE, 0x092F, 0x0497, 0x064B,
    0x06A5, 0x06AC, 0x0AD6, 0x055D, 0x049D, 0x0A4D, 0x0D16, 0x0D95,
    0x05AA, 0x05B5, 0x02DA, 0x095B, 0x04AD, 0x0595, 0x06CA, 0x06E4,
    0x0AEA, 0x04F5, 0x02B6, 0x0956, 0x0AAA, 0x0B54, 0x0BD2, 0x05D9,
    0x02EA, 0x096D, 0x04AD, 0x0A95, 0x0B4A, 0x0BA5, 0x05B2, 0x09B5,
    0x04D6, 0x0A97, 0x0547, 0x0693, 0x0749, 0x0B55, 0x056A, 0x0A6B,
    0x052B, 0x0A8B, 0x0D46, 0x0DA3, 0x05CA, 0x0AD6, 0x04DB, 0x026B,
    0x094B, 0x0AA5, 0x0B52, 0x0B69, 0x0575, 0x0176, 0x08B7, 0x025B,
    0x052B, 0x0565, 0x05B4, 0x09DA, 0x04ED, 0x016D, 0x08B6, 0x0AA6,
    0x0D52, 0x0DA9, 0x05D4, 0x0ADA, 0x095B, 0x04AB, 0x0653, 0x0729,
    0x0762, 0x0BA9, 0x05B2, 0x0AB5, 0x0555, 0x0B25, 0x0D92, 0x0EC9,
    0x06D2, 0x0AE9, 0x056B, 0x04AB, 0x0A55, 0x0D29, 0x0D54, 0x0DAA,
    0x09B5, 0x04BA, 0x0A3B, 0x049B, 0x0A4D, 0x0AAA, 0x0AD5, 0x02DA,
    0x095D, 0x045E, 0x0A2E, 0x0C9A, 0x0D55, 0x06B2, 0x06B9, 0x04BA,
    0x0A5D, 0x052D, 0x0A95, 0x0B52, 0x0BA8, 0x0BB4, 0x05B9, 0x02DA,
    0x095A, 0x0B4A, 0x0DA4, 0x0ED1, 0x06E8, 0x0B6A, 0x056D, 0x0535,
    0x0695, 0x0D4A, 0x0DA8, 0x0DD4, 0x06DA, 0x055B, 0x029D, 0x062B,
    0x0B15, 0x0B4A, 0x0B95, 0x05AA, 0x0AAE, 0x092E, 0x0C8F, 0x0527,
    0x0695, 0x06AA, 0x0AD6, 0x055D, 0x029D,
};

static const int32_t umalquraYearStarts[302] = {
    460322, 460676, 461030, 461385, 461739, 462094, 462448, 462803,
    463157, 463511, 463865, 464220, 464574, 464929, 465283, 465638,
    465992, 466346, 466700, 467055, 467410, 467764, 468119, 468473,
    468827, 469181, 469536, 469890, 470245, 470599, 470953, 471307,
    471662, 472016, 472371, 472725, 473080, 473434, 473788, 474142,
    474497, 474851, 475206, 475560, 475914, 476268, 476622, 476977,
    477332, 477686, 478041, 478395, 478749, 479103, 479458, 479812,
    480167, 480522, 480876, 481230, 481584, 481938, 482293, 482647,
    483002, 483356, 483710, 484064, 484419, 484773, 485128, 485483,
    485837, 486191, 486545, 486899, 487254, 487609, 487963, 488318,
    488672, 489026, 489380, 489734, 490089, 490444, 490798, 491152,
    491506, 491860, 492215, 492570, 492924, 493279, 493633, 493987,
    494341, 494695, 495050, 495404, 495759, 496113, 496467, 496821,
    497176, 497530, 497885, 498240, 498594, 498948, 499302, 499656,
    500011, 500366, 500720, 501075, 501429, 501783, 502137, 502492,
    502846, 503201, 503555, 503909, 504263, 504617, 504972, 505327,
    505681, 506036, 506390, 506744, 507098, 507452, 507807, 508161,
    508516, 508870, 509224, 509578, 509933, 510287, 510642, 510996,
    511351, 511705, 512059, 512413, 512768, 513123, 513477, 513831,
    514186, 514540, 514894, 515249, 515604, 515958, 516313, 516667,
    517021, 517375, 517729, 518084, 518439, 518793, 519147, 519501,
    519856, 520210, 520565, 520919, 521274, 521628, 521982, 522336,
    522690, 523045, 523400, 523754, 524108, 524462, 524816, 525171,
    525526, 525880, 526235, 526589, 526943, 527297, 527652, 528006,
    528361, 528715, 529070, 529424, 529778, 530132, 530487, 530841,
    531196, 531550, 531904, 532258, 532613, 532967, 533322, 533677,
    534031, 534385, 534739, 535093, 535448, 535803, 536157, 536512,
    536866, 537220, 537574, 537928, 538283, 538638, 538992, 539346,
    539700, 540054, 540409, 540763, 541118, 541473, 541827, 542181,
    542535, 542889, 543244, 543598, 543953, 544307, 544661, 545015,
    545370, 545724, 546079, 546434, 546788, 547142, 547496, 547850,
    548205, 548560, 548914, 549269, 549623, 549977, 550331, 550686,
    551040, 551395, 551749, 552103, 552457, 552812, 553166, 553521,
    553875, 554230, 554584, 554938, 555292, 555646, 556001, 556356,
    556710, 557064, 557418, 557772, 558127, 558481, 558836, 559191,
    559545, 559899, 560253, 560607, 560962, 561317, 561672, 562026,
    562380, 562734, 563088, 563443, 563797, 564152, 564506, 564861,
    565215, 565569, 565923, 566278, 566633, 566987
};

static int umalquraInRange(int year)
{
    return year >= UMALQURA_YEAR_START && year <= UMALQURA_YEAR_END;
}

static int umalquraMonthLength(int yearIndex, int month)
{
    int value = umalquraYearLengths[yearIndex];
    int bit = (value >> (11 - (month - 1))) & 1;
    return bit ? 30 : 29;
}

static int islamicUmalquraIsLeap(int year)
{
    int index;
    if (!umalquraInRange(year))
        return islamicCivilIsLeap(year);
    index = year - UMALQURA_YEAR_START;
    return umalquraMonthLength(index, 1) + umalquraMonthLength(index, 2) +
           umalquraMonthLength(index, 3) + umalquraMonthLength(index, 4) +
           umalquraMonthLength(index, 5) + umalquraMonthLength(index, 6) +
           umalquraMonthLength(index, 7) + umalquraMonthLength(index, 8) +
           umalquraMonthLength(index, 9) + umalquraMonthLength(index, 10) +
           umalquraMonthLength(index, 11) + umalquraMonthLength(index, 12) == 355;
}

static int islamicUmalquraDaysInYear(int year)
{
    int index;
    if (!umalquraInRange(year))
        return islamicCivilDaysInYear(year);
    index = year - UMALQURA_YEAR_START;
    return umalquraMonthLength(index, 1) + umalquraMonthLength(index, 2) +
           umalquraMonthLength(index, 3) + umalquraMonthLength(index, 4) +
           umalquraMonthLength(index, 5) + umalquraMonthLength(index, 6) +
           umalquraMonthLength(index, 7) + umalquraMonthLength(index, 8) +
           umalquraMonthLength(index, 9) + umalquraMonthLength(index, 10) +
           umalquraMonthLength(index, 11) + umalquraMonthLength(index, 12);
}

static int islamicUmalquraMonthsInYear(int year)
{
    (void)year;
    return 12;
}

static int islamicUmalquraDaysInMonth(int year, int month)
{
    int index;
    if (!umalquraInRange(year))
        return islamicCivilDaysInMonth(year, month);
    if (month < 1 || month > 12)
        return 29;
    index = year - UMALQURA_YEAR_START;
    return umalquraMonthLength(index, month);
}

/* ===== Islamic civil <-> ISO conversion ===== */
#define ISLAMIC_CIVIL_EPOCH_ORDINAL 227014

static int64_t islamicCivilMonthStart(int year, int month)
{
    return (59LL * month + 1) / 2 + 354LL * (year - 1) + floorDiv64(11LL * year + 3, 30);
}

static void tiIslamicCivilToIso(int year, int month, int day, int *isoYear, int *isoMonth, int *isoDay)
{
    int64_t daysFromEpoch = islamicCivilMonthStart(year, month - 1) + (day - 1);
    plainDateTimeFromOrdinalDays(ISLAMIC_CIVIL_EPOCH_ORDINAL + daysFromEpoch, isoYear, isoMonth, isoDay);
}

static void tiIsoToIslamicCivil(int isoYear, int isoMonth, int isoDay, int *year, int *month, int *day)
{
    int64_t ordinal = plainDateTimeToOrdinalDays(isoYear, isoMonth, isoDay);
    int64_t days = ordinal - ISLAMIC_CIVIL_EPOCH_ORDINAL;
    int y = (int)floorDiv64(30 * days + 10646, 10631);
    int64_t yd = islamicCivilMonthStart(y, 0);
    while (yd > days) {
        y--;
        yd = islamicCivilMonthStart(y, 0);
    }
    while (yd + (islamicCivilIsLeap(y) ? 355 : 354) <= days) {
        y++;
        yd = islamicCivilMonthStart(y, 0);
    }
    int doy = (int)(days - yd);
    int m = 0;
    while (m < 11 && doy >= islamicCivilDaysInMonth(y, m + 1)) {
        doy -= islamicCivilDaysInMonth(y, m + 1);
        m++;
    }
    *year = y;
    *month = m + 1;
    *day = doy + 1;
}

/* ===== Islamic tbla <-> ISO conversion ===== */
#define ISLAMIC_TBLA_EPOCH_ORDINAL 227013

static void tiIslamicTblaToIso(int year, int month, int day, int *isoYear, int *isoMonth, int *isoDay)
{
    int64_t daysFromEpoch = islamicCivilMonthStart(year, month - 1) + (day - 1);
    plainDateTimeFromOrdinalDays(ISLAMIC_TBLA_EPOCH_ORDINAL + daysFromEpoch, isoYear, isoMonth, isoDay);
}

static void tiIsoToIslamicTbla(int isoYear, int isoMonth, int isoDay, int *year, int *month, int *day)
{
    int64_t ordinal = plainDateTimeToOrdinalDays(isoYear, isoMonth, isoDay);
    int64_t days = ordinal - ISLAMIC_TBLA_EPOCH_ORDINAL;
    int y = (int)floorDiv64(30 * days + 10646, 10631);
    int64_t yd = islamicCivilMonthStart(y, 0);
    while (yd > days) {
        y--;
        yd = islamicCivilMonthStart(y, 0);
    }
    while (yd + (islamicCivilIsLeap(y) ? 355 : 354) <= days) {
        y++;
        yd = islamicCivilMonthStart(y, 0);
    }
    int doy = (int)(days - yd);
    int m = 0;
    while (m < 11 && doy >= islamicCivilDaysInMonth(y, m + 1)) {
        doy -= islamicCivilDaysInMonth(y, m + 1);
        m++;
    }
    *year = y;
    *month = m + 1;
    *day = doy + 1;
}

static void tiIslamicUmalquraToIso(int year, int month, int day, int *isoYear, int *isoMonth, int *isoDay)
{
    if (umalquraInRange(year)) {
        int index = year - UMALQURA_YEAR_START;
        int64_t daysFromEpoch = umalquraYearStarts[index];
        int m;
        for (m = 1; m < month; m++)
            daysFromEpoch += umalquraMonthLength(index, m);
        daysFromEpoch += (day - 1);
        plainDateTimeFromOrdinalDays(ISLAMIC_CIVIL_EPOCH_ORDINAL + daysFromEpoch, isoYear, isoMonth, isoDay);
    } else {
        /* Fallback to civil outside table range */
        tiIslamicCivilToIso(year, month, day, isoYear, isoMonth, isoDay);
    }
}

static void tiIsoToIslamicUmalqura(int isoYear, int isoMonth, int isoDay, int *year, int *month, int *day)
{
    int64_t ordinal = plainDateTimeToOrdinalDays(isoYear, isoMonth, isoDay);
    int64_t days = ordinal - ISLAMIC_CIVIL_EPOCH_ORDINAL;
    int y, index;
    /* Check if within table range */
    if (days >= umalquraYearStarts[0] && days < umalquraYearStarts[301]) {
        /* Binary search for year */
        int lo = 0, hi = 300;
        while (lo < hi) {
            int mid = lo + (hi - lo + 1) / 2;
            if (umalquraYearStarts[mid] <= days)
                lo = mid;
            else
                hi = mid - 1;
        }
        y = UMALQURA_YEAR_START + lo;
        index = lo;
    } else {
        /* Fallback to civil */
        tiIsoToIslamicCivil(isoYear, isoMonth, isoDay, year, month, day);
        return;
    }
    {
        int64_t yd = umalquraYearStarts[index];
        int doy = (int)(days - yd);
        int m = 0;
        while (m < 11) {
            int mlen = umalquraMonthLength(index, m + 1);
            if (doy < mlen)
                break;
            doy -= mlen;
            m++;
        }
        *year = y;
        *month = m + 1;
        *day = doy + 1;
    }
}

/* ===== Calendar <-> ISO conversion functions ===== */

/* Coptic epoch: Thout 1, year 1 = August 29, 284 CE = ordinal 103604 */
#define COPTIC_EPOCH_ORDINAL 103604

static void tiCopticToIso(int year, int month, int day, int *isoYear, int *isoMonth, int *isoDay)
{
    int64_t ordinal = COPTIC_EPOCH_ORDINAL + 365 * (int64_t)(year - 1) + floorDiv64(year, 4) + 30 * (month - 1) + (day - 1);
    plainDateTimeFromOrdinalDays(ordinal, isoYear, isoMonth, isoDay);
}

static void tiIsoToCoptic(int isoYear, int isoMonth, int isoDay, int *year, int *month, int *day)
{
    int64_t ordinal = plainDateTimeToOrdinalDays(isoYear, isoMonth, isoDay);
    int64_t copticOrdinal = ordinal - COPTIC_EPOCH_ORDINAL;
    int64_t q = floorDiv64(copticOrdinal, 1461);
    int64_t r = copticOrdinal - q * 1461;
    int n;
    if (r < 365) n = 0;
    else if (r < 730) n = 1;
    else if (r < 1096) n = 2;
    else n = 3;
    *year = (int)(4 * q + n + 1);
    {
        int64_t rdYearStart = 365 * (*year - 1) + floorDiv64(*year, 4);
        int64_t remaining = copticOrdinal - rdYearStart;
        if (month)
            *month = (int)(remaining / 30 + 1);
        if (day)
            *day = (int)(remaining % 30 + 1);
    }
}

/* Ethiopic epoch: Maskaram 1, year 1 = August 27, 8 CE = ordinal 2795 */
#define ETHIOPIC_EPOCH_ORDINAL 2795

static void tiEthiopicToIso(int year, int month, int day, int *isoYear, int *isoMonth, int *isoDay)
{
    int64_t ordinal = ETHIOPIC_EPOCH_ORDINAL + 365 * (int64_t)(year - 1) + floorDiv64(year, 4) + 30 * (month - 1) + (day - 1);
    plainDateTimeFromOrdinalDays(ordinal, isoYear, isoMonth, isoDay);
}

static void tiIsoToEthiopic(int isoYear, int isoMonth, int isoDay, int *year, int *month, int *day)
{
    int64_t ordinal = plainDateTimeToOrdinalDays(isoYear, isoMonth, isoDay);
    int64_t ethiopicOrdinal = ordinal - ETHIOPIC_EPOCH_ORDINAL;
    int64_t q = floorDiv64(ethiopicOrdinal, 1461);
    int64_t r = ethiopicOrdinal - q * 1461;
    int n;
    if (r < 365) n = 0;
    else if (r < 730) n = 1;
    else if (r < 1096) n = 2;
    else n = 3;
    *year = (int)(4 * q + n + 1);
    {
        int64_t rdYearStart = 365 * (*year - 1) + floorDiv64(*year, 4);
        int64_t remaining = ethiopicOrdinal - rdYearStart;
        if (month)
            *month = (int)(remaining / 30 + 1);
        if (day)
            *day = (int)(remaining % 30 + 1);
    }
}

static void tiEthioaaToIso(int year, int month, int day, int *isoYear, int *isoMonth, int *isoDay)
{
    tiEthiopicToIso(year - 5500, month, day, isoYear, isoMonth, isoDay);
}

static void tiIsoToEthioaa(int isoYear, int isoMonth, int isoDay, int *year, int *month, int *day)
{
    tiIsoToEthiopic(isoYear, isoMonth, isoDay, year, month, day);
    *year += 5500;
}

/* Persian epoch: 1 Farvardin 1 AP = March 21, 622 CE = ordinal 226894 */
#define PERSIAN_EPOCH_ORDINAL 226894

static void tiPersianToIso(int year, int month, int day, int *isoYear, int *isoMonth, int *isoDay)
{
    static const int numberDays[12] = {0, 31, 62, 93, 124, 155, 186, 216, 246, 276, 306, 336};
    int64_t daysFromEpoch = 365LL * (year - 1) + floorDiv64(8LL * year + 21, 33);
    if (month > 1)
        daysFromEpoch += numberDays[month - 1];
    daysFromEpoch += day - 1;
    plainDateTimeFromOrdinalDays(PERSIAN_EPOCH_ORDINAL + daysFromEpoch, isoYear, isoMonth, isoDay);
}

static void tiIsoToPersian(int isoYear, int isoMonth, int isoDay, int *year, int *month, int *day)
{
    static const int numberDays[12] = {0, 31, 62, 93, 124, 155, 186, 216, 246, 276, 306, 336};
    int64_t ordinal = plainDateTimeToOrdinalDays(isoYear, isoMonth, isoDay);
    int64_t days = ordinal - PERSIAN_EPOCH_ORDINAL;
    int64_t y = floorDiv64(33LL * days + 3, 12053) + 1;
    int64_t farvardin1 = 365LL * (y - 1) + floorDiv64(8LL * y + 21, 33);
    int64_t dayOfYear = days - farvardin1;
    if (dayOfYear == 365 && !persianIsLeap((int)y)) {
        y++;
        farvardin1 = 365LL * (y - 1) + floorDiv64(8LL * y + 21, 33);
        dayOfYear = days - farvardin1;
    }
    int64_t m;
    if (dayOfYear < 216) {
        m = dayOfYear / 31;
    } else {
        m = (dayOfYear - 6) / 30;
    }
    *year = (int)y;
    *month = (int)(m + 1);
    *day = (int)(dayOfYear - numberDays[m] + 1);
}

/* Chinese/Dangi date <-> ISO conversion using precomputed tables */
static int tiChineseDateToIso(int calendarYear, int calendarMonth, int calendarDay,
                                  int *isoYear, int *isoMonth, int *isoDay,
                                  const ChineseCalendarEntry *data, int count)
{
    const ChineseCalendarEntry *e;
    int64_t nyOrdinal, targetOrdinal;
    int doy = calendarDay;
    int i;
    int index = calendarYear - 1800;
    if (index < 0 || index >= count)
        return -1;
    e = &data[index];
    if (calendarMonth < 1 || calendarMonth > cceNumberMonths(e) || calendarDay < 1 || calendarDay > cceMonthLength(e, calendarMonth - 1))
        return -1;
    nyOrdinal = plainDateTimeToOrdinalDays(calendarYear, cceCnyMonth(e), cceCnyDay(e));
    for (i = 0; i < calendarMonth - 1; i++)
        doy += cceMonthLength(e, i);
    targetOrdinal = nyOrdinal + doy - 1;
    plainDateTimeFromOrdinalDays(targetOrdinal, isoYear, isoMonth, isoDay);
    return 0;
}

static int tiIsoToChineseDate(int isoYear, int isoMonth, int isoDay,
                                  int *calendarYear, int *calendarMonth, int *calendarDay,
                                  const ChineseCalendarEntry *data, int count)
{
    int64_t targetOrdinal = plainDateTimeToOrdinalDays(isoYear, isoMonth, isoDay);
    int i;
    for (i = 0; i < count; i++) {
        const ChineseCalendarEntry *e = &data[i];
        int64_t nyOrdinal = plainDateTimeToOrdinalDays(1800 + i, cceCnyMonth(e), cceCnyDay(e));
        int daysInYear = 0;
        int j;
        for (j = 0; j < cceNumberMonths(e); j++)
            daysInYear += cceMonthLength(e, j);
        if (targetOrdinal >= nyOrdinal && targetOrdinal < nyOrdinal + daysInYear) {
            int doy = (int)(targetOrdinal - nyOrdinal) + 1;
            int month = 1;
            while (month <= cceNumberMonths(e) && doy > cceMonthLength(e, month - 1)) {
                doy -= cceMonthLength(e, month - 1);
                month++;
            }
            *calendarYear = 1800 + i;
            *calendarMonth = month;
            *calendarDay = doy;
            return 0;
        }
    }
    return -1;
}

/* CalendarDateToISO: convert calendar year/month/day to ISO year/month/day */
int tiCalendarDateToIso(CalendarType cal, int calendarYear, int calendarMonth, int calendarDay,
                            int *isoYear, int *isoMonth, int *isoDay)
{
    switch (cal) {
    case CAL_ISO8601:
    case CAL_GREGORY:
    case CAL_JAPANESE:
        *isoYear = calendarYear;
        *isoMonth = calendarMonth;
        *isoDay = calendarDay;
        return 0;
    case CAL_BUDDHIST:
        *isoYear = calendarYear - 543;
        *isoMonth = calendarMonth;
        *isoDay = calendarDay;
        return 0;
    case CAL_ROC:
        *isoYear = calendarYear + 1911;
        *isoMonth = calendarMonth;
        *isoDay = calendarDay;
        return 0;
    case CAL_COPTIC:
        tiCopticToIso(calendarYear, calendarMonth, calendarDay, isoYear, isoMonth, isoDay);
        return 0;
    case CAL_ETHIOPIC:
        tiEthiopicToIso(calendarYear, calendarMonth, calendarDay, isoYear, isoMonth, isoDay);
        return 0;
    case CAL_ETHIOAA:
        tiEthioaaToIso(calendarYear, calendarMonth, calendarDay, isoYear, isoMonth, isoDay);
        return 0;
    case CAL_HEBREW:
        tiHebrewDateToIso(calendarYear, calendarMonth, calendarDay, isoYear, isoMonth, isoDay);
        return 0;
    case CAL_PERSIAN:
        tiPersianToIso(calendarYear, calendarMonth, calendarDay, isoYear, isoMonth, isoDay);
        return 0;
    case CAL_ISLAMIC_CIVIL:
        tiIslamicCivilToIso(calendarYear, calendarMonth, calendarDay, isoYear, isoMonth, isoDay);
        return 0;
    case CAL_ISLAMIC_TBLA:
        tiIslamicTblaToIso(calendarYear, calendarMonth, calendarDay, isoYear, isoMonth, isoDay);
        return 0;
    case CAL_ISLAMIC_UMALQURA:
        tiIslamicUmalquraToIso(calendarYear, calendarMonth, calendarDay, isoYear, isoMonth, isoDay);
        return 0;
    case CAL_INDIAN:
        return tiIndianToIso(calendarYear, calendarMonth, calendarDay, isoYear, isoMonth, isoDay);
    case CAL_CHINESE:
        if (tiChineseDateToIso(calendarYear, calendarMonth, calendarDay, isoYear, isoMonth, isoDay,
                                    chineseCalendarData,
                                    sizeof(chineseCalendarData) / sizeof(chineseCalendarData[0])) == 0)
            return 0;
        break;
    case CAL_DANGI:
        if (tiChineseDateToIso(calendarYear, calendarMonth, calendarDay, isoYear, isoMonth, isoDay,
                                    dangiCalendarData,
                                    sizeof(dangiCalendarData) / sizeof(dangiCalendarData[0])) == 0)
            return 0;
        break;
    default:
        break;
    }
    /* Fallback: treat calendar date as ISO date (old behavior) */
    *isoYear = calendarYear;
    *isoMonth = calendarMonth;
    *isoDay = calendarDay;
    return 0;
}

/* ISOToCalendarDate: convert ISO year/month/day to calendar year/month/day */
int tiIsoToCalendarDate(CalendarType cal, int isoYear, int isoMonth, int isoDay,
                            int *calendarYear, int *calendarMonth, int *calendarDay)
{
    switch (cal) {
    case CAL_ISO8601:
    case CAL_GREGORY:
    case CAL_JAPANESE:
        *calendarYear = isoYear;
        *calendarMonth = isoMonth;
        *calendarDay = isoDay;
        return 0;
    case CAL_BUDDHIST:
        *calendarYear = isoYear + 543;
        *calendarMonth = isoMonth;
        *calendarDay = isoDay;
        return 0;
    case CAL_ROC:
        *calendarYear = isoYear - 1911;
        *calendarMonth = isoMonth;
        *calendarDay = isoDay;
        return 0;
    case CAL_COPTIC:
        tiIsoToCoptic(isoYear, isoMonth, isoDay, calendarYear, calendarMonth, calendarDay);
        return 0;
    case CAL_ETHIOPIC:
        tiIsoToEthiopic(isoYear, isoMonth, isoDay, calendarYear, calendarMonth, calendarDay);
        return 0;
    case CAL_ETHIOAA:
        tiIsoToEthioaa(isoYear, isoMonth, isoDay, calendarYear, calendarMonth, calendarDay);
        return 0;
    case CAL_HEBREW:
        tiIsoToHebrewDate(isoYear, isoMonth, isoDay, calendarYear, calendarMonth, calendarDay);
        return 0;
    case CAL_PERSIAN:
        tiIsoToPersian(isoYear, isoMonth, isoDay, calendarYear, calendarMonth, calendarDay);
        return 0;
    case CAL_ISLAMIC_CIVIL:
        tiIsoToIslamicCivil(isoYear, isoMonth, isoDay, calendarYear, calendarMonth, calendarDay);
        return 0;
    case CAL_ISLAMIC_TBLA:
        tiIsoToIslamicTbla(isoYear, isoMonth, isoDay, calendarYear, calendarMonth, calendarDay);
        return 0;
    case CAL_ISLAMIC_UMALQURA:
        tiIsoToIslamicUmalqura(isoYear, isoMonth, isoDay, calendarYear, calendarMonth, calendarDay);
        return 0;
    case CAL_INDIAN:
        return tiIsoToIndian(isoYear, isoMonth, isoDay, calendarYear, calendarMonth, calendarDay);
    case CAL_CHINESE:
        if (tiIsoToChineseDate(isoYear, isoMonth, isoDay, calendarYear, calendarMonth, calendarDay,
                                    chineseCalendarData,
                                    sizeof(chineseCalendarData) / sizeof(chineseCalendarData[0])) == 0)
            return 0;
        break;
    case CAL_DANGI:
        if (tiIsoToChineseDate(isoYear, isoMonth, isoDay, calendarYear, calendarMonth, calendarDay,
                                    dangiCalendarData,
                                    sizeof(dangiCalendarData) / sizeof(dangiCalendarData[0])) == 0)
            return 0;
        break;
    default:
        break;
    }
    /* Fallback: treat ISO date as calendar date (old behavior) */
    *calendarYear = isoYear;
    *calendarMonth = isoMonth;
    *calendarDay = isoDay;
    return 0;
}

/* ===== Public dispatch functions ===== */

int tiCalendarIsLeapYear(CalendarType cal, int year)
{
    switch (cal) {
    case CAL_COPTIC:
    case CAL_ETHIOPIC:
    case CAL_ETHIOAA:
        return copticEthiopicIsLeap(year);
    case CAL_PERSIAN:
        return persianIsLeap(year);
    case CAL_ISLAMIC_CIVIL:
    case CAL_ISLAMIC_TBLA:
        return islamicCivilIsLeap(year);
    case CAL_INDIAN:
        return indianIsLeap(year);
    case CAL_CHINESE:
        return tiCalendarIsLeapYearChinese(year);
    case CAL_DANGI:
        return tiCalendarIsLeapYearDangi(year);
    case CAL_HEBREW:
        return hebrewIsLeap(year);
    case CAL_ISLAMIC_UMALQURA:
        return islamicUmalquraIsLeap(year);
    case CAL_BUDDHIST:
        return plainDateIsLeapYear(year - 543);
    case CAL_ROC:
        return plainDateIsLeapYear(year + 1911);
    case CAL_GREGORY:
    case CAL_JAPANESE:
    case CAL_ISO8601:
    default:
        return plainDateIsLeapYear(year);
    }
}

int tiCalendarDaysInYear(CalendarType cal, int year)
{
    switch (cal) {
    case CAL_COPTIC:
    case CAL_ETHIOPIC:
    case CAL_ETHIOAA:
        return copticEthiopicDaysInYear(year);
    case CAL_PERSIAN:
        return persianDaysInYear(year);
    case CAL_ISLAMIC_CIVIL:
    case CAL_ISLAMIC_TBLA:
        return islamicCivilDaysInYear(year);
    case CAL_INDIAN:
        return indianDaysInYear(year);
    case CAL_CHINESE:
        return tiCalendarDaysInYearChinese(year);
    case CAL_DANGI:
        return tiCalendarDaysInYearDangi(year);
    case CAL_HEBREW:
        return hebrewDaysInYear(year);
    case CAL_ISLAMIC_UMALQURA:
        return islamicUmalquraDaysInYear(year);
    case CAL_BUDDHIST:
        return plainDateIsLeapYear(year - 543) ? 366 : 365;
    case CAL_ROC:
        return plainDateIsLeapYear(year + 1911) ? 366 : 365;
    case CAL_GREGORY:
    case CAL_JAPANESE:
    case CAL_ISO8601:
    default:
        return plainDateIsLeapYear(year) ? 366 : 365;
    }
}

int tiCalendarMonthsInYear(CalendarType cal, int year)
{
    switch (cal) {
    case CAL_COPTIC:
    case CAL_ETHIOPIC:
    case CAL_ETHIOAA:
        return copticEthiopicMonthsInYear(year);
    case CAL_PERSIAN:
        return persianMonthsInYear(year);
    case CAL_ISLAMIC_CIVIL:
    case CAL_ISLAMIC_TBLA:
        return islamicCivilMonthsInYear(year);
    case CAL_INDIAN:
        return indianMonthsInYear(year);
    case CAL_CHINESE:
        return tiCalendarMonthsInYearChinese(year);
    case CAL_DANGI:
        return tiCalendarMonthsInYearDangi(year);
    case CAL_HEBREW:
        return hebrewMonthsInYear(year);
    case CAL_ISLAMIC_UMALQURA:
        return islamicUmalquraMonthsInYear(year);
    case CAL_BUDDHIST:
    case CAL_GREGORY:
    case CAL_JAPANESE:
    case CAL_ROC:
    case CAL_ISO8601:
    default:
        return 12;
    }
}

int tiCalendarDaysInMonth(CalendarType cal, int year, int month)
{
    switch (cal) {
    case CAL_COPTIC:
    case CAL_ETHIOPIC:
    case CAL_ETHIOAA:
        return copticEthiopicDaysInMonth(year, month);
    case CAL_PERSIAN:
        return persianDaysInMonth(year, month);
    case CAL_ISLAMIC_CIVIL:
    case CAL_ISLAMIC_TBLA:
        return islamicCivilDaysInMonth(year, month);
    case CAL_INDIAN:
        return indianDaysInMonth(year, month);
    case CAL_CHINESE:
        return tiCalendarDaysInMonthChinese(year, month);
    case CAL_DANGI:
        return tiCalendarDaysInMonthDangi(year, month);
    case CAL_HEBREW:
        return hebrewDaysInMonth(year, month);
    case CAL_ISLAMIC_UMALQURA:
        return islamicUmalquraDaysInMonth(year, month);
    case CAL_BUDDHIST:
        return plainDateDaysInMonth(year - 543, month);
    case CAL_ROC:
        return plainDateDaysInMonth(year + 1911, month);
    case CAL_GREGORY:
    case CAL_JAPANESE:
    case CAL_ISO8601:
    default:
        return plainDateDaysInMonth(year, month);
    }
}

int tiCalendarDayOfYear(CalendarType cal, int year, int month, int day)
{
    int doy = 0;
    int i;
    int dim = tiCalendarDaysInMonth(cal, year, month);
    if (day > dim) day = dim;
    else if (day < 1) day = 1;
    switch (cal) {
    case CAL_COPTIC:
    case CAL_ETHIOPIC:
    case CAL_ETHIOAA:
        if (month > 13)
            month = 13;
        doy = (month - 1) * 30 + day;
        return doy;
    case CAL_PERSIAN: {
        int pl[12] = {31, 31, 31, 31, 31, 31, 30, 30, 30, 30, 30, 29};
        if (persianIsLeap(year))
            pl[11] = 30;
        for (i = 0; i < month - 1; i++)
            doy += pl[i];
        return doy + day;
    }
    case CAL_ISLAMIC_CIVIL:
    case CAL_ISLAMIC_TBLA: {
        int il[12] = {30, 29, 30, 29, 30, 29, 30, 29, 30, 29, 30, 29};
        if (islamicCivilIsLeap(year))
            il[11] = 30;
        for (i = 0; i < month - 1; i++)
            doy += il[i];
        return doy + day;
    }
    case CAL_INDIAN: {
        int il2[12] = {30, 31, 31, 31, 31, 31, 30, 30, 30, 30, 30, 30};
        if (indianIsLeap(year))
            il2[0] = 31;
        for (i = 0; i < month - 1; i++)
            doy += il2[i];
        return doy + day;
    }
    case CAL_HEBREW: {
        for (i = 1; i < month; i++)
            doy += hebrewDaysInMonth(year, i);
        return doy + day;
    }
    case CAL_CHINESE: {
        const ChineseCalendarEntry *entry = lookupChineseYear(year);
        if (!entry || month < 1 || month > cceNumberMonths(entry))
            return (month - 1) * 29 + day;
        for (i = 0; i < month - 1; i++)
            doy += cceMonthLength(entry, i);
        return doy + day;
    }
    case CAL_DANGI: {
        const ChineseCalendarEntry *entry = lookupDangiYear(year);
        if (!entry || month < 1 || month > cceNumberMonths(entry))
            return (month - 1) * 29 + day;
        for (i = 0; i < month - 1; i++)
            doy += cceMonthLength(entry, i);
        return doy + day;
    }
    case CAL_ISLAMIC_UMALQURA: {
        if (umalquraInRange(year)) {
            int index = year - UMALQURA_YEAR_START;
            for (i = 1; i < month; i++)
                doy += umalquraMonthLength(index, i);
        } else {
            for (i = 1; i < month; i++)
                doy += islamicCivilDaysInMonth(year, i);
        }
        return doy + day;
    }
    case CAL_BUDDHIST:
        return plainDateDayOfYear(year - 543, month, day);
    case CAL_ROC:
        return plainDateDayOfYear(year + 1911, month, day);
    case CAL_GREGORY:
    case CAL_JAPANESE:
    case CAL_ISO8601:
    default:
        return plainDateDayOfYear(year, month, day);
    }
}

/* ------------------------------------------------------------------ */
/* Calendar-aware date arithmetic for non-ISO calendars               */
/* ------------------------------------------------------------------ */

static int compareCalendarDates(CalendarType cal, int y1, int m1, int d1,
                                    int y2, int m2, int d2)
{
    (void)cal;
    if (y1 != y2) return (y1 < y2) ? -1 : 1;
    if (m1 != m2) return (m1 < m2) ? -1 : 1;
    if (d1 != d2) return (d1 < d2) ? -1 : 1;
    return 0;
}

static int64_t calendarDaysBetween(CalendarType cal, int y1, int m1, int d1,
                                       int y2, int m2, int d2)
{
    int cmp = compareCalendarDates(cal, y1, m1, d1, y2, m2, d2);
    if (cmp == 0) return 0;

    int sy = y1, sm = m1, sd = d1;
    int ey = y2, em = m2, ed = d2;
    int sign = 1;

    if (cmp > 0) {
        sy = y2; sm = m2; sd = d2;
        ey = y1; em = m1; ed = d1;
        sign = -1;
    }

    int64_t doyS = tiCalendarDayOfYear(cal, sy, sm, sd);
    int64_t doyE = tiCalendarDayOfYear(cal, ey, em, ed);
    int64_t total = 0;

    if (sy == ey) {
        total = doyE - doyS;
    } else {
        total = tiCalendarDaysInYear(cal, sy) - doyS;
        for (int y = sy + 1; y < ey; y++)
            total += tiCalendarDaysInYear(cal, y);
        total += doyE;
    }

    return total * sign;
}

static void tiBalanceMonth(int *year, int *month, CalendarType cal)
{
    int maximumMonth;
    while (1) {
        maximumMonth = (cal == CAL_ISO8601 || cal == CAL_GREGORY) ? 12 : tiCalendarMonthsInYear(cal, *year);
        if (*month <= maximumMonth && *month >= 1)
            break;
        if (*month > maximumMonth) {
            *month -= maximumMonth;
            (*year)++;
        } else {
            (*year)--;
            maximumMonth = (cal == CAL_ISO8601 || cal == CAL_GREGORY) ? 12 : tiCalendarMonthsInYear(cal, *year);
            *month += maximumMonth;
        }
    }
}

void tiCalendarDateUntil(CalendarType cal, int oneYear, int oneMonth, int oneDay,
                             int twoYear, int twoMonth, int twoDay,
                             int largestUnit,
                             int64_t *outYears, int64_t *outMonths,
                             int64_t *outWeeks, int64_t *outDays)
{
    if (cal == CAL_ISO8601 || cal == CAL_GREGORY ||
        cal == CAL_BUDDHIST || cal == CAL_ROC || cal == CAL_JAPANESE) {
        tiIsoCalendarDateUntil(oneYear, oneMonth, oneDay,
                                    twoYear, twoMonth, twoDay, (TIUnit)largestUnit,
                                    outYears, outMonths, outWeeks, outDays);
        return;
    }

    if (outYears) *outYears = 0;
    if (outMonths) *outMonths = 0;
    if (outWeeks) *outWeeks = 0;
    if (outDays) *outDays = 0;

    int cmp = compareCalendarDates(cal, oneYear, oneMonth, oneDay,
                                      twoYear, twoMonth, twoDay);
    if (cmp == 0)
        return;

    int sign = (cmp > 0) ? -1 : 1;
    int64_t years = 0, months = 0, weeks = 0, days = 0;
    int cy = oneYear, cm = oneMonth, cd = oneDay;

    if (largestUnit == TI_UNIT_YEAR) {
        while (1) {
            int ny = cy + sign;
            int nm = cm;
            int nd = cd;

            int c = compareCalendarDates(cal, ny, nm, nd,
                                            twoYear, twoMonth, twoDay);
            if (sign > 0 && c > 0) break;
            if (sign < 0 && c < 0) break;
            cy = ny; cm = nm; cd = nd;
            years += sign;
        }
    }

    if (largestUnit == TI_UNIT_YEAR || largestUnit == TI_UNIT_MONTH) {
        while (1) {
            int ny = cy;
            int nm = cm + sign;
            int nd = cd;
            if (nm > tiCalendarMonthsInYear(cal, ny)) {
                nm = 1;
                ny++;
            } else if (nm < 1) {
                ny--;
                nm = tiCalendarMonthsInYear(cal, ny);
            }

            int c = compareCalendarDates(cal, ny, nm, nd,
                                            twoYear, twoMonth, twoDay);
            if (sign > 0 && c > 0) break;
            if (sign < 0 && c < 0) break;
            cy = ny; cm = nm; cd = nd;
            months += sign;
        }
    }

    days = calendarDaysBetween(cal, cy, cm, cd, twoYear, twoMonth, twoDay);

    if (largestUnit == TI_UNIT_WEEK) {
        weeks = days / 7;
        days = days % 7;
    }

    if (outYears) *outYears = years;
    if (outMonths) *outMonths = months;
    if (outWeeks) *outWeeks = weeks;
    if (outDays) *outDays = days;
}

void tiCalendarDateUntilWithMonthcode(CalendarType cal,
    int oneYear, int oneMonth, int oneDay,
    int oneMc, BOOL oneHasMc, BOOL oneHasL,
    int twoYear, int twoMonth, int twoDay,
    int twoMc, BOOL twoHasMc, BOOL twoHasL,
    int largestUnit,
    int64_t *outYears, int64_t *outMonths,
    int64_t *outWeeks, int64_t *outDays)
{
    /* non-ISO calendar date until with monthCode */
    if (cal == CAL_ISO8601 || cal == CAL_GREGORY ||
        cal == CAL_BUDDHIST || cal == CAL_ROC || cal == CAL_JAPANESE) {
        tiIsoCalendarDateUntil(oneYear, oneMonth, oneDay,
                                    twoYear, twoMonth, twoDay, (TIUnit)largestUnit,
                                    outYears, outMonths, outWeeks, outDays);
        return;
    }

    if (outYears) *outYears = 0;
    if (outMonths) *outMonths = 0;
    if (outWeeks) *outWeeks = 0;
    if (outDays) *outDays = 0;

    int useMc = oneHasMc && twoHasMc;
    int cmp;
    if (useMc) {
        if (oneYear != twoYear)
            cmp = (oneYear < twoYear) ? -1 : 1;
        else if (oneMc != twoMc)
            cmp = (oneMc < twoMc) ? -1 : 1;
        else if (oneHasL != twoHasL)
            cmp = oneHasL ? 1 : -1;
        else if (oneDay != twoDay)
            cmp = (oneDay < twoDay) ? -1 : 1;
        else
            cmp = 0;
    } else {
        cmp = compareCalendarDates(cal, oneYear, oneMonth, oneDay,
                                      twoYear, twoMonth, twoDay);
    }
    if (cmp == 0)
        return;

    int sign = (cmp > 0) ? -1 : 1;
    int64_t years = 0, months = 0, weeks = 0, days = 0;
    int cy = oneYear, cm = oneMonth, cd = oneDay;

    if (largestUnit == TI_UNIT_YEAR) {
        years = (int64_t)twoYear - (int64_t)oneYear;
        if (useMc) {
            /* Compute monthCode comparison: sign of (target monthCode - source monthCode) */
            int monthCode_cmp = 0;
            if (twoMc > oneMc)
                monthCode_cmp = 1;
            else if (twoMc < oneMc)
                monthCode_cmp = -1;
            else {
                if (twoHasL > oneHasL)
                    monthCode_cmp = 1;
                else if (twoHasL < oneHasL)
                    monthCode_cmp = -1;
                else
                    monthCode_cmp = (twoDay > oneDay) ? 1 : (twoDay < oneDay) ? -1 : 0;
            }
            /* If monthCode ordering disagrees with overall ordering, adjust years */
            if (monthCode_cmp * sign < 0)
                years -= sign;

            /* Verify: add years to source and check if it overshoots target */
            if (years != 0) {
                int vy = oneYear + (int)years;
                int vm = tiCalendarMonthCodeToMonth(cal, vy, oneMc, oneHasL);
                if (vm < 0)
                    vm = tiCalendarMonthCodeToMonth(cal, vy, oneMc, 0);
                int variableDefinition = oneDay;
                int c = compareCalendarDates(cal, vy, vm, variableDefinition, twoYear, twoMonth, twoDay);
                if (sign == 1 && c > 0)
                    years -= 1;
                else if (sign == -1 && c < 0)
                    years += 1;
            }
        } else {
            if (sign == 1 && (twoMonth < oneMonth || (twoMonth == oneMonth && twoDay < oneDay)))
                years -= 1;
            else if (sign == -1 && (twoMonth > oneMonth || (twoMonth == oneMonth && twoDay > oneDay)))
                years += 1;
        }
        cy = oneYear + (int)years;
        if (useMc) {
            cm = tiCalendarMonthCodeToMonth(cal, cy, oneMc, oneHasL);
            if (cm < 0)
                cm = tiCalendarMonthCodeToMonth(cal, cy, oneMc, 0);
        } else {
            cm = oneMonth;
        }
        cd = oneDay;
    }

    if (largestUnit == TI_UNIT_YEAR || largestUnit == TI_UNIT_MONTH) {
        int64_t m = 0;
        int baseYear = cy, baseMonth = cm, baseDay = cd;
        while (1) {
            int candidateYear = baseYear;
            int candidateMonth = baseMonth + (int)((m + 1) * sign);
            int candidateDay = baseDay;
            tiBalanceMonth(&candidateYear, &candidateMonth, cal);

            int c, mc = 0, hasL = 0;
            if (useMc) {
                tiCalendarMonthToMonthCode(cal, candidateYear, candidateMonth, &mc, &hasL);
                if (candidateYear != twoYear)
                    c = (candidateYear < twoYear) ? -1 : 1;
                else if (mc != twoMc)
                    c = (mc < twoMc) ? -1 : 1;
                else if (hasL != twoHasL)
                    c = hasL ? 1 : -1;
                else if (candidateDay != twoDay)
                    c = (candidateDay < twoDay) ? -1 : 1;
                else
                    c = 0;
            } else {
                c = compareCalendarDates(cal, candidateYear, candidateMonth, candidateDay,
                                            twoYear, twoMonth, twoDay);
            }
            if (sign > 0 && c > 0) break;
            if (sign < 0 && c < 0) break;
            m++;
        }
        months = m * sign;

        cy = baseYear;
        cm = baseMonth + (int)months;
        cd = baseDay;
        tiBalanceMonth(&cy, &cm, cal);
    }

    days = calendarDaysBetween(cal, cy, cm, cd, twoYear, twoMonth, twoDay);

    if (largestUnit == TI_UNIT_WEEK) {
        weeks = days / 7;
        days = days % 7;
    }

    if (outYears) *outYears = years;
    if (outMonths) *outMonths = months;
    if (outWeeks) *outWeeks = weeks;
    if (outDays) *outDays = days;
}

int tiCalendarMonthCodeToMonth(CalendarType cal, int year, int monthCode, int hasL)
{
    if (cal == CAL_HEBREW) {
        if (tiCalendarIsLeapYear(cal, year)) {
            if (monthCode == 5 && hasL)
                return 6;
            if (monthCode <= 5)
                return monthCode;
            return monthCode + 1;
        }
        if (monthCode == 5 && hasL)
            return 6;
        return monthCode;
    }
    if (cal == CAL_CHINESE) {
        const ChineseCalendarEntry *e = lookupChineseYear(year);
        if (!e || cceLeapMonth(e) == 0) {
            if (hasL) return -1;
            return monthCode;
        }
        int leapPos = cceLeapMonth(e);
        if (monthCode == leapPos && hasL)
            return leapPos + 1;
        if (monthCode < leapPos) {
            if (hasL) return -1;
            return monthCode;
        }
        if (monthCode == leapPos && !hasL)
            return monthCode;
        if (hasL) return -1;
        return monthCode + 1;
    }
    if (cal == CAL_DANGI) {
        const ChineseCalendarEntry *e = lookupDangiYear(year);
        if (!e || cceLeapMonth(e) == 0) {
            if (hasL) return -1;
            return monthCode;
        }
        int leapPos = cceLeapMonth(e);
        if (monthCode == leapPos && hasL)
            return leapPos + 1;
        if (monthCode < leapPos) {
            if (hasL) return -1;
            return monthCode;
        }
        if (monthCode == leapPos && !hasL)
            return monthCode;
        if (hasL) return -1;
        return monthCode + 1;
    }
    return monthCode;
}

static void monthToMonthCodeWithLeap(int month, int leapPos, int *outMonthCode, int *outHasL)
{
    if (month <= leapPos) {
        *outMonthCode = month;
    } else if (month == leapPos + 1) {
        *outMonthCode = leapPos;
        *outHasL = 1;
    } else {
        *outMonthCode = month - 1;
    }
}

void tiCalendarMonthToMonthCode(CalendarType cal, int year, int month,
                                      int *outMonthCode, int *outHasL)
{
    *outHasL = 0;
    switch (cal) {
    case CAL_HEBREW:
        if (tiCalendarIsLeapYear(cal, year))
            monthToMonthCodeWithLeap(month, 5, outMonthCode, outHasL);
        else
            *outMonthCode = month;
        break;
    case CAL_CHINESE: {
        const ChineseCalendarEntry *e = lookupChineseYear(year);
        if (!e || cceLeapMonth(e) == 0)
            *outMonthCode = month;
        else
            monthToMonthCodeWithLeap(month, cceLeapMonth(e), outMonthCode, outHasL);
        break;
    }
    case CAL_DANGI: {
        const ChineseCalendarEntry *e = lookupDangiYear(year);
        if (!e || cceLeapMonth(e) == 0)
            *outMonthCode = month;
        else
            monthToMonthCodeWithLeap(month, cceLeapMonth(e), outMonthCode, outHasL);
        break;
    }
    default:
        *outMonthCode = month;
        break;
    }
}
static TIEra tiCalendarEra(CalendarType cal, int isoYear)
{
    if (cal == CAL_GREGORY)
        return isoYear >= 1 ? TI_ERA_CE : TI_ERA_BCE;
    if (cal == CAL_BUDDHIST)
        return TI_ERA_BE;
    if (cal == CAL_COPTIC)
        return TI_ERA_AM;
    if (cal == CAL_ETHIOAA)
        return TI_ERA_AA;
    if (cal == CAL_ETHIOPIC)
        return isoYear >= 1 ? TI_ERA_AM : TI_ERA_AA;
    if (cal == CAL_HEBREW)
        return TI_ERA_AM;
    if (cal == CAL_INDIAN)
        return TI_ERA_SHAKA;
    if (cal == CAL_ISLAMIC_CIVIL || cal == CAL_ISLAMIC_TBLA || cal == CAL_ISLAMIC_UMALQURA)
        return isoYear >= 1 ? TI_ERA_AH : TI_ERA_BH;
    if (cal == CAL_PERSIAN)
        return TI_ERA_AP;
    if (cal == CAL_ROC)
        return isoYear >= 1912 ? TI_ERA_ROC : TI_ERA_BROC;
    if (cal == CAL_JAPANESE) {
        if (isoYear <= 0)
            return TI_ERA_BCE;
        if (isoYear < 1868)
            return TI_ERA_CE;
        if (isoYear < 1912)
            return TI_ERA_MEIJI;
        if (isoYear < 1926)
            return TI_ERA_TAISHO;
        if (isoYear < 1989)
            return TI_ERA_SHOWA;
        if (isoYear < 2019)
            return TI_ERA_HEISEI;
        return TI_ERA_REIWA;
    }
    return TI_ERA_UNKNOWN;
}

int tiCalendarRequiresEra(CalendarType cal)
{
    return tiCalendarEra(cal, 0) != TI_ERA_UNKNOWN;
}
static int tiCalendarEraYear(CalendarType cal, int isoYear)
{
    if (cal == CAL_GREGORY)
        return isoYear >= 1 ? isoYear : 1 - isoYear;
    if (cal == CAL_ETHIOPIC)
        return isoYear >= 1 ? isoYear : isoYear + 5500;
    if (cal == CAL_ISLAMIC_CIVIL || cal == CAL_ISLAMIC_TBLA || cal == CAL_ISLAMIC_UMALQURA)
        return isoYear >= 1 ? isoYear : 1 - isoYear;
    if (cal == CAL_ROC) {
        int calendarYear = isoYear - 1911;
        return calendarYear >= 1 ? calendarYear : 1 - calendarYear;
    }
    if (cal == CAL_BUDDHIST)
        return isoYear + 543;
    if (cal == CAL_JAPANESE) {
        if (isoYear <= 0)
            return 1 - isoYear;
        if (isoYear < 1868)
            return isoYear;
        if (isoYear < 1912)
            return isoYear - 1867;
        if (isoYear < 1926)
            return isoYear - 1911;
        if (isoYear < 1989)
            return isoYear - 1925;
        if (isoYear < 2019)
            return isoYear - 1988;
        return isoYear - 2018;
    }
    /* For single-era calendars, eraYear equals ISO year */
    if (cal == CAL_BUDDHIST || cal == CAL_COPTIC || cal == CAL_ETHIOAA ||
        cal == CAL_HEBREW || cal == CAL_INDIAN ||
        cal == CAL_PERSIAN)
        return isoYear;
    return isoYear;
}
static const char *tiJapaneseEraFromDate(int year, int month, int day)
{
    if (year <= 0)
        return "bce";
    if (year < 1873)
        return "ce";
    if (year < 1912)
        return "meiji";
    if (year == 1912 && (month < 7 || (month == 7 && day < 30)))
        return "meiji";
    if (year < 1926)
        return "taisho";
    if (year == 1926 && (month < 12 || (month == 12 && day < 25)))
        return "taisho";
    if (year < 1989)
        return "showa";
    if (year == 1989 && (month < 1 || (month == 1 && day < 8)))
        return "showa";
    if (year < 2019)
        return "heisei";
    if (year == 2019 && (month < 5 || (month == 5 && day < 1)))
        return "heisei";
    return "reiwa";
}
static int tiJapaneseEraYearFromDate(int year, int month, int day)
{
    const char *era = tiJapaneseEraFromDate(year, month, day);
    if (!strcmp(era, "bce")) return 1 - year;
    if (!strcmp(era, "meiji")) return year - 1867;
    if (!strcmp(era, "taisho")) return year - 1911;
    if (!strcmp(era, "showa")) return year - 1925;
    if (!strcmp(era, "heisei")) return year - 1988;
    if (!strcmp(era, "reiwa")) return year - 2018;
    return year;
}
void tiCalendarEraAndEraYear(CalendarType cal, int isoYear, int isoMonth, int isoDay,
                                                int calendarYear, TIEra *era, int *eraYear)
{
    if (cal == CAL_JAPANESE) {
        *era = tiStringToEra(tiJapaneseEraFromDate(isoYear, isoMonth, isoDay));
        *eraYear = tiJapaneseEraYearFromDate(isoYear, isoMonth, isoDay);
    } else if (cal == CAL_ETHIOPIC) {
        if (calendarYear >= 1) {
            *era = TI_ERA_AM;
            *eraYear = calendarYear;
        } else {
            *era = TI_ERA_AA;
            *eraYear = calendarYear + 5500;
        }
    } else if (cal == CAL_ISLAMIC_CIVIL || cal == CAL_ISLAMIC_TBLA || cal == CAL_ISLAMIC_UMALQURA) {
        *era = calendarYear >= 1 ? TI_ERA_AH : TI_ERA_BH;
        *eraYear = calendarYear >= 1 ? calendarYear : 1 - calendarYear;
    } else {
        *era = tiCalendarEra(cal, isoYear);
        if (*era != TI_ERA_UNKNOWN) {
            if (cal == CAL_GREGORY || cal == CAL_ROC)
                *eraYear = tiCalendarEraYear(cal, isoYear);
            else
                *eraYear = calendarYear;
        } else {
            *eraYear = calendarYear;
        }
    }
}
/* Find the ISO reference date for a PlainMonthDay with the given monthCode and day.
   Returns 0 on success, -1 on failure (with exception already thrown if applicable).
   On success, sets *iso_y, *iso_m, *iso_d.
   overflow_year: user-provided year for overflow validation (0 if not provided). */
int tiCalendarMonthdayIsoReferenceDate(CalendarType cal, int month, int hasL, int day,
                                               int overflowConstrain, int overflowYear,
                                               int *isoY, int *isoM, int *isoDirect)
{
    int referenceIsoYear = 1972;
    int maximumDay = -1;
    int dim;

    /* ISO/Gregorian-based calendars (including Buddhist, ROC, Japanese) always
       use referenceISOYear = 1972. Overflow uses overflow_year if provided,
       otherwise 1972. */
    if (cal == CAL_ISO8601 || cal == CAL_GREGORY || cal == CAL_JAPANESE ||
        cal == CAL_BUDDHIST || cal == CAL_ROC) {
        int y = overflowYear ? overflowYear : 1972;
        if (month > 12) {
            if (!overflowConstrain)
                return -1;
            month = 12;
        }
        dim = plainDateDaysInMonth(y, month);
        if (day > dim) {
            if (!overflowConstrain)
                return -1;
            day = dim;
        } else if (day < 1) {
            return -1;
        }
        *isoY = 1972;
        *isoM = month;
        *isoDirect = day;
        return 0;
    }

    /* For non-ISO calendars, if overflow_year is provided, validate against that year */
    if (overflowYear != 0) {
        int resolvedMonth = tiCalendarMonthCodeToMonth(cal, overflowYear, month, hasL);
        if (resolvedMonth < 0) {
            /* monthCode doesn't exist in the specified year */
            if (!overflowConstrain)
                return -1;
            if (hasL) {
                /* Fall back to non-leap month */
                hasL = 0;
                resolvedMonth = tiCalendarMonthCodeToMonth(cal, overflowYear, month, 0);
            }
            if (resolvedMonth < 0) {
                /* Still doesn't exist, constrain to month 1 */
                month = 1;
                hasL = 0;
                resolvedMonth = tiCalendarMonthCodeToMonth(cal, overflowYear, 1, 0);
                if (resolvedMonth < 0) resolvedMonth = 1;
            }
        }
        dim = tiCalendarDaysInMonth(cal, overflowYear, resolvedMonth);
        if (day > dim) {
            if (!overflowConstrain)
                return -1;
            day = dim;
        } else if (day < 1) {
            return -1;
        }
        /* After overflow, proceed with monthCode-based reference year search */
    } else {
        /* No overflow_year: use maxLengthOfAdjustedMonthCodeInAnyYear logic */
        if (cal == CAL_CHINESE || cal == CAL_DANGI) {
            if (hasL) {
                /* Search for leap month reference year per spec Table 6:
                   1. Latest year in [1900, 1972] with enough days
                   2. Earliest year >= 1973 with enough days
                   3. Latest year < 1900 with enough days */
                int searchYear;
                int leapFound = 0;
                int leapYear = -1;
                int leapMaximumDim = 0;
                int leapMaximumDimYear = 1972;

                /* M01L and M12L are not known to have occurred in the calculable range */
                if (month == 1 || month == 12) {
                    if (!overflowConstrain)
                        return -1;
                    hasL = 0;
                } else if (day >= 30 && (month == 2 || month == 8 || month == 9 || month == 10 || month == 11)) {
                    /* M02L, M08L-M11L are not known to commonly have 30 days */
                    if (!overflowConstrain)
                        return -1;
                    hasL = 0;
                } else {
                    for (searchYear = 1972; searchYear >= 1900; searchYear--) {
                        const ChineseCalendarEntry *e = (cal == CAL_CHINESE) ?
                            lookupChineseYear(searchYear) : lookupDangiYear(searchYear);
                        if (e && cceLeapMonth(e) == month) {
                            int ordinalMonth = month + 1;
                            int monthDays = tiCalendarDaysInMonth(cal, searchYear, ordinalMonth);
                            if (monthDays >= day) {
                                leapFound = 1;
                                leapYear = searchYear;
                                break;
                            }
                            if (monthDays > leapMaximumDim) {
                                leapMaximumDim = monthDays;
                                leapMaximumDimYear = searchYear;
                            }
                        }
                    }
                    if (!leapFound) {
                        for (searchYear = 1973; ; searchYear++) {
                            const ChineseCalendarEntry *e = (cal == CAL_CHINESE) ?
                                lookupChineseYear(searchYear) : lookupDangiYear(searchYear);
                            if (!e)
                                break;
                            if (cceLeapMonth(e) == month) {
                                int ordinalMonth = month + 1;
                                int monthDays = tiCalendarDaysInMonth(cal, searchYear, ordinalMonth);
                                if (monthDays >= day) {
                                    leapFound = 1;
                                    leapYear = searchYear;
                                    break;
                                }
                                if (monthDays > leapMaximumDim) {
                                    leapMaximumDim = monthDays;
                                    leapMaximumDimYear = searchYear;
                                }
                            }
                        }
                    }
                    if (!leapFound) {
                        for (searchYear = 1899; searchYear >= 1800; searchYear--) {
                            const ChineseCalendarEntry *e = (cal == CAL_CHINESE) ?
                                lookupChineseYear(searchYear) : lookupDangiYear(searchYear);
                            if (e && cceLeapMonth(e) == month) {
                                int ordinalMonth = month + 1;
                                int monthDays = tiCalendarDaysInMonth(cal, searchYear, ordinalMonth);
                                if (monthDays >= day) {
                                    leapFound = 1;
                                    leapYear = searchYear;
                                    break;
                                }
                                if (monthDays > leapMaximumDim) {
                                    leapMaximumDim = monthDays;
                                    leapMaximumDimYear = searchYear;
                                }
                            }
                        }
                    }
                    if (leapFound) {
                        int ordinalMonth = month + 1;
                        if (tiCalendarDateToIso(cal, leapYear, ordinalMonth, day, isoY, isoM, isoDirect) < 0)
                            return -1;
                        return 0;
                    } else if (leapMaximumDim >= 30 && overflowConstrain) {
                        int ordinalMonth = month + 1;
                        if (tiCalendarDateToIso(cal, leapMaximumDimYear, ordinalMonth, leapMaximumDim, isoY, isoM, isoDirect) < 0)
                            return -1;
                        return 0;
                    } else if (leapMaximumDim > 0 && overflowConstrain) {
                        hasL = 0;
                    } else {
                        if (!overflowConstrain)
                            return -1;
                        hasL = 0;
                    }
                }
            }
            maximumDay = 30;
        } else if (cal == CAL_HEBREW) {
            if (hasL) {
                maximumDay = (month == 5) ? 30 : -1;
            } else {
                switch (month) {
                case 1: case 2: case 3: case 5: case 7: case 9: case 11: maximumDay = 30; break;
                case 4: case 6: case 8: case 10: case 12: maximumDay = 29; break;
                default: maximumDay = -1; break;
                }
            }
        } else if (cal == CAL_ISLAMIC_CIVIL || cal == CAL_ISLAMIC_TBLA) {
            if (hasL) {
                maximumDay = -1;
            } else {
                maximumDay = (month == 12) ? 30 : ((month % 2 == 1) ? 30 : 29);
            }
        } else if (cal == CAL_ISLAMIC_UMALQURA) {
            if (hasL) maximumDay = -1;
            else maximumDay = 30;
        } else if (cal == CAL_PERSIAN) {
            if (hasL) maximumDay = -1;
            else maximumDay = (month <= 6) ? 31 : 30;
        } else if (cal == CAL_INDIAN) {
            if (hasL) maximumDay = -1;
            else maximumDay = (month >= 1 && month <= 6) ? 31 : 30;
        } else if (cal == CAL_COPTIC || cal == CAL_ETHIOPIC || cal == CAL_ETHIOAA) {
            if (hasL) maximumDay = -1;
            else maximumDay = (month == 13) ? 6 : 30;
        }
        if (maximumDay < 0) {
            if (!overflowConstrain)
                return -1;
            month = 1;
            hasL = 0;
            maximumDay = 30;
        }
        if (day > maximumDay) {
            if (!overflowConstrain)
                return -1;
            day = maximumDay;
        }
        if (day < 1)
            return -1;
    }

    /* Determine reference ISO year based on calendar */
    if (cal == CAL_HEBREW) {
        if (month == 5 && hasL)
            referenceIsoYear = 1970;
        else if ((month == 2 || month == 3) && day == 30)
            referenceIsoYear = 1971;
    } else if ((cal == CAL_ISLAMIC_CIVIL || cal == CAL_ISLAMIC_TBLA) && month == 12 && day == 30) {
        referenceIsoYear = 1971;
    }

    {
        int calendarY, calendarM, calendarDirect;
        int calendarMc, calendarHasL;
        int calendarYear;
        int testY, testM, testDirect;
        int runtimeY, runtimeM, runtimeDirect;
        int runtimeMc, runtimeHasL;

        /* Convert ISO (ref_iso_year, 12, 31) to calendar */
        tiIsoToCalendarDate(cal, referenceIsoYear, 12, 31, &calendarY, &calendarM, &calendarDirect);
        tiCalendarMonthToMonthCode(cal, calendarY, calendarM, &calendarMc, &calendarHasL);

        /* Determine calendarYear based on monthCode comparison */
        if (calendarMc > month || (calendarMc == month && calendarHasL > hasL) ||
            (calendarMc == month && calendarHasL == hasL && calendarDirect >= day)) {
            calendarYear = calendarY;
        } else {
            calendarYear = calendarY - 1;
        }

        /* Search backwards from calendar_year until a valid reference year is found */
        {
            int ty;
            for (ty = calendarYear; ty >= calendarYear - 5000 && ty >= 1; ty--) {
                int tm = tiCalendarMonthCodeToMonth(cal, ty, month, hasL);
                if (tm < 0)
                    continue;
                if (tiCalendarDateToIso(cal, ty, tm, day, &testY, &testM, &testDirect) < 0)
                    continue;
                tiIsoToCalendarDate(cal, testY, testM, testDirect, &runtimeY, &runtimeM, &runtimeDirect);
                tiCalendarMonthToMonthCode(cal, runtimeY, runtimeM, &runtimeMc, &runtimeHasL);
                if (runtimeMc == month && runtimeHasL == hasL && runtimeDirect == day) {
                    *isoY = testY;
                    *isoM = testM;
                    *isoDirect = testDirect;
                    return 0;
                }
            }
        }
    }

    return -1;
}

static const CString eraStrings[] = {
    CString(), CSTR("ce"), CSTR("bce"), CSTR("be"), CSTR("am"), CSTR("aa"), CSTR("shaka"),
    CSTR("ap"), CSTR("ah"), CSTR("bh"), CSTR("roc"), CSTR("broc"), CSTR("meiji"),
    CSTR("taisho"), CSTR("showa"), CSTR("heisei"), CSTR("reiwa")
};

TIEra tiStringToEra(const char *era)
{
    int i;
    for (i = TI_ERA_CE; i <= TI_ERA_REIWA; i++) {
        if (eraStrings[i].EqualsNul(era))
            return (TIEra)i;
    }
    if (!strcmp(era, "ad"))
        return TI_ERA_CE;
    if (!strcmp(era, "bc"))
        return TI_ERA_BCE;
    return TI_ERA_UNKNOWN;
}

/* the era names are built from string literals, so .p is nul-terminated */
const char *tiEraToString(TIEra era)
{
    if (era >= TI_ERA_CE && era <= TI_ERA_REIWA)
        return eraStrings[era].p;
    return NULL;
}

CString tiEraName(TIEra era)
{
    if (era >= TI_ERA_CE && era <= TI_ERA_REIWA)
        return eraStrings[era];
    return CString();
}
int tiCalendarValidateMonthCode(CalendarType cal, int monthFromCode, int hasL)
{
    int maximumNumeric;
    switch (cal) {
    case CAL_COPTIC:
    case CAL_ETHIOAA:
    case CAL_ETHIOPIC:
        maximumNumeric = 13;
        break;
    default:
        maximumNumeric = 12;
        break;
    }
    if (monthFromCode < 1 || monthFromCode > maximumNumeric)
        return 0;
    if (!hasL)
        return 1;
    /* Leap month codes: only certain calendars support them */
    if (cal == CAL_CHINESE || cal == CAL_DANGI) {
        /* Chinese/Dangi support M01L-M12L */
        return monthFromCode >= 1 && monthFromCode <= 12;
    }
    if (cal == CAL_HEBREW) {
        /* Hebrew only supports M05L (Adar I in leap years) */
        return monthFromCode == 5;
    }
    /* No other calendars support leap month codes */
    return 0;
}
int tiCalendarEraToIsoYear(CalendarType cal, TIEra era, int eraYear, int *isoYear)
{
    if (cal == CAL_GREGORY) {
        if (era == TI_ERA_CE) {
            *isoYear = eraYear;
            return 0;
        } else if (era == TI_ERA_BCE) {
            *isoYear = 1 - eraYear;
            return 0;
        }
        return -1;
    }
    if (cal == CAL_JAPANESE) {
        if (era == TI_ERA_CE) {
            *isoYear = eraYear;
            return 0;
        } else if (era == TI_ERA_BCE) {
            *isoYear = 1 - eraYear;
            return 0;
        } else if (era == TI_ERA_MEIJI) {
            *isoYear = 1867 + eraYear;
            return 0;
        } else if (era == TI_ERA_TAISHO) {
            *isoYear = 1911 + eraYear;
            return 0;
        } else if (era == TI_ERA_SHOWA) {
            *isoYear = 1925 + eraYear;
            return 0;
        } else if (era == TI_ERA_HEISEI) {
            *isoYear = 1988 + eraYear;
            return 0;
        } else if (era == TI_ERA_REIWA) {
            *isoYear = 2018 + eraYear;
            return 0;
        }
        return -1;
    }
    if (cal == CAL_ISLAMIC_CIVIL || cal == CAL_ISLAMIC_TBLA || cal == CAL_ISLAMIC_UMALQURA) {
        if (era == TI_ERA_AH) {
            *isoYear = eraYear;
            return 0;
        } else if (era == TI_ERA_BH) {
            *isoYear = 1 - eraYear;
            return 0;
        }
        return -1;
    }
    if (cal == CAL_ROC) {
        if (era == TI_ERA_ROC) {
            *isoYear = eraYear + 1911;
            return 0;
        } else if (era == TI_ERA_BROC) {
            *isoYear = 1912 - eraYear;
            return 0;
        }
        return -1;
    }
    if (cal == CAL_ETHIOPIC) {
        if (era == TI_ERA_AM) {
            *isoYear = eraYear;
            return 0;
        } else if (era == TI_ERA_AA) {
            *isoYear = eraYear - 5500;
            return 0;
        }
        return -1;
    }
    /* Single-era calendars */
    if (cal == CAL_BUDDHIST && era == TI_ERA_BE) {
        *isoYear = eraYear - 543;
        return 0;
    } else if (cal == CAL_COPTIC && era == TI_ERA_AM) {
        *isoYear = eraYear;
        return 0;
    } else if (cal == CAL_ETHIOAA && era == TI_ERA_AA) {
        *isoYear = eraYear;
        return 0;
    } else if (cal == CAL_HEBREW && era == TI_ERA_AM) {
        *isoYear = eraYear;
        return 0;
    } else if (cal == CAL_INDIAN && era == TI_ERA_SHAKA) {
        *isoYear = eraYear;
        return 0;
    } else if (cal == CAL_PERSIAN && era == TI_ERA_AP) {
        *isoYear = eraYear;
        return 0;
    }
    return -1;
}
int tiCalendarEraToCalendarYear(CalendarType cal, TIEra era, int eraYear, int *calendarYear)
{
    if (cal == CAL_GREGORY) {
        if (era == TI_ERA_CE) { *calendarYear = eraYear; return 0; }
        if (era == TI_ERA_BCE) { *calendarYear = 1 - eraYear; return 0; }
        return -1;
    }
    if (cal == CAL_JAPANESE) {
        if (era == TI_ERA_CE) { *calendarYear = eraYear; return 0; }
        if (era == TI_ERA_BCE) { *calendarYear = 1 - eraYear; return 0; }
        if (era == TI_ERA_MEIJI) { *calendarYear = 1867 + eraYear; return 0; }
        if (era == TI_ERA_TAISHO) { *calendarYear = 1911 + eraYear; return 0; }
        if (era == TI_ERA_SHOWA) { *calendarYear = 1925 + eraYear; return 0; }
        if (era == TI_ERA_HEISEI) { *calendarYear = 1988 + eraYear; return 0; }
        if (era == TI_ERA_REIWA) { *calendarYear = 2018 + eraYear; return 0; }
        return -1;
    }
    if (cal == CAL_ISLAMIC_CIVIL || cal == CAL_ISLAMIC_TBLA || cal == CAL_ISLAMIC_UMALQURA) {
        if (era == TI_ERA_AH) { *calendarYear = eraYear; return 0; }
        if (era == TI_ERA_BH) { *calendarYear = 1 - eraYear; return 0; }
        return -1;
    }
    if (cal == CAL_ROC) {
        if (era == TI_ERA_ROC) { *calendarYear = eraYear; return 0; }
        if (era == TI_ERA_BROC) { *calendarYear = 1 - eraYear; return 0; }
        return -1;
    }
    if (cal == CAL_ETHIOPIC) {
        if (era == TI_ERA_AM) { *calendarYear = eraYear; return 0; }
        if (era == TI_ERA_AA) { *calendarYear = eraYear - 5500; return 0; }
        return -1;
    }
    /* Single-era calendars: eraYear is the calendar year */
    if ((cal == CAL_BUDDHIST && era == TI_ERA_BE) ||
        (cal == CAL_COPTIC && era == TI_ERA_AM) ||
        (cal == CAL_ETHIOAA && era == TI_ERA_AA) ||
        (cal == CAL_HEBREW && era == TI_ERA_AM) ||
        (cal == CAL_INDIAN && era == TI_ERA_SHAKA) ||
        (cal == CAL_PERSIAN && era == TI_ERA_AP)) {
        *calendarYear = eraYear;
        return 0;
    }
    return -1;
}
void plainDateTimeBalanceMonthCalendar(int *year, int *month, CalendarType cal)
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
}
void plainDateTimeBalanceDateCalendar(int *year, int *month, int *day, CalendarType cal)
{
    int dim;
    plainDateTimeBalanceMonthCalendar(year, month, cal);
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
}
