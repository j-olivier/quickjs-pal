/*
 * QuickJS Intl internal definitions
 */

#ifndef QUICKJS_INTL_PRIVATE_H
#define QUICKJS_INTL_PRIVATE_H

#include "quickjs.h"
#include "util/cutils.h"

JSValue js_canonicalizeLocaleList(JSContext *context, JSValueConst locales);
int js_canonicalizeLocaleList_c(JSContext *context, JSValueConst locales,
                                 char ***plocales, int *pcount);
void js_canonicalizeLocaleList_free_c(JSContext *context, char **locales, int count);
int js_canonicalizeLocaleList_first(JSContext *context, JSValueConst locales, char **plocale);
int jsAddLocale(JSContext *context, JSValue intlObject);
JSValue jsLocaleGetLocaleString(JSContext *context, JSValueConst value);
extern JSClassID jsNumberformatClassId;
JSValue jsNumberformatConstructor(JSContext *context, JSValueConst functionObject,
                                     JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues, int flags);
JSValue jsNumberformatFormatNumber(JSContext *context, double d, int argumentCount, JSValueConst *argumentValues);
JSValue js_intl_number_toLocaleString(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues);
JSValue js_intl_bigint_toLocaleString(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues);
int jsAddNumberformat(JSContext *context, JSValue intlObject);


int jsAddCollator(JSContext *context, JSValue intlObject);
int jsAddDatetimeformat(JSContext *context, JSValue intlObject);
int jsAddPluralrules(JSContext *context, JSValue intlObject);
int jsAddListformat(JSContext *context, JSValue intlObject);
int jsAddRelativetimeformat(JSContext *context, JSValue intlObject);
int jsAddDisplaynames(JSContext *context, JSValue intlObject);
int jsAddSegmenter(JSContext *context, JSValue intlObject);
int jsAddDurationformat(JSContext *context, JSValue intlObject);

/* Read a string option. Returns index in valid_values[], or -1 on error.
   If property is undefined, returns default_index. */
int jsIntlGetStringOption(JSContext *context, JSValueConst options, CString property,
                               const CString *validValues, int num_values, int defaultIndex);

/* Read a numeric option. Returns 1 if present and valid, 0 if undefined, -1 on error.
   Value is stored in *pval. Throws RangeError if out of range or NaN. */
int jsIntlGetNumberOption(JSContext *context, JSValueConst options, CString property,
                               int *pval, int valueMinimum, int valueMaximum);

JSValue jsIntlGetOptionsObject(JSContext *context, JSValueConst options);
JSValue js_intl_supportedLocalesOf(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues);
int jsIntlOptionsHasDateFields(JSContext *context, JSValueConst options);
int jsIntlOptionsHasTimeFields(JSContext *context, JSValueConst options);


char *jsIntlStripUnicodeExtensions(JSContext *context, const char *locale);
char *jsIntlLocaleGetNumberingSystem(JSContext *context, const char *locale);
char *jsIntlLocaleGetUnicodeKey(JSContext *context, const char *locale, const char *key);
const char *jsIntlFindUExtension(const char *locale);
int jsIntlLocaleHasKey(const char *locale, const char *key);
BOOL jsIntlCollationIsSupported(const char *collation, const char *locale);

extern const CString intlAllNumberingSystems[];
extern const int intlAllNumberingSystemsCount;

enum {
    NS_UNKNOWN = -1,
    NS_ADLM = 0,
    NS_AHOM,
    NS_ARAB,
    NS_ARABEXT,
    NS_ARMN,
    NS_ARMNLOW,
    NS_BALI,
    NS_BENG,
    NS_BHKS,
    NS_BRAH,
    NS_CAKM,
    NS_CHAM,
    NS_CYRL,
    NS_DEVA,
    NS_DIAK,
    NS_ETHI,
    NS_FINANCE,
    NS_FULLWIDE,
    NS_GARA,
    NS_GEOR,
    NS_GONG,
    NS_GONM,
    NS_GREK,
    NS_GREKLOW,
    NS_GUJR,
    NS_GUKH,
    NS_GURU,
    NS_HANIDAYS,
    NS_HANIDEC,
    NS_HANS,
    NS_HANSFIN,
    NS_HANT,
    NS_HANTFIN,
    NS_HEBR,
    NS_HMNG,
    NS_HMNP,
    NS_JAVA,
    NS_JPAN,
    NS_JPANFIN,
    NS_JPANYEAR,
    NS_KALI,
    NS_KAWI,
    NS_KHMR,
    NS_KNDA,
    NS_KRAI,
    NS_LANA,
    NS_LANATHAM,
    NS_LAOO,
    NS_LATN,
    NS_LEPC,
    NS_LIMB,
    NS_MATHBOLD,
    NS_MATHDBL,
    NS_MATHMONO,
    NS_MATHSANB,
    NS_MATHSANS,
    NS_MLYM,
    NS_MODI,
    NS_MONG,
    NS_MROO,
    NS_MTEI,
    NS_MYMR,
    NS_MYMREPKA,
    NS_MYMRPAO,
    NS_MYMRSHAN,
    NS_MYMRTLNG,
    NS_NAGM,
    NS_NATIVE,
    NS_NEWA,
    NS_NKOO,
    NS_OLCK,
    NS_ONAO,
    NS_ORYA,
    NS_OSMA,
    NS_OUTLINED,
    NS_ROHG,
    NS_ROMAN,
    NS_ROMANLOW,
    NS_SAUR,
    NS_SEGMENT,
    NS_SHRD,
    NS_SIND,
    NS_SINH,
    NS_SORA,
    NS_SUND,
    NS_SUNU,
    NS_TAKR,
    NS_TALU,
    NS_TAML,
    NS_TAMLDEC,
    NS_TELU,
    NS_THAI,
    NS_TIBT,
    NS_TIRH,
    NS_TNSA,
    NS_TOLS,
    NS_TRADITIO,
    NS_VAII,
    NS_WARA,
    NS_WCHO,
    NS_COUNT
};

int jsIntlStringToNumberingSystem(const char *str);
CString jsIntlNumberingSystemToString(int ns);
uint32_t numberFormatGetDigit(int ns, int d);
void numberFormatPutDigit(DynBuf *db, int ns, int d);


extern const CString intlSupportedCollations[];
extern const int intlSupportedCollationsCount;
extern const CString sanctionedSimpleUnits[];
extern const int sanctionedSimpleUnitsCount;

enum {
    PLURAL_ZERO = 0,
    PLURAL_ONE,
    PLURAL_TWO,
    PLURAL_FEW,
    PLURAL_MANY,
    PLURAL_OTHER,
    PLURAL_COUNT
};
extern const CString pluralCategoryNames[PLURAL_COUNT];
char *jsIntlExtractLocale(JSContext *context, int argumentCount, JSValueConst *argumentValues);
void jsIntlDynamicBufferInitialize(JSContext *context, DynBuf *s);
JSValue jsIntlNewConstructor(JSContext *context, JSValue intlObject,
                                 int intlIndex,
                                 JSClassID class_id,
                                 CString name,
                                 JSCFunction *func, int length,
                                 JSCFunctionEnum cproto, int magic,
                                 const JSCFunctionListEntry *staticFunctions, int nStatic,
                                 const JSCFunctionListEntry *prototypeFunctions, int nPrototype);
int isWellformedLanguageTag(const char *tag);
char *canonicalizeLocale(JSContext *context, const char *locale);

enum {
    INTL_LOCALEMATCHER_LOOKUP = 0,
    INTL_LOCALEMATCHER_BESTFIT = 1,
};
extern const CString intl_localeMatcher_names[2];

/* Locale data structures */
typedef struct {
    unsigned decimalIndex : 2;
    unsigned groupIndex : 3;
    unsigned plusSign_idx : 3;
    unsigned minusSign_idx : 3;
    unsigned percentSign_idx : 2;
    unsigned infinityIndex : 1;
    unsigned nanIndex : 5;
} NumberSymbols;

typedef struct {
    unsigned decPosition : 6;
    unsigned decNegative : 6;
    unsigned currentPosition : 6;
    unsigned currentNegative : 6;
    unsigned accPosition : 6;
    unsigned accNegative : 6;
    unsigned pctPosition : 6;
    unsigned pctNegative : 6;
} NumberPatterns;

typedef struct {
    int scaleExp; /* e.g. 3 for 10^3, 6 for 10^6, 4 for 10^4 */
    const char *shortPattern;
    const char *longPattern;
} CompactDecimalPattern;

typedef struct {
    const char *locale;
    const CompactDecimalPattern *compactPatterns;
    NumberSymbols symbols;
    NumberPatterns patterns;
    uint16_t monthLongIndex;
    uint16_t monthShortIndex;
    uint16_t monthNarrowIndex;
    uint16_t weekdayLongIndex;
    uint16_t weekdayShortIndex;
    uint16_t weekdayNarrowIndex;
    uint16_t eraIndex;
    uint16_t ampmIndex;
    uint16_t dayperiodIndex;
    uint16_t dayperiodNarrowIndex;
    uint16_t datePatternShort_idx;
    uint16_t datePatternMedium_idx;
    uint16_t datePatternLong_idx;
    uint16_t datePatternFull_idx;
    uint8_t timePatternShort_idx;
    uint8_t timePatternMedium_idx;
    uint8_t timePatternLong_idx;
    uint8_t timePatternFull_idx;
    uint8_t combinedPatternShort_idx;
    uint8_t combinedPatternMedium_idx;
    uint8_t combinedPatternLong_idx;
    uint8_t combinedPatternFull_idx;
    unsigned numCompactPatterns : 4;
    unsigned groupSize1 : 2;
    unsigned groupSize2 : 2;
    unsigned currencyOffset : 16;
    unsigned numberCurrencies : 8;
} LocaleData;

extern const LocaleData localeDataTable[];
extern const int localeDataCount;
extern const char *currencyCodeTable[];
extern const char *currencySymbolTable[];
extern const uint8_t localeCurrencyData[];

extern const char *decimalTable[];
extern const char *groupTable[];
extern const char *plusSign_tab[];
extern const char *minusSign_tab[];
extern const char *percentSign_tab[];
extern const char *infinityTable[];
extern const char *nanTable[];
extern const char *patternTable[];

extern const char *monthLongTable[];
extern const char *monthShortTable[];
extern const char *monthNarrowTable[];
extern const char *weekdayLongTable[];
extern const char *weekdayShortTable[];
extern const char *weekdayNarrowTable[];
extern const char *eraTable[];
extern const char *ampmTable[];
extern const char *dayperiodTable[];
extern const char *dayperiodNarrowTable[];
extern const char *datePatternTable[];
extern const char *timePatternTable[];
extern const char *combinedPatternTable[];

#define NS_DECIMAL(ns) decimalTable[(ns).decimalIndex]
#define NS_GROUP(ns) groupTable[(ns).groupIndex]
#define NS_PLUS(ns) plusSign_tab[(ns).plusSign_idx]
#define NS_MINUS(ns) minusSign_tab[(ns).minusSign_idx]
#define NS_PERCENT(ns) percentSign_tab[(ns).percentSign_idx]
#define NS_INFINITY(ns) infinityTable[(ns).infinityIndex]
#define NS_NAN(ns) nanTable[(ns).nanIndex]

#define NP_DEC_POS(np) patternTable[(np).decPosition]
#define NP_DEC_NEG(np) patternTable[(np).decNegative]
#define NP_CUR_POS(np) patternTable[(np).currentPosition]
#define NP_CUR_NEG(np) patternTable[(np).currentNegative]
#define NP_ACC_POS(np) patternTable[(np).accPosition]
#define NP_ACC_NEG(np) patternTable[(np).accNegative]
#define NP_PCT_POS(np) patternTable[(np).pctPosition]
#define NP_PCT_NEG(np) patternTable[(np).pctNegative]

static inline const char *strpoolGet(const char *pool, int n) {
    const char *p = pool;
    while (n-- > 0) {
        while (*p) p++;
        p++;
    }
    return p;
}

#define LD_MONTH_LONG(ld, i) strpoolGet(monthLongTable[(ld)->monthLongIndex], (i))
#define LD_MONTH_SHORT(ld, i) strpoolGet(monthShortTable[(ld)->monthShortIndex], (i))
#define LD_MONTH_NARROW(ld, i) strpoolGet(monthNarrowTable[(ld)->monthNarrowIndex], (i))
#define LD_WEEKDAY_LONG(ld, i) strpoolGet(weekdayLongTable[(ld)->weekdayLongIndex], (i))
#define LD_WEEKDAY_SHORT(ld, i) strpoolGet(weekdayShortTable[(ld)->weekdayShortIndex], (i))
#define LD_WEEKDAY_NARROW(ld, i) strpoolGet(weekdayNarrowTable[(ld)->weekdayNarrowIndex], (i))
#define LD_ERA(ld, style, era) strpoolGet(eraTable[(ld)->eraIndex], (style) * 2 + (era))
#define LD_AMPM(ld, i) strpoolGet(ampmTable[(ld)->ampmIndex], (i))
#define LD_DAYPERIOD(ld, i) strpoolGet(dayperiodTable[(ld)->dayperiodIndex], (i))
#define LD_DAYPERIOD_NARROW(ld, i) strpoolGet(dayperiodNarrowTable[(ld)->dayperiodNarrowIndex], (i))

const LocaleData *jsIntlFindLocaleData(const char *locale);

/* UTS 35 supplemental data (see gen-locale-data.js) */

typedef struct {
    const char *key;   /* locale or region subtag */
    const char *value; /* space separated list, most preferred first */
} IntlPrefData;

extern const char *const likelySubtagsTable[]; /* "key\000value" entries, sorted */
extern const int likelySubtagsCount;
extern const IntlPrefData calendarPrefTable[];
extern const int calendarPrefCount;
extern const IntlPrefData timeDataTable[];
extern const int timeDataCount;

typedef struct {
    const char *region;
    uint8_t firstDay;     /* ISO 8601 day of week, 1 (Monday) .. 7 (Sunday) */
    uint8_t weekendStart;
    uint8_t weekendEnd;
} IntlWeekData;

extern const IntlWeekData weekDataTable[];
extern const int weekDataCount;

typedef struct {
    const char *script;
    uint8_t dir; /* 0 = left-to-right, 1 = right-to-left */
} IntlScriptDir;

extern const IntlScriptDir scriptDirectoryTable[];
extern const int scriptDirectoryCount;
int jsIntlGetCurrencyDigits(const char *currency);
const char *jsIntlGetCurrencySymbol(const char *currency, const char *locale);

/* DisplayNames data */
typedef struct {
    const char *locale;
    const char *languages;
    const char *regions;
    const char *regionsShort;
    const char *scripts;
    const char *calendars;
    const char *dateTimeFields;
    const char *currencies;
} DisplayNamesData;

extern const DisplayNamesData displayNamesData[];
extern const int displayNamesCount;
const char *jsIntlFindDisplayName(const char *pool, const char *code);

extern const char *intlSupportedCurrencies[];
extern const int intlSupportedCurrenciesCount;

#endif /* QUICKJS_INTL_PRIVATE_H */
