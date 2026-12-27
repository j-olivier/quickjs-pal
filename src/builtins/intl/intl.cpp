/*
 * QuickJS Intl implementation (ECMA-402)
 */

#include <string.h>
#include <ctype.h>
#include <stdlib.h>
#include <math.h>

#include "internal.h"
#include "util/cutils.h"
#include "intl_private.h"
#include "../temporal/calendar.h"
#include "../temporal/timezone.h"

const CString intl_localeMatcher_names[] = {CSTR("lookup"), CSTR("best fit")};

JSValue js_canonicalizeLocaleList(JSContext *context, JSValueConst locales);
static void jsIntlSetLocaleCallbacks(JSContext *context);

/* --------------------------------------------------------------------- */
/* Shared option helpers                                                 */
/* --------------------------------------------------------------------- */

JSValue jsIntlGetOptionsObject(JSContext *context, JSValueConst options)
{
    if (JS_IsUndefined(options))
        return context->NewObjectProto(JS_NULL);
    if (!JS_IsObject(options))
        return context->ThrowTypeError("options must be an object");
    return context->DupValue(options);
}

int jsIntlGetStringOption(JSContext *context, JSValueConst options, CString property,
                               const CString *validValues, int num_values, int defaultIndex)
{
    JSValue value = context->GetPropertyStr(options, property);
    size_t slen;
    const char *str;
    int i;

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

int jsIntlGetNumberOption(JSContext *context, JSValueConst options, CString property,
                               int *pval, int valueMinimum, int valueMaximum)
{
    JSValue value = context->GetPropertyStr(options, property);
    double d;
    int returnValue;

    if (JS_IsException(value))
        return -1;
    if (JS_IsUndefined(value)) {
        context->FreeValue(value);
        return 0;
    }

    returnValue = context->ToFloat64(&d, value);
    context->FreeValue(value);
    if (returnValue < 0)
        return -1;

    if (isnan(d) || isinf(d) || d < valueMinimum || d > valueMaximum) {
        context->ThrowRangeError("%.*s out of range", (int)property.length, property.p);
        return -1;
    }
    *pval = (int)d;
    return 1;
}

/* --------------------------------------------------------------------- */
/* Shared supportedLocalesOf helper                                      */
/* --------------------------------------------------------------------- */

/* Strip Unicode extensions (-u-...) from locale string */
char *jsIntlStripUnicodeExtensions(JSContext *context, const char *locale)
{
    const char *p = strstr(locale, "-u-");
    if (!p) {
        /* also check uppercase, though unlikely */
        p = strstr(locale, "-U-");
    }
    if (p) {
        size_t length = (size_t)(p - locale);
        char *result = (char*)jsMalloc(context, length + 1);
        if (result) {
            memcpy(result, locale, length);
            result[length] = '\0';
        }
        return result;
    }
    return context->Strdup(CString::FromNul(locale, CSTRING_MAX_LEN));
}

/* Extract locale from Intl constructor first argument.
   Uses CanonicalizeLocaleList then returns the first locale with
   Unicode extensions stripped, or "en-US" if list is empty.
   Returns a newly allocated string, or NULL on error/exception.
   Caller must js_free the result. */
const CString intlAllNumberingSystems[] = {
    CSTR("adlm"), CSTR("ahom"), CSTR("arab"), CSTR("arabext"), CSTR("armn"), CSTR("armnlow"), CSTR("bali"), CSTR("beng"), CSTR("bhks"),
    CSTR("brah"), CSTR("cakm"), CSTR("cham"), CSTR("cyrl"), CSTR("deva"), CSTR("diak"), CSTR("ethi"), CSTR("finance"), CSTR("fullwide"),
    CSTR("gara"), CSTR("geor"), CSTR("gong"), CSTR("gonm"), CSTR("grek"), CSTR("greklow"), CSTR("gujr"), CSTR("gukh"), CSTR("guru"),
    CSTR("hanidays"), CSTR("hanidec"), CSTR("hans"), CSTR("hansfin"), CSTR("hant"), CSTR("hantfin"), CSTR("hebr"), CSTR("hmng"),
    CSTR("hmnp"), CSTR("java"), CSTR("jpan"), CSTR("jpanfin"), CSTR("jpanyear"), CSTR("kali"), CSTR("kawi"), CSTR("khmr"), CSTR("knda"),
    CSTR("krai"), CSTR("lana"), CSTR("lanatham"), CSTR("laoo"), CSTR("latn"), CSTR("lepc"), CSTR("limb"), CSTR("mathbold"), CSTR("mathdbl"),
    CSTR("mathmono"), CSTR("mathsanb"), CSTR("mathsans"), CSTR("mlym"), CSTR("modi"), CSTR("mong"), CSTR("mroo"), CSTR("mtei"),
    CSTR("mymr"), CSTR("mymrepka"), CSTR("mymrpao"), CSTR("mymrshan"), CSTR("mymrtlng"), CSTR("nagm"), CSTR("native"), CSTR("newa"),
    CSTR("nkoo"), CSTR("olck"), CSTR("onao"), CSTR("orya"), CSTR("osma"), CSTR("outlined"), CSTR("rohg"), CSTR("roman"), CSTR("romanlow"),
    CSTR("saur"), CSTR("segment"), CSTR("shrd"), CSTR("sind"), CSTR("sinh"), CSTR("sora"), CSTR("sund"), CSTR("sunu"), CSTR("takr"),
    CSTR("talu"), CSTR("taml"), CSTR("tamldec"), CSTR("telu"), CSTR("thai"), CSTR("tibt"), CSTR("tirh"), CSTR("tnsa"), CSTR("tols"),
    CSTR("traditio"), CSTR("vaii"), CSTR("wara"), CSTR("wcho")
};
const int intlAllNumberingSystemsCount = countof(intlAllNumberingSystems);

const CString intlSupportedCollations[] = {
    CSTR("emoji"), CSTR("eor"), CSTR("phonebk")
};
const int intlSupportedCollationsCount = countof(intlSupportedCollations);

/* compare a nul-terminated key with a CString table element */
static int compareNulCstring(const void *key, const void *elt)
{
    const char *s = (const char *)key;
    const CString *e = (const CString *)elt;
    int r = strncmp(s, e->p, e->length);
    if (r != 0)
        return r;
    return (unsigned char)s[e->length];
}

static int compareSubtagStrings(const void *a, const void *b)
{
    return strcmp(*(const char **)a, *(const char **)b);
}

static int isValidNumberingSystem(const char *name)
{
    if (!strcmp(name, "native") || !strcmp(name, "traditio") || !strcmp(name, "finance"))
        return 0;
    return bsearch(name, intlAllNumberingSystems,
                   (size_t)intlAllNumberingSystemsCount, sizeof(CString),
                   compareNulCstring) != NULL;
}

int jsIntlStringToNumberingSystem(const char *str)
{
    const CString *p;
    if (!str)
        return NS_UNKNOWN;
    p = (const CString *)bsearch(str, intlAllNumberingSystems,
                (size_t)intlAllNumberingSystemsCount, sizeof(CString),
                compareNulCstring);
    if (p)
        return (int)(p - intlAllNumberingSystems);
    return NS_UNKNOWN;
}

CString jsIntlNumberingSystemToString(int ns)
{
    if (ns >= 0 && ns < intlAllNumberingSystemsCount)
        return intlAllNumberingSystems[ns];
    return CString();
}

/* Extract a Unicode extension keyword value from a canonicalized locale string.
   key must be exactly 2 characters. Returns a newly allocated string, or NULL.
   For 'nu', validates against known numbering systems. */
const char *jsIntlFindUExtension(const char *locale)
{
    const char *u = strstr(locale, "-u-");
    const char *x = strstr(locale, "-x-");
    if (u && x && u > x)
        return NULL;
    return u;
}

int jsIntlLocaleHasKey(const char *locale, const char *key)
{
    const char *u = jsIntlFindUExtension(locale);
    if (!u)
        return 0;
    u += 3;
    while (*u) {
        const char *next = u;
        while (*next && *next != '-')
            next++;
        int length = (int)(next - u);
        if (length == 2 && u[0] == key[0] && u[1] == key[1])
            return 1;
        if (*next == '-')
            next++;
        u = next;
    }
    return 0;
}

char *jsIntlLocaleGetUnicodeKey(JSContext *context, const char *locale, const char *key)
{
    const char *uExtension = jsIntlFindUExtension(locale);
    if (!uExtension)
        return NULL;
    uExtension += 3;
    while (*uExtension) {
        const char *next = uExtension;
        while (*next && *next != '-')
            next++;
        int key_len = (int)(next - uExtension);
        if (key_len == 2 && uExtension[0] == key[0] && uExtension[1] == key[1]) {
            const char *value = next;
            if (*value == '-')
                value++;
            const char *valueEnd = value;
            /* read all subtags until end, singleton, or another key */
            while (*valueEnd) {
                const char *subtractEnd = valueEnd;
                while (*subtractEnd && *subtractEnd != '-')
                    subtractEnd++;
                int subtractLength = (int)(subtractEnd - valueEnd);
                /* singleton (1 char) ends this extension block */
                if (subtractLength == 1)
                    break;
                /* another key (2 chars) means our key's value ends here */
                if (subtractLength == 2)
                    break;
                valueEnd = subtractEnd;
                if (*valueEnd == '-')
                    valueEnd++;
            }
            size_t valueLength = (size_t)(valueEnd - value);
            /* trim trailing hyphen if any */
            if (valueLength > 0 && value[valueLength - 1] == '-')
                valueLength--;
            if (valueLength == 0)
                return NULL;
            char *result = (char*)jsMalloc(context, valueLength + 1);
            if (result) {
                memcpy(result, value, valueLength);
                result[valueLength] = '\0';
                if (key[0] == 'n' && key[1] == 'u' && !isValidNumberingSystem(result)) {
                    jsFree(context, result);
                    return NULL;
                }
            }
            return result;
        }
        /* skip this subtag and continue */
        if (*next == '-')
            next++;
        uExtension = next;
    }
    return NULL;
}

char *jsIntlLocaleGetNumberingSystem(JSContext *context, const char *locale)
{
    return jsIntlLocaleGetUnicodeKey(context, locale, "nu");
}

char *jsIntlExtractLocale(JSContext *context, int argumentCount, JSValueConst *argumentValues)
{
    char *canonical;
    char *result = NULL;

    if (argumentCount == 0 || JS_IsUndefined(argumentValues[0]))
        return context->Strdup(CSTR("en-US"));

    if (js_canonicalizeLocaleList_first(context, argumentValues[0], &canonical) < 0)
        return NULL;
    if (!canonical)
        return context->Strdup(CSTR("en-US"));
    result = jsIntlStripUnicodeExtensions(context, canonical);
    jsFree(context, canonical);
    if (!result)
        result = context->Strdup(CSTR("en-US"));
    return result;
}

JSValue js_intl_supportedLocalesOf(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    JSValue array;
    int i;

    (void)thisValue;

    if (argumentCount > 0 && JS_IsNull(argumentValues[0])) {
        context->ThrowTypeError("null is not a valid locale list");
        return JS_EXCEPTION;
    }

    if (argumentCount == 0 || JS_IsUndefined(argumentValues[0])) {
        return context->NewArray();
    }

    /* SupportedLocales: if options is not undefined, let options be ? ToObject(options) */
    if (argumentCount > 1 && !JS_IsUndefined(argumentValues[1])) {
        JSValue options = context->ToObject(argumentValues[1]);
        if (JS_IsException(options))
            return JS_EXCEPTION;
        {
            int lm = jsIntlGetStringOption(context, options, CSTR("localeMatcher"),
                                                intl_localeMatcher_names, 2,
                                                INTL_LOCALEMATCHER_BESTFIT);
            if (lm < 0) {
                context->FreeValue(options);
                return JS_EXCEPTION;
            }
        }
        context->FreeValue(options);
    }

    {
        char **clocales = NULL;
        int clen = 0;
        if (js_canonicalizeLocaleList_c(context, argumentValues[0], &clocales, &clen) < 0)
            return JS_EXCEPTION;

        array = context->NewArray();
        if (JS_IsException(array)) {
            js_canonicalizeLocaleList_free_c(context, clocales, clen);
            return JS_EXCEPTION;
        }

        {
            uint32_t out_idx = 0;
            for (i = 0; i < clen; i++) {
                const char *str = clocales[i];
                if (str[0] != '\0' && strcmp(str, "zxx") != 0 && strncmp(str, "zxx-", 4) != 0) {
                    uint32_t j;
                    int dup = 0;
                    for (j = 0; j < out_idx; j++) {
                        JSValue existing = context->GetPropertyUint32(array, j);
                        if (!JS_IsUndefined(existing)) {
                            const char *estr = context->ToCString(existing);
                            if (estr) {
                                if (!strcmp(estr, str))
                                    dup = 1;
                                context->FreeCString(estr);
                            }
                        }
                        context->FreeValue(existing);
                    }
                    if (!dup) {
                        JSValue stringValue = context->NewString(CString::FromNul(str, CSTRING_MAX_LEN));
                        if (JS_IsException(stringValue)) {
                            js_canonicalizeLocaleList_free_c(context, clocales, clen);
                            context->FreeValue(array);
                            return JS_EXCEPTION;
                        }
                        if (context->DefinePropertyValueUint32(array, (uint32_t)out_idx++,
                                                          stringValue, JS_PROP_C_W_E) < 0) {
                            js_canonicalizeLocaleList_free_c(context, clocales, clen);
                            context->FreeValue(array);
                            return JS_EXCEPTION;
                        }
                    }
                }
            }
        }

        js_canonicalizeLocaleList_free_c(context, clocales, clen);
        return array;
    }
}

/* --------------------------------------------------------------------- */
/* Locale helpers                                                        */
/* --------------------------------------------------------------------- */

static int isAlpha(const char *s, int length)
{
    int i;
    for (i = 0; i < length; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
            return 0;
    }
    return 1;
}

static int isDigit(const char *s, int length)
{
    int i;
    for (i = 0; i < length; i++) {
        char c = s[i];
        if (!(c >= '0' && c <= '9'))
            return 0;
    }
    return 1;
}

static int isAlphanum(const char *s, int length)
{
    int i;
    for (i = 0; i < length; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')))
            return 0;
    }
    return 1;
}

static void strtolower(char *s)
{
    while (*s) {
        if (*s >= 'A' && *s <= 'Z')
            *s += 32;
        s++;
    }
}

static void strntolower(char *s, int length)
{
    int i;
    for (i = 0; i < length; i++) {
        if (s[i] >= 'A' && s[i] <= 'Z')
            s[i] += 32;
    }
}

static void strntoupper(char *s, int length)
{
    int i;
    for (i = 0; i < length; i++) {
        if (s[i] >= 'a' && s[i] <= 'z')
            s[i] -= 32;
    }
}

/* Check if a language tag is well-formed per UTS35.
   This operates on the ASCII-lowercase form.  */
static int isGrandfatheredIrregular(const char *tag)
{
    static const CString irregular[] = {
        CSTR("en-gb-oed"), CSTR("i-ami"), CSTR("i-bnn"), CSTR("i-default"), CSTR("i-enochian"),
        CSTR("i-hak"), CSTR("i-klingon"), CSTR("i-lux"), CSTR("i-mingo"), CSTR("i-navajo"),
        CSTR("i-pwn"), CSTR("i-tao"), CSTR("i-tay"), CSTR("i-tsu"), CSTR("sgn-be-fr"),
        CSTR("sgn-be-nl"), CSTR("sgn-ch-de")
    };
    static const CString regularNonUts35[] = {
        CSTR("no-bok"), CSTR("no-nyn"), CSTR("zh-min"), CSTR("zh-min-nan")
    };
    int i;
    for (i = 0; i < (int)countof(irregular); i++)
        if (irregular[i].EqualsNulNoCase(tag))
            return 1;
    for (i = 0; i < (int)countof(regularNonUts35); i++)
        if (regularNonUts35[i].EqualsNulNoCase(tag))
            return 1;
    return 0;
}

int isWellformedLanguageTag(const char *tag)
{
    char buffer[512];
    char *subtags[64];
    int n = 0, i, j;
    int state; /* 0=base, 1=extension, 2=privateuse */
    int seenSingletons[256] = {0};
    int hasScript = 0, hasRegion = 0;
    char extensionSingleton = 0;
    int extensionHasSubtag = 0;
    int tlangState = 0; /* 0=not in tlang, 1=in tlang language, 2=in tlang script, 3=in tlang region, 4=in tlang variant */
    int uAttributeDone = 0; /* 0=may see u attributes, 1=seen u key */

    if (!tag || !*tag)
        return 0;
    if (strlen(tag) >= sizeof(buffer))
        return 0;
    if (tag[0] == '-')
        return 0;
    if (isGrandfatheredIrregular(tag))
        return 0;

    pstrcpy(buffer, sizeof(buffer), tag);
    strtolower(buffer);

    /* split on '-' */
    {
        char *p = buffer;
        subtags[n++] = p;
        for (i = 0; buffer[i]; i++) {
            if (buffer[i] == '-') {
                buffer[i] = '\0';
                subtags[n++] = &buffer[i + 1];
                if (n >= 64) return 0;
            }
        }
    }

    if (n == 0) return 0;
    if (subtags[0][0] == '\0') return 0;

    /* first subtag: language */
    {
        int llen = (int)strlen(subtags[0]);
        if (!((llen >= 2 && llen <= 3) || (llen >= 5 && llen <= 8)))
            return 0;
        if (!isAlpha(subtags[0], llen))
            return 0;
    }

    state = 0;
    for (i = 1; i < n; i++) {
        int length = (int)strlen(subtags[i]);
        if (length == 0) return 0;

        if (state == 2) {
            /* private use: 1-8 alphanum */
            if (length < 1 || length > 8 || !isAlphanum(subtags[i], length))
                return 0;
            continue;
        }

        if (state == 1) {
            if (length == 1) {
                /* new extension or privateuse */
                /* Empty extension (singleton immediately followed by another singleton) is invalid */
                if (!extensionHasSubtag)
                    return 0;
                /* If t extension ended with a key expecting a value, it's invalid */
                if (extensionSingleton == 't' && tlangState == 5)
                    return 0;
                state = 0;
                extensionSingleton = 0;
                tlangState = 0;
                uAttributeDone = 0;
                i--; /* reprocess this singleton */
                continue;
            }
            extensionHasSubtag = 1;
            if (extensionSingleton == 't') {
                /* transformed extension: tlang or tfield */
                /* tfield key is alpha+digit, must be followed by at least one value (3-8 alphanum) */
                if (tlangState == 0) {
                    /* could be tlang language or tfield key */
                    if (((length >= 2 && length <= 3) || (length >= 5 && length <= 8)) && isAlpha(subtags[i], length)) {
                        /* tlang language */
                        tlangState = 1;
                    } else if (length == 2 && isAlpha(subtags[i], 1) && isDigit(subtags[i] + 1, 1)) {
                        /* tfield key */
                        tlangState = 5;
                    } else {
                        return 0;
                    }
                } else if (tlangState == 1) {
                    /* after tlang language: script, region, variant, or tfield key */
                    if (length == 4 && isAlpha(subtags[i], 4)) {
                        tlangState = 2;
                    } else if ((length == 2 && isAlpha(subtags[i], 2)) ||
                               (length == 3 && isDigit(subtags[i], 3))) {
                        tlangState = 3;
                    } else if ((length >= 5 && length <= 8 && isAlphanum(subtags[i], length)) ||
                               (length == 4 && isdigit((unsigned char)subtags[i][0]) && isAlphanum(subtags[i] + 1, 3))) {
                        for (j = 2; j < i; j++) {
                            int jlen = (int)strlen(subtags[j]);
                            if (jlen == length && !memcmp(subtags[j], subtags[i], (size_t)length))
                                return 0;
                        }
                        tlangState = 4;
                    } else if (length == 2 && isAlpha(subtags[i], 1) && isDigit(subtags[i] + 1, 1)) {
                        tlangState = 5;
                    } else {
                        return 0;
                    }
                } else if (tlangState == 2) {
                    /* after tlang script: region, variant, or tfield key */
                    if ((length == 2 && isAlpha(subtags[i], 2)) ||
                        (length == 3 && isDigit(subtags[i], 3))) {
                        tlangState = 3;
                    } else if ((length >= 5 && length <= 8 && isAlphanum(subtags[i], length)) ||
                               (length == 4 && isdigit((unsigned char)subtags[i][0]) && isAlphanum(subtags[i] + 1, 3))) {
                        for (j = 2; j < i; j++) {
                            int jlen = (int)strlen(subtags[j]);
                            if (jlen == length && !memcmp(subtags[j], subtags[i], (size_t)length))
                                return 0;
                        }
                        tlangState = 4;
                    } else if (length == 2 && isAlpha(subtags[i], 1) && isDigit(subtags[i] + 1, 1)) {
                        tlangState = 5;
                    } else {
                        return 0;
                    }
                } else if (tlangState == 3) {
                    /* after tlang region: variant or tfield key */
                    if ((length >= 5 && length <= 8 && isAlphanum(subtags[i], length)) ||
                        (length == 4 && isdigit((unsigned char)subtags[i][0]) && isAlphanum(subtags[i] + 1, 3))) {
                        for (j = 2; j < i; j++) {
                            int jlen = (int)strlen(subtags[j]);
                            if (jlen == length && !memcmp(subtags[j], subtags[i], (size_t)length))
                                return 0;
                        }
                        tlangState = 4;
                    } else if (length == 2 && isAlpha(subtags[i], 1) && isDigit(subtags[i] + 1, 1)) {
                        tlangState = 5;
                    } else {
                        return 0;
                    }
                } else if (tlangState == 4) {
                    /* after tlang variant: more variant or tfield key */
                    if ((length >= 5 && length <= 8 && isAlphanum(subtags[i], length)) ||
                        (length == 4 && isdigit((unsigned char)subtags[i][0]) && isAlphanum(subtags[i] + 1, 3))) {
                        for (j = 2; j < i; j++) {
                            int jlen = (int)strlen(subtags[j]);
                            if (jlen == length && !memcmp(subtags[j], subtags[i], (size_t)length))
                                return 0;
                        }
                    } else if (length == 2 && isAlpha(subtags[i], 1) && isDigit(subtags[i] + 1, 1)) {
                        tlangState = 5;
                    } else {
                        return 0;
                    }
                } else if (tlangState == 5) {
                    /* in tfield, expecting value (3-8 alphanum) */
                    if (length >= 3 && length <= 8 && isAlphanum(subtags[i], length)) {
                        tlangState = 6;
                    } else {
                        return 0;
                    }
                } else if (tlangState == 6) {
                    /* after tfield value: more values or new key */
                    if (length >= 3 && length <= 8 && isAlphanum(subtags[i], length)) {
                        /* another value */
                    } else if (length == 2 && isAlpha(subtags[i], 1) && isDigit(subtags[i] + 1, 1)) {
                        /* new key */
                        tlangState = 5;
                    } else {
                        return 0;
                    }
                }
            } else if (extensionSingleton == 'u') {
                /* unicode extension: attributes or key-value pairs */
                if (!uAttributeDone) {
                    if (length == 2 && isAlphanum(subtags[i], 2) && isAlpha(subtags[i] + 1, 1)) {
                        uAttributeDone = 1; /* first key */
                    } else if (length >= 3 && length <= 8 && isAlphanum(subtags[i], length)) {
                        /* attribute */
                    } else {
                        return 0;
                    }
                } else {
                    /* after first key: values (3-8) or next key (2 with alpha second) */
                    if (length == 2 && isAlphanum(subtags[i], 2) && isAlpha(subtags[i] + 1, 1)) {
                        /* next key */
                    } else if (length >= 3 && length <= 8 && isAlphanum(subtags[i], length)) {
                        /* value */
                    } else {
                        return 0;
                    }
                }
            } else {
                /* other extensions: subtags 2-8 alphanum */
                if (length < 2 || length > 8 || !isAlphanum(subtags[i], length))
                    return 0;
            }
            continue;
        }

        /* state == 0: base or singleton */
        if (length == 1) {
            char c = subtags[i][0];
            if (!isalnum((unsigned char)c))
                return 0;
            if (c == 'x') {
                /* privateuse must have at least one following subtag */
                if (i + 1 >= n)
                    return 0;
                state = 2;
                continue;
            }
            /* extension singleton */
            if (seenSingletons[(unsigned char)c])
                return 0;
            seenSingletons[(unsigned char)c] = 1;
            /* extension must have at least one following subtag */
            if (i + 1 >= n)
                return 0;
            extensionSingleton = c;
            tlangState = 0;
            uAttributeDone = 0;
            extensionHasSubtag = 0;
            state = 1;
            continue;
        }

        if (!hasScript && !hasRegion && length == 4 && isAlpha(subtags[i], 4)) {
            hasScript = 1;
            continue;
        }

        if (!hasRegion && ((length == 2 && isAlpha(subtags[i], 2)) ||
                            (length == 3 && isDigit(subtags[i], 3)))) {
            hasRegion = 1;
            continue;
        }

        /* variant: 5-8 alphanum, or digit + 3 alphanum */
        if ((length >= 5 && length <= 8 && isAlphanum(subtags[i], length)) ||
            (length == 4 && isdigit((unsigned char)subtags[i][0]) && isAlphanum(subtags[i] + 1, 3))) {
            /* check duplicate variants */
            for (j = 1; j < i; j++) {
                int jlen = (int)strlen(subtags[j]);
                if (jlen == length && !memcmp(subtags[j], subtags[i], (size_t)length))
                    return 0;
            }
            continue;
        }

        return 0;
    }

    /* If we ended inside a t extension expecting a tfield value, it's invalid */
    if (state == 1 && extensionSingleton == 't' && tlangState == 5)
        return 0;

    return 1;
}

/* Canonicalize a well-formed language tag.
   Returns a newly allocated string in ctx.  */
typedef struct {
    int start;
    int length;
    char singleton;
} ExtBlock;

static int extensionBlockCompare(const void *a, const void *b)
{
    const ExtBlock *ea = (const ExtBlock*)a;
    const ExtBlock *eb = (const ExtBlock*)b;
    return (int)ea->singleton - (int)eb->singleton;
}

char *canonicalizeLocale(JSContext *context, const char *locale)
{
    char buffer[512];
    char *subtags[64];
    int n = 0, i;
    char *result;
    int inExtension = 0;
    int hasScript = 0, hasRegion = 0;
    DynBuf dynamicBuffer;
    ExtBlock extensionBlocks[16];
    int extensionCount = 0;
    int baseEnd = 0;

    if (strlen(locale) >= sizeof(buffer))
        return NULL;
    pstrcpy(buffer, sizeof(buffer), locale);

    /* split */
    {
        char *p = buffer;
        subtags[n++] = p;
        for (i = 0; buffer[i]; i++) {
            if (buffer[i] == '-') {
                buffer[i] = '\0';
                subtags[n++] = &buffer[i + 1];
                if (n >= 64) return NULL;
            }
        }
    }

    /* apply alias mappings for grandfathered/deprecated tags */
    if (!strcasecmp(subtags[0], "cmn")) {
        pstrcpy(subtags[0], sizeof(buffer), "zh");
    } else if (n == 1 && !strcasecmp(subtags[0], "ji")) {
        pstrcpy(subtags[0], sizeof(buffer), "yi");
    } else if (n == 1 && !strcasecmp(subtags[0], "in")) {
        pstrcpy(subtags[0], sizeof(buffer), "id");
    } else if (n == 2 && !strcasecmp(subtags[0], "sgn") && !strcasecmp(subtags[1], "GR")) {
        pstrcpy(subtags[0], sizeof(buffer), "gss");
        subtags[1][0] = '\0';
        n = 1;
    } else if (n == 2 && !strcasecmp(subtags[0], "de") && !strcasecmp(subtags[1], "DD")) {
        pstrcpy(subtags[1], sizeof(buffer), "DE");
    } else if (!strcasecmp(subtags[0], "mo")) {
        pstrcpy(subtags[0], sizeof(buffer), "ro");
    } else if (!strcasecmp(subtags[0], "aar")) {
        pstrcpy(subtags[0], sizeof(buffer), "aa");
    } else if (!strcasecmp(subtags[0], "heb")) {
        pstrcpy(subtags[0], sizeof(buffer), "he");
    } else if (!strcasecmp(subtags[0], "ces")) {
        pstrcpy(subtags[0], sizeof(buffer), "cs");
    } else if (!strcasecmp(subtags[0], "sh")) {
        int foundScript = 0, si;
        for (si = 1; si < n; si++) {
            if (strlen(subtags[si]) == 4 && isAlpha(subtags[si], 4)) {
                foundScript = 1;
                break;
            }
        }
        subtags[0] = (char *)"sr";
        if (!foundScript) {
            if (n > 1)
                memmove(&subtags[2], &subtags[1], (size_t)(n - 1) * sizeof(char *));
            subtags[1] = (char *)"Latn";
            n++;
        }
    } else if (!strcasecmp(subtags[0], "cnr")) {
        int foundRegion = 0, insertPosition = 1, ri;
        for (ri = 1; ri < n; ri++) {
            int rlen = (int)strlen(subtags[ri]);
            if (rlen == 4 && isAlpha(subtags[ri], 4)) {
                insertPosition = ri + 1;
            } else if ((rlen == 2 && isAlpha(subtags[ri], 2)) ||
                       (rlen == 3 && isDigit(subtags[ri], 3))) {
                foundRegion = 1;
                break;
            }
        }
        subtags[0] = (char *)"sr";
        if (!foundRegion) {
            if (insertPosition < n)
                memmove(&subtags[insertPosition + 1], &subtags[insertPosition], (size_t)(n - insertPosition) * sizeof(char *));
            subtags[insertPosition] = (char *)"ME";
            n++;
        }
    } else if (n == 2 && !strcasecmp(subtags[0], "hy") && !strcasecmp(subtags[1], "arevela")) {
        pstrcpy(buffer, sizeof(buffer), "hy");
        subtags[0] = buffer;
        n = 1;
    } else if (n == 2 && !strcasecmp(subtags[0], "hy") && !strcasecmp(subtags[1], "arevmda")) {
        pstrcpy(buffer, sizeof(buffer), "hyw");
        subtags[0] = buffer;
        n = 1;
    } else if (n == 2 && !strcasecmp(subtags[0], "art") && !strcasecmp(subtags[1], "lojban")) {
        pstrcpy(buffer, sizeof(buffer), "jbo");
        subtags[0] = buffer;
        n = 1;
    } else if (n == 2 && !strcasecmp(subtags[0], "cel") && !strcasecmp(subtags[1], "gaulish")) {
        pstrcpy(buffer, sizeof(buffer), "xtg");
        subtags[0] = buffer;
        n = 1;
    } else if (n == 2 && !strcasecmp(subtags[0], "zh") && !strcasecmp(subtags[1], "guoyu")) {
        pstrcpy(buffer, sizeof(buffer), "zh");
        subtags[0] = buffer;
        n = 1;
    } else if (n == 2 && !strcasecmp(subtags[0], "zh") && !strcasecmp(subtags[1], "hakka")) {
        pstrcpy(buffer, sizeof(buffer), "hak");
        subtags[0] = buffer;
        n = 1;
    } else if (n == 2 && !strcasecmp(subtags[0], "zh") && !strcasecmp(subtags[1], "xiang")) {
        pstrcpy(buffer, sizeof(buffer), "hsn");
        subtags[0] = buffer;
        n = 1;
    }

    /* identify extension blocks for reordering */
    baseEnd = n;
    for (i = 1; i < n; i++) {
        if (strlen(subtags[i]) == 1) {
            char c = (char)tolower((unsigned char)subtags[i][0]);
            /* found a singleton, this starts an extension block */
            if (extensionCount < 16) {
                extensionBlocks[extensionCount].start = i;
                extensionBlocks[extensionCount].singleton = c;
                /* find the end of this extension block */
                int j;
                for (j = i + 1; j < n; j++) {
                    if (strlen(subtags[j]) == 1)
                        break;
                }
                extensionBlocks[extensionCount].length = j - i;
                extensionCount++;
                i = j - 1; /* skip to end of this block */
            }
            baseEnd = i; /* base ends before first extension */
            if (c == 'x') {
                /* private use: everything after is part of this block */
                if (extensionCount > 0) {
                    extensionBlocks[extensionCount - 1].length = n - extensionBlocks[extensionCount - 1].start;
                }
                break;
            }
        }
    }
    /* base_end should be the index of the first singleton */
    if (extensionCount > 0)
        baseEnd = extensionBlocks[0].start;

    /* sort extension blocks by singleton */
    if (extensionCount > 1)
        qsort(extensionBlocks, (size_t)extensionCount, sizeof(ExtBlock), extensionBlockCompare);

    /* apply case rules to all subtags */
    for (i = 0; i < n; i++) {
        int length = (int)strlen(subtags[i]);

        if (inExtension) {
            if (length == 1) {
                inExtension = 0;
                /* reprocess below */
            } else {
                strntolower(subtags[i], length);
                continue;
            }
        }

        if (length == 1) {
            /* singleton */
            if (subtags[i][0] == 'x' || subtags[i][0] == 'X') {
                /* private use, lowercase it */
                strntolower(subtags[i], length);
                /* everything after is lowercase too */
                for (i = i + 1; i < n; i++)
                    strntolower(subtags[i], (int)strlen(subtags[i]));
                break;
            }
            strntolower(subtags[i], length);
            inExtension = 1;
            continue;
        }

        if (i == 0) {
            /* language: lowercase */
            strntolower(subtags[i], length);
            continue;
        }

        if (!hasScript && !hasRegion && length == 4 && isAlpha(subtags[i], 4)) {
            /* script: Titlecase */
            if (subtags[i][0] >= 'a' && subtags[i][0] <= 'z')
                subtags[i][0] -= 32;
            {
                int j;
                for (j = 1; j < 4; j++) {
                    if (subtags[i][j] >= 'A' && subtags[i][j] <= 'Z')
                        subtags[i][j] += 32;
                }
            }
            hasScript = 1;
            continue;
        }

        if (!hasRegion && ((length == 2 && isAlpha(subtags[i], 2)) ||
                            (length == 3 && isDigit(subtags[i], 3)))) {
            /* region: UPPERCASE */
            strntoupper(subtags[i], length);
            /* Map numeric UN M.49 region codes to ISO 3166-1 alpha-2 */
            if (length == 3) {
                if (!strcmp(subtags[i], "554"))
                    pstrcpy(subtags[i], sizeof(buffer), "NZ");
            }
            /* Region alias replacements */
            if (!strcmp(subtags[i], "SU") || !strcmp(subtags[i], "810")) {
                int hasArmn = 0;
                if (!strcmp(subtags[0], "hy"))
                    hasArmn = 1;
                else if (hasScript) {
                    int j;
                    for (j = i - 1; j > 0; j--) {
                        if (strlen(subtags[j]) == 4 && isAlpha(subtags[j], 4)) {
                            if (!strcmp(subtags[j], "Armn"))
                                hasArmn = 1;
                            break;
                        }
                    }
                }
                pstrcpy(subtags[i], sizeof(buffer), hasArmn ? "AM" : "RU");
            } else if (!strcmp(subtags[i], "CS")) {
                pstrcpy(subtags[i], sizeof(buffer), "RS");
            } else if (!strcmp(subtags[i], "NT")) {
                pstrcpy(subtags[i], sizeof(buffer), "SA");
            }
            hasRegion = 1;
            continue;
        }

        /* variant or other: lowercase */
        strntolower(subtags[i], length);
        /* variant alias mappings */
        if (!strcmp(subtags[i], "heploc"))
            subtags[i] = (char *)"alalc97";
    }
    {
        /* Special case: hepburn + heploc -> alalc97 (remove hepburn) */
        int hasAlalc97 = 0, hasHepburn = 0;
        for (i = 0; i < baseEnd; i++) {
            if (!strcmp(subtags[i], "alalc97")) hasAlalc97 = 1;
            if (!strcmp(subtags[i], "hepburn")) hasHepburn = 1;
        }
        if (hasAlalc97 && hasHepburn) {
            for (i = 0; i < baseEnd; i++) {
                if (!strcmp(subtags[i], "hepburn")) {
                    subtags[i] = (char *)"";
                }
            }
        }
    }

    /* Sort base tag variants alphabetically */
    {
        int variableStart = 0;
        if (baseEnd > 1) {
            if (baseEnd > 2 && strlen(subtags[1]) == 4 && isAlpha(subtags[1], 4))
                variableStart = 2;
            else
                variableStart = 1;
            if (variableStart < baseEnd && ((strlen(subtags[variableStart]) == 2 && isAlpha(subtags[variableStart], 2)) ||
                                         (strlen(subtags[variableStart]) == 3 && isDigit(subtags[variableStart], 3))))
                variableStart++;
        }
        if (variableStart < baseEnd && baseEnd - variableStart > 1) {
            qsort(&subtags[variableStart], (size_t)(baseEnd - variableStart), sizeof(char *), compareSubtagStrings);
        }
    }

    /* After sorting, apply grandfathered alias replacements for regular grandfathered tags
       when combined with extra subtags (e.g., art-lojban-fonipa -> jbo-fonipa) */
    {
        int gfVariant = -1;
        if (!strcasecmp(subtags[0], "art")) {
            for (i = 1; i < baseEnd; i++) {
                if (!strcasecmp(subtags[i], "lojban")) { gfVariant = i; break; }
            }
        } else if (!strcasecmp(subtags[0], "cel")) {
            for (i = 1; i < baseEnd; i++) {
                if (!strcasecmp(subtags[i], "gaulish")) { gfVariant = i; break; }
            }
        } else if (!strcasecmp(subtags[0], "zh")) {
            for (i = 1; i < baseEnd; i++) {
                if (!strcasecmp(subtags[i], "guoyu")) { gfVariant = i; break; }
                if (!strcasecmp(subtags[i], "hakka")) { gfVariant = i; break; }
                if (!strcasecmp(subtags[i], "xiang")) { gfVariant = i; break; }
            }
        }
        if (gfVariant >= 0) {
            if (!strcasecmp(subtags[0], "art")) {
                subtags[0] = (char *)"jbo";
            } else if (!strcasecmp(subtags[0], "cel")) {
                subtags[0] = (char *)"xtg";
            } else if (!strcasecmp(subtags[0], "zh")) {
                if (!strcasecmp(subtags[gfVariant], "guoyu"))
                    subtags[0] = (char *)"zh";
                else if (!strcasecmp(subtags[gfVariant], "hakka"))
                    subtags[0] = (char *)"hak";
                else if (!strcasecmp(subtags[gfVariant], "xiang"))
                    subtags[0] = (char *)"hsn";
            }
            subtags[gfVariant] = (char *)"";
            /* compact empty slots */
            {
                int j, k = 0;
                for (j = 0; j < baseEnd; j++) {
                    if (strlen(subtags[j]) > 0) {
                        if (j != k)
                            subtags[k] = subtags[j];
                        k++;
                    }
                }
                baseEnd = k;
            }
        }
    }

    /* reconstruct using DynBuf: base subtags + sorted extensions */
    jsIntlDynamicBufferInitialize(context, &dynamicBuffer);
    for (i = 0; i < baseEnd; i++) {
        if (strlen(subtags[i]) == 0)
            continue;
        if (dynamicBuffer.size > 0)
            dynamicBufferPutc(&dynamicBuffer, '-');
        dynamicBufferPutstr(&dynamicBuffer, subtags[i]);
    }
    {
        int e;
        for (e = 0; e < extensionCount; e++) {
            int j;
            char singleton = subtags[extensionBlocks[e].start][0];
            /* t-extension canonicalization */
            if (singleton == 't') {
                int tStart = extensionBlocks[e].start + 1;
                int tLength = extensionBlocks[e].length - 1;
                int hasTlang = 0;
                int tlangEnd = 0;
                if (tLength > 0) {
                    const char *first = subtags[tStart];
                    int flen = (int)strlen(first);
                    if ((flen == 2 || flen == 3 || (flen >= 5 && flen <= 8)) && isAlpha(first, flen)) {
                        hasTlang = 1;
                        tlangEnd = 1;
                        if (tlangEnd < tLength && strlen(subtags[tStart + tlangEnd]) == 4 &&
                            isAlpha(subtags[tStart + tlangEnd], 4))
                            tlangEnd++;
                        if (tlangEnd < tLength &&
                            ((strlen(subtags[tStart + tlangEnd]) == 2 && isAlpha(subtags[tStart + tlangEnd], 2)) ||
                             (strlen(subtags[tStart + tlangEnd]) == 3 && isDigit(subtags[tStart + tlangEnd], 3))))
                            tlangEnd++;
                        while (tlangEnd < tLength) {
                            const char *sub = subtags[tStart + tlangEnd];
                            int sublen = (int)strlen(sub);
                            if (sublen == 2 &&
                                ((isAlpha(sub, 1) && isDigit(sub + 1, 1)) ||
                                 (isDigit(sub, 1) && isAlpha(sub + 1, 1))))
                                break;
                            tlangEnd++;
                        }
                    }
                }
                if (hasTlang) {
                    int variableStart = 1;
                    if (variableStart < tlangEnd && strlen(subtags[tStart + variableStart]) == 4 &&
                        isAlpha(subtags[tStart + variableStart], 4))
                        variableStart++;
                    if (variableStart < tlangEnd &&
                        ((strlen(subtags[tStart + variableStart]) == 2 && isAlpha(subtags[tStart + variableStart], 2)) ||
                         (strlen(subtags[tStart + variableStart]) == 3 && isDigit(subtags[tStart + variableStart], 3))))
                        variableStart++;
                    if (variableStart < tlangEnd && tlangEnd - variableStart > 1)
                        qsort(&subtags[tStart + variableStart], (size_t)(tlangEnd - variableStart), sizeof(char *), compareSubtagStrings);
                    if (!strcmp(subtags[tStart], "iw"))
                        subtags[tStart] = (char *)"he";
                }
                {
                    typedef struct { const char *key; int nvalues; const char *values[4]; } TFieldEntry;
                    TFieldEntry tfields[16];
                    int ntfields = 0;
                    int position = hasTlang ? tlangEnd : 0;
                    while (position < tLength) {
                        const char *key = subtags[tStart + position];
                        position++;
                        int nvalues = 0;
                        const char *values[4];
                        while (position < tLength) {
                            const char *sub = subtags[tStart + position];
                            int sublen = (int)strlen(sub);
                            if (sublen == 2 &&
                                ((isAlpha(sub, 1) && isDigit(sub + 1, 1)) ||
                                 (isDigit(sub, 1) && isAlpha(sub + 1, 1))))
                                break;
                            if (nvalues < 4) {
                                if (!strcmp(sub, "names"))
                                    values[nvalues] = "prprname";
                                else
                                    values[nvalues] = sub;
                                nvalues++;
                            }
                            position++;
                        }
                        if (ntfields < 16) {
                            int v;
                            tfields[ntfields].key = key;
                            tfields[ntfields].nvalues = nvalues;
                            for (v = 0; v < nvalues; v++)
                                tfields[ntfields].values[v] = values[v];
                            ntfields++;
                        }
                    }
                    if (ntfields > 1) {
                        int a, b;
                        for (a = 0; a < ntfields - 1; a++) {
                            for (b = a + 1; b < ntfields; b++) {
                                if (strcmp(tfields[a].key, tfields[b].key) > 0) {
                                    TFieldEntry temporary = tfields[a];
                                    tfields[a] = tfields[b];
                                    tfields[b] = temporary;
                                }
                            }
                        }
                    }
                    dynamicBufferPutc(&dynamicBuffer, '-');
                    dynamicBufferPutstr(&dynamicBuffer, "t");
                    if (hasTlang) {
                        for (j = 0; j < tlangEnd; j++) {
                            dynamicBufferPutc(&dynamicBuffer, '-');
                            dynamicBufferPutstr(&dynamicBuffer, subtags[tStart + j]);
                        }
                    }
                    for (j = 0; j < ntfields; j++) {
                        int v;
                        dynamicBufferPutc(&dynamicBuffer, '-');
                        dynamicBufferPutstr(&dynamicBuffer, tfields[j].key);
                        for (v = 0; v < tfields[j].nvalues; v++) {
                            dynamicBufferPutc(&dynamicBuffer, '-');
                            dynamicBufferPutstr(&dynamicBuffer, tfields[j].values[v]);
                        }
                    }
                }
                continue;
            }
            for (j = 0; j < extensionBlocks[e].length; j++) {
                const char *sub = subtags[extensionBlocks[e].start + j];
                int slen = (int)strlen(sub);
                /* u-extension: canonicalize yes -> true for specific keys, then strip true */
                if (singleton == 'u' && slen == 2 && isAlphanum(sub, 1) &&
                    isAlpha(sub + 1, 1)) {
                    int skipValue = 0;
                    const char *value = NULL;
                    if (j + 1 < extensionBlocks[e].length) {
                        const char *next = subtags[extensionBlocks[e].start + j + 1];
                        int nlen = (int)strlen(next);
                        if (nlen != 1 || (isAlpha(next, 1) && isDigit(next, 1))) {
                            /* next is a value segment, not a key or singleton */
                            value = next;
                            if (!strcmp(next, "yes") &&
                                (!strcmp(sub, "kb") || !strcmp(sub, "kc") ||
                                 !strcmp(sub, "kh") || !strcmp(sub, "kk") ||
                                 !strcmp(sub, "kn"))) {
                                skipValue = 1;
                            } else if (!strcmp(next, "true")) {
                                skipValue = 1;
                            } else if (!strcmp(sub, "ca")) {
                                if (!strcmp(next, "ethiopic-amete-alem"))
                                    value = "ethioaa";
                                else if (!strcmp(next, "islamicc"))
                                    value = "islamic-civil";
                                else if (!strcmp(next, "ethiopic") && j + 3 < extensionBlocks[e].length &&
                                         !strcmp(subtags[extensionBlocks[e].start + j + 2], "amete") &&
                                         !strcmp(subtags[extensionBlocks[e].start + j + 3], "alem")) {
                                    value = "ethioaa";
                                    j += 2; /* skip the extra segments */
                                }
                            } else if (!strcmp(sub, "ms")) {
                                if (!strcmp(next, "imperial"))
                                    value = "uksystem";
                            } else if (!strcmp(sub, "ks")) {
                                if (!strcmp(next, "primary"))
                                    value = "level1";
                                else if (!strcmp(next, "tertiary"))
                                    value = "level3";
                            } else if (!strcmp(sub, "tz")) {
                                if (!strcmp(next, "cnckg"))
                                    value = "cnsha";
                                else if (!strcmp(next, "eire"))
                                    value = "iedub";
                                else if (!strcmp(next, "est"))
                                    value = "papty";
                                else if (!strcmp(next, "gmt0"))
                                    value = "gmt";
                                else if (!strcmp(next, "uct"))
                                    value = "utc";
                                else if (!strcmp(next, "zulu"))
                                    value = "utc";
                            } else if (!strcmp(sub, "rg") || !strcmp(sub, "sd")) {
                                if (!strcmp(next, "no23"))
                                    value = "no50";
                                else if (!strcmp(next, "cn11"))
                                    value = "cnbj";
                                else if (!strcmp(next, "cz10a"))
                                    value = "cz110";
                                else if (!strcmp(next, "fra"))
                                    value = "frges";
                                else if (!strcmp(next, "frg"))
                                    value = "frges";
                                else if (!strcmp(next, "lud"))
                                    value = "lucl";
                            }
                        }
                    }
                    dynamicBufferPutc(&dynamicBuffer, '-');
                    dynamicBufferPutstr(&dynamicBuffer, sub);
                    if (value && !skipValue) {
                        dynamicBufferPutc(&dynamicBuffer, '-');
                        dynamicBufferPutstr(&dynamicBuffer, value);
                        j++;
                    } else if (skipValue) {
                        j++;
                    }
                    continue;
                }
                dynamicBufferPutc(&dynamicBuffer, '-');
                dynamicBufferPutstr(&dynamicBuffer, sub);
            }
        }
    }
    dynamicBufferPutc(&dynamicBuffer, '\0');
    if (dynamicBufferError(&dynamicBuffer)) {
        dynamicBufferFree(&dynamicBuffer);
        return NULL;
    }
    result = (char *)dynamicBuffer.buffer;
    return result;
}

void jsIntlDynamicBufferInitialize(JSContext *context, DynBuf *s)
{
    dynamicBufferInit2(s, context, (DynBufReallocFunc *)jsReallocate);
}

/* Helper to create an Intl constructor and register it on the Intl object */
JSValue jsIntlNewConstructor(JSContext *context, JSValue intlObject,
                                 int intlIndex,
                                 JSClassID class_id,
                                 CString name,
                                 JSCFunction *func, int length,
                                 JSCFunctionEnum cproto, int magic,
                                 const JSCFunctionListEntry *staticFunctions, int nStatic,
                                 const JSCFunctionListEntry *prototypeFunctions, int nPrototype)
{
    JSValue constructor = context->NewCConstructor((int)class_id, name, func, length, cproto, magic,
                                       JS_UNDEFINED,
                                       staticFunctions, nStatic,
                                       prototypeFunctions, nPrototype,
                                       JS_NEW_CTOR_NO_GLOBAL);
    if (JS_IsException(constructor))
        return JS_EXCEPTION;
    if (intlIndex >= 0)
        context->SetContextValue(intlIndex, context->DupValue(constructor));
    if (context->DefinePropertyValueStr(intlObject, name, constructor,
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
        return JS_EXCEPTION;
    return JS_UNDEFINED;
}

/* --------------------------------------------------------------------- */
/* CanonicalizeLocaleList (locales)                                      */
/* --------------------------------------------------------------------- */

/* Internal core: canonicalize locales into a C array of strings.
   Returns 0 on success, -1 on exception.
   On success, *plocales is an array of canonical strings (allocated with
   Strdup / js_realloc) and *pcount is the number of strings.
   Caller must free with js_canonicalizeLocaleList_free_c(). */
static int js_canonicalizeLocaleList_core(JSContext *context, JSValueConst locales,
                                           char ***plocales, int *pcount)
{
    JSValue O = JS_UNDEFINED;
    int64_t length, k;
    int returnValue;
    char **array = NULL;
    int arrayCount = 0;
    int arr_size = 0;

    *plocales = NULL;
    *pcount = 0;

    if (JS_IsUndefined(locales))
        return 0;

    {
        JSValue localeString = JS_UNDEFINED;
        int isLocale = 0;
        if (JS_IsObject(locales)) {
            localeString = jsLocaleGetLocaleString(context, locales);
            if (JS_IsException(localeString))
                goto fail;
            isLocale = !JS_IsUndefined(localeString);
            if (!isLocale)
                context->FreeValue(localeString);
        }
        if (JS_IsString(locales) || isLocale) {
            O = context->NewArray();
            if (JS_IsException(O))
                goto fail;
            returnValue = context->DefinePropertyValueUint32(O, 0, context->DupValue(locales),
                                               JS_PROP_C_W_E);
            if (returnValue < 0)
                goto fail;
            returnValue = context->DefinePropertyValueStr(O, CSTR("length"), context->NewInt32(1),
                                            JS_PROP_C_W_E);
            if (returnValue < 0)
                goto fail;
            if (isLocale)
                context->FreeValue(localeString);
        } else {
            O = context->ToObject(locales);
            if (JS_IsException(O))
                goto fail;
        }
    }

    {
        JSValue lengthValue = context->GetPropertyStr(O, CSTR("length"));
        if (JS_IsException(lengthValue))
            goto fail;
        returnValue = context->ToInt64(&length, lengthValue);
        context->FreeValue(lengthValue);
        if (returnValue < 0)
            goto fail;
    }

    for (k = 0; k < length; k++) {
        JSValue value;
        int hasProperty;
        const char *tag;
        char *canonical;
        int i;

        {
            JSAtom property = context->NewAtomUInt32((uint32_t)k);
            hasProperty = context->HasProperty(O, property);
            context->FreeAtom(property);
        }
        if (hasProperty < 0)
            goto fail;
        if (!hasProperty)
            continue;

        value = context->GetPropertyUint32(O, (uint32_t)k);
        if (JS_IsException(value))
            goto fail;

        if (!JS_IsString(value) && !JS_IsObject(value)) {
            context->FreeValue(value);
            context->ThrowTypeError("locale must be a string or object");
            goto fail;
        }

        if (JS_IsObject(value)) {
            JSValue locString = jsLocaleGetLocaleString(context, value);
            if (JS_IsException(locString)) {
                context->FreeValue(value);
                goto fail;
            }
            if (!JS_IsUndefined(locString)) {
                tag = context->ToCStringNZ(locString);
                context->FreeValue(locString);
                if (!tag) {
                    context->FreeValue(value);
                    goto fail;
                }
            } else {
                tag = context->ToCStringNZ(value);
                if (!tag) {
                    context->FreeValue(value);
                    goto fail;
                }
            }
            context->FreeValue(value);
        } else {
            tag = context->ToCStringNZ(value);
            context->FreeValue(value);
            if (!tag)
                goto fail;
        }

        if (!isWellformedLanguageTag(tag)) {
            context->FreeCString(tag);
            context->ThrowRangeError("invalid language tag");
            goto fail;
        }

        canonical = canonicalizeLocale(context, tag);
        context->FreeCString(tag);

        if (!canonical)
            goto fail;

        /* check for duplicates against C array */
        for (i = 0; i < arrayCount; i++) {
            if (!strcmp(array[i], canonical)) {
                jsFree(context, canonical);
                canonical = NULL;
                break;
            }
        }
        if (!canonical)
            continue;

        if (arrayCount >= arr_size) {
            int new_size = arr_size ? arr_size * 2 : 4;
            char **newArray = (char**)jsReallocate(context, array, jsArraySize(new_size, sizeof(*array)));
            if (!newArray) {
                jsFree(context, canonical);
                goto fail;
            }
            array = newArray;
            arr_size = new_size;
        }
        array[arrayCount++] = canonical;
    }

    context->FreeValue(O);
    *plocales = array;
    *pcount = arrayCount;
    return 0;

fail:
    context->FreeValue(O);
    if (array) {
        for (k = 0; k < arrayCount; k++)
            jsFree(context, array[k]);
        jsFree(context, array);
    }
    return -1;
}

int js_canonicalizeLocaleList_c(JSContext *context, JSValueConst locales,
                                 char ***plocales, int *pcount)
{
    return js_canonicalizeLocaleList_core(context, locales, plocales, pcount);
}

void js_canonicalizeLocaleList_free_c(JSContext *context, char **locales, int count)
{
    int i;
    if (locales) {
        for (i = 0; i < count; i++)
            jsFree(context, locales[i]);
        jsFree(context, locales);
    }
}

/* Convenience: return the first canonical locale string via *plocale.
   Returns 0 on success (empty list yields *plocale = NULL), -1 on exception.
   Caller must free with js_free. */
int js_canonicalizeLocaleList_first(JSContext *context, JSValueConst locales, char **plocale)
{
    char **array = NULL;
    int count = 0;

    *plocale = NULL;
    if (js_canonicalizeLocaleList_core(context, locales, &array, &count) < 0)
        return -1;
    if (count > 0) {
        *plocale = array[0];
        /* Shift remaining down and free the array container */
        if (count > 1) {
            int i;
            for (i = 1; i < count; i++)
                jsFree(context, array[i]);
        }
        jsFree(context, array);
    }
    return 0;
}

JSValue js_canonicalizeLocaleList(JSContext *context, JSValueConst locales)
{
    char **array = NULL;
    int count = 0;
    int i;
    JSValue result;

    if (js_canonicalizeLocaleList_core(context, locales, &array, &count) < 0)
        return JS_EXCEPTION;

    result = context->NewArray();
    if (JS_IsException(result))
        goto fail;

    for (i = 0; i < count; i++) {
        JSValue str = context->NewString(CString::FromNul(array[i], CSTRING_MAX_LEN));
        if (JS_IsException(str))
            goto fail;
        if (context->DefinePropertyValueUint32(result, (uint32_t)i, str,
                                          JS_PROP_C_W_E) < 0)
            goto fail;
    }

    js_canonicalizeLocaleList_free_c(context, array, count);
    return result;
 fail:
    js_canonicalizeLocaleList_free_c(context, array, count);
    context->FreeValue(result);
    return JS_EXCEPTION;
}

/* --------------------------------------------------------------------- */
/* Intl.getCanonicalLocales (locales)                                    */
/* --------------------------------------------------------------------- */

static JSValue js_intl_getCanonicalLocales(JSContext *context, JSValueConst thisValue,
                                           int argumentCount, JSValueConst *argumentValues)
{
    return js_canonicalizeLocaleList(context, argumentValues[0]);
}

/* --------------------------------------------------------------------- */
/* Intl.supportedValuesOf (key)                                          */
/* --------------------------------------------------------------------- */

static JSValue js_intl_supportedValuesOf(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    const char *key;
    JSValue result;

    key = context->ToCStringNZ(argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED);
    if (!key)
        return JS_EXCEPTION;

    result = context->NewArray();
    if (!strcmp(key, "calendar")) {
        int i;
        for (i = 0; i < CAL_COUNT; i++) {
            context->DefinePropertyValueUint32(result, (uint32_t)i,
                                         context->NewString(tiCalendarName((CalendarType)i)),
                                         JS_PROP_C_W_E);
        }
    } else if (!strcmp(key, "collation")) {
        int i;
        for (i = 0; i < intlSupportedCollationsCount; i++) {
            context->DefinePropertyValueUint32(result, (uint32_t)i,
                                         context->NewString(intlSupportedCollations[i]),
                                         JS_PROP_C_W_E);
        }
    } else if (!strcmp(key, "currency")) {
        int i;
        for (i = 0; i < intlSupportedCurrenciesCount; i++) {
            context->DefinePropertyValueUint32(result, (uint32_t)i,
                                         context->NewString(CString::FromNul(intlSupportedCurrencies[i], CSTRING_MAX_LEN)),
                                         JS_PROP_C_W_E);
        }
    } else if (!strcmp(key, "numberingSystem")) {
        int i;
        for (i = 0; i < intlAllNumberingSystemsCount; i++) {
            context->DefinePropertyValueUint32(result, (uint32_t)i,
                                         context->NewString(intlAllNumberingSystems[i]),
                                         JS_PROP_C_W_E);
        }
    } else if (!strcmp(key, "timeZone")) {
        int i;
        for (i = 0; i < tiTimeZoneZoneCount; i++) {
            context->DefinePropertyValueUint32(result, (uint32_t)i,
                                         context->NewString(CString::FromNul(tiTimeZoneZoneData[i].canonical_name, CSTRING_MAX_LEN)),
                                         JS_PROP_C_W_E);
        }
    } else if (!strcmp(key, "unit")) {
        int i;
        for (i = 0; i < sanctionedSimpleUnitsCount; i++) {
            context->DefinePropertyValueUint32(result, (uint32_t)i,
                                         context->NewString(sanctionedSimpleUnits[i]),
                                         JS_PROP_C_W_E);
        }
    } else {
        context->FreeValue(result);
        context->ThrowRangeError("invalid key: %s", key);
        context->FreeCString(key);
        return JS_EXCEPTION;
    }

    context->FreeCString(key);
    return result;
}

/* --------------------------------------------------------------------- */
/* Intl object definition                                                */
/* --------------------------------------------------------------------- */

static const JSCFunctionListEntry jsIntlFunctions[] = {
    JS_CFUNC_DEF("getCanonicalLocales", 1, js_intl_getCanonicalLocales),
    JS_CFUNC_DEF("supportedValuesOf", 1, js_intl_supportedValuesOf),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Intl", JS_PROP_CONFIGURABLE),
};

int JSContext::AddIntrinsicIntl()
{
    JSContext *context = this;
    JSValue globalObject, intlObject;
    int returnValue;

    globalObject = JS_GetGlobalObject(context);
    intlObject = context->NewObject();
    if (JS_IsException(intlObject))
        goto fail;

    /* add functions and Symbol.toStringTag */
    returnValue = context->SetPropertyFunctionList(intlObject, jsIntlFunctions,
                                     countof(jsIntlFunctions));
    if (returnValue < 0)
        goto fail;

    /* add Locale constructor */
    returnValue = jsAddLocale(context, intlObject);
    if (returnValue < 0)
        goto fail;

    /* add NumberFormat constructor */
    returnValue = jsAddNumberformat(context, intlObject);
    if (returnValue < 0)
        goto fail;

    /* add Collator constructor */
    returnValue = jsAddCollator(context, intlObject);
    if (returnValue < 0)
        goto fail;

    /* add DateTimeFormat constructor */
    returnValue = jsAddDatetimeformat(context, intlObject);
    if (returnValue < 0)
        goto fail;

    /* add PluralRules constructor */
    returnValue = jsAddPluralrules(context, intlObject);
    if (returnValue < 0)
        goto fail;

    /* add ListFormat constructor */
    returnValue = jsAddListformat(context, intlObject);
    if (returnValue < 0)
        goto fail;

    /* add RelativeTimeFormat constructor */
    returnValue = jsAddRelativetimeformat(context, intlObject);
    if (returnValue < 0)
        goto fail;

    /* add DisplayNames constructor */
    returnValue = jsAddDisplaynames(context, intlObject);
    if (returnValue < 0)
        goto fail;

    /* add Segmenter constructor */
    returnValue = jsAddSegmenter(context, intlObject);
    if (returnValue < 0)
        goto fail;

    /* add DurationFormat constructor */
    returnValue = jsAddDurationformat(context, intlObject);
    if (returnValue < 0)
        goto fail;

    /* Create [[FallbackSymbol]] for legacy constructor chaining */
    {
        JSValue symbol = context->NewSymbol(CSTR("IntlLegacyConstructedSymbol"), FALSE);
        if (JS_IsException(symbol))
            goto fail;
        context->SetContextValue(JS_INTL_FALLBACK_SYMBOL, symbol);
    }

    /* set Intl on global object */
    returnValue = context->SetPropertyStr(globalObject, CSTR("Intl"), intlObject);
    context->FreeValue(globalObject);
    if (returnValue < 0)
        return -1;

    jsIntlSetLocaleCallbacks(context);

    return 0;
fail:
    context->FreeValue(intlObject);
    context->FreeValue(globalObject);
    return -1;
}

/* --------------------------------------------------------------------- */
/* Date locale callbacks                                                 */
/* --------------------------------------------------------------------- */

int jsIntlOptionsHasDateFields(JSContext *context, JSValueConst options)
{
    static const CString dateFields[] = {CSTR("weekday"), CSTR("year"), CSTR("month"), CSTR("day"), CSTR("dateStyle")};
    int i;
    if (JS_IsUndefined(options) || JS_IsNull(options))
        return 0;
    for (i = 0; i < 5; i++) {
        JSValue v = context->GetPropertyStr(options, dateFields[i]);
        if (JS_IsException(v)) {
            context->FreeValue(v);
            return -1;
        }
        if (!JS_IsUndefined(v)) {
            context->FreeValue(v);
            return 1;
        }
        context->FreeValue(v);
    }
    return 0;
}

int jsIntlOptionsHasTimeFields(JSContext *context, JSValueConst options)
{
    static const CString timeFields[] = {CSTR("hour"), CSTR("minute"), CSTR("second"), CSTR("timeStyle")};
    int i;
    if (JS_IsUndefined(options) || JS_IsNull(options))
        return 0;
    for (i = 0; i < 4; i++) {
        JSValue v = context->GetPropertyStr(options, timeFields[i]);
        if (JS_IsException(v)) {
            context->FreeValue(v);
            return -1;
        }
        if (!JS_IsUndefined(v)) {
            context->FreeValue(v);
            return 1;
        }
        context->FreeValue(v);
    }
    return 0;
}

static JSValue js_intl_date_toLocaleString(JSContext *context, JSValueConst thisValue,
                                            int argumentCount, JSValueConst *argumentValues, int part)
{
    double dval;
    JSValue constructor, object, formatFunction, result;
    JSValue newArgumentValues[2];
    int hasOptions = (argumentCount > 1 && !JS_IsUndefined(argumentValues[1]));

    if (context->ThisDateValue(&dval, thisValue) < 0)
        return JS_EXCEPTION;
    if (isnan(dval))
        return context->NewString(CSTR("Invalid Date"));

    constructor = context->GetContextValue(JS_INTL_CTOR_DATETIMEFORMAT);
    if (JS_IsUndefined(constructor))
        return JS_UNDEFINED;

    newArgumentValues[0] = argumentCount > 0 ? context->DupValue(argumentValues[0]) : JS_UNDEFINED;
    if (hasOptions) {
        newArgumentValues[1] = context->DupValue(argumentValues[1]);
    } else {
        newArgumentValues[1] = context->NewObject();
        if (JS_IsException(newArgumentValues[1])) {
            context->FreeValue(constructor);
            context->FreeValue(newArgumentValues[0]);
            return JS_EXCEPTION;
        }
    }

    if (!JS_IsException(newArgumentValues[1])) {
        if (part == 3) { /* toLocaleString */
            if (!hasOptions ||
                (!jsIntlOptionsHasDateFields(context, newArgumentValues[1]) &&
                 !jsIntlOptionsHasTimeFields(context, newArgumentValues[1]))) {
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
        } else if (part == 1) { /* toLocaleDateString */
            if (!hasOptions || !jsIntlOptionsHasDateFields(context, newArgumentValues[1])) {
                context->DefinePropertyValueStr(newArgumentValues[1], CSTR("year"),
                                           context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                context->DefinePropertyValueStr(newArgumentValues[1], CSTR("month"),
                                           context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                context->DefinePropertyValueStr(newArgumentValues[1], CSTR("day"),
                                           context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
            }
        } else if (part == 2) { /* toLocaleTimeString */
            if (!hasOptions || !jsIntlOptionsHasTimeFields(context, newArgumentValues[1])) {
                context->DefinePropertyValueStr(newArgumentValues[1], CSTR("hour"),
                                           context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                context->DefinePropertyValueStr(newArgumentValues[1], CSTR("minute"),
                                           context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
                context->DefinePropertyValueStr(newArgumentValues[1], CSTR("second"),
                                           context->NewString(CSTR("numeric")), JS_PROP_C_W_E);
            }
        }
    }

    object = context->CallConstructor(constructor, 2, newArgumentValues);
    context->FreeValue(constructor);
    context->FreeValue(newArgumentValues[0]);
    context->FreeValue(newArgumentValues[1]);
    if (JS_IsException(object))
        return JS_EXCEPTION;
    formatFunction = context->GetPropertyStr(object, CSTR("format"));
    if (JS_IsException(formatFunction)) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    result = context->Call(formatFunction, object, 1, &thisValue);
    context->FreeValue(formatFunction);
    context->FreeValue(object);
    return result;
}

static JSValue js_intl_string_localeCompare(JSContext *context, JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues)
{
    JSValue constructor, collator, compare, returnValue, stringA, stringB;
    JSValueConst collatorArgumentValues[2];
    int collatorArgumentCount = 0;

    constructor = context->GetContextValue(JS_INTL_CTOR_COLLATOR);
    if (JS_IsException(constructor))
        return JS_EXCEPTION;

    if (argumentCount > 1)
        collatorArgumentValues[collatorArgumentCount++] = argumentValues[1];
    if (argumentCount > 2)
        collatorArgumentValues[collatorArgumentCount++] = argumentValues[2];

    collator = context->CallConstructor(constructor, collatorArgumentCount, collatorArgumentValues);
    context->FreeValue(constructor);
    if (JS_IsException(collator))
        return JS_EXCEPTION;

    compare = context->GetPropertyStr(collator, CSTR("compare"));
    if (JS_IsException(compare)) {
        context->FreeValue(collator);
        return JS_EXCEPTION;
    }

    if (JS_IsNull(thisValue) || JS_IsUndefined(thisValue)) {
        context->FreeValue(compare);
        context->FreeValue(collator);
        return context->ThrowTypeError("null or undefined are forbidden");
    }

    stringA = context->ToString(thisValue);
    if (JS_IsException(stringA)) {
        context->FreeValue(compare);
        context->FreeValue(collator);
        return JS_EXCEPTION;
    }

    stringB = context->ToString(argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED);
    if (JS_IsException(stringB)) {
        context->FreeValue(stringA);
        context->FreeValue(compare);
        context->FreeValue(collator);
        return JS_EXCEPTION;
    }

    {
        JSValueConst compareArgumentValues[2] = { stringA, stringB };
        returnValue = context->Call(compare, JS_UNDEFINED, 2, compareArgumentValues);
    }

    context->FreeValue(stringA);
    context->FreeValue(stringB);
    context->FreeValue(compare);
    context->FreeValue(collator);
    return returnValue;
}

/* --------------------------------------------------------------------- */
/* Numbering-system digit helpers                                        */
/* --------------------------------------------------------------------- */

static const uint32_t numberFormatDigitBase[NS_COUNT] = {
    0x1E950 , /* NS_ADLM */
    0x11730 , /* NS_AHOM */
    0x0660  , /* NS_ARAB */
    0x06F0  , /* NS_ARABEXT */
    0       , /* NS_ARMN */
    0       , /* NS_ARMNLOW */
    0x1B50  , /* NS_BALI */
    0x09E6  , /* NS_BENG */
    0x11C50 , /* NS_BHKS */
    0x11066 , /* NS_BRAH */
    0x11136 , /* NS_CAKM */
    0xAA50  , /* NS_CHAM */
    0       , /* NS_CYRL */
    0x0966  , /* NS_DEVA */
    0x11950 , /* NS_DIAK */
    0       , /* NS_ETHI */
    0       , /* NS_FINANCE */
    0xFF10  , /* NS_FULLWIDE */
    0x10D40 , /* NS_GARA */
    0       , /* NS_GEOR */
    0x11DA0 , /* NS_GONG */
    0x11D50 , /* NS_GONM */
    0       , /* NS_GREK */
    0       , /* NS_GREKLOW */
    0x0AE6  , /* NS_GUJR */
    0x16130 , /* NS_GUKH */
    0x0A66  , /* NS_GURU */
    0       , /* NS_HANIDAYS */
    0       , /* NS_HANIDEC */
    0       , /* NS_HANS */
    0       , /* NS_HANSFIN */
    0       , /* NS_HANT */
    0       , /* NS_HANTFIN */
    0       , /* NS_HEBR */
    0x16B50 , /* NS_HMNG */
    0x1E140 , /* NS_HMNP */
    0xA9D0  , /* NS_JAVA */
    0       , /* NS_JPAN */
    0       , /* NS_JPANFIN */
    0       , /* NS_JPANYEAR */
    0xA900  , /* NS_KALI */
    0x11F50 , /* NS_KAWI */
    0x17E0  , /* NS_KHMR */
    0x0CE6  , /* NS_KNDA */
    0x16D70 , /* NS_KRAI */
    0x1A80  , /* NS_LANA */
    0x1A90  , /* NS_LANATHAM */
    0x0ED0  , /* NS_LAOO */
    0x0030  , /* NS_LATN */
    0x1C40  , /* NS_LEPC */
    0x1946  , /* NS_LIMB */
    0x1D7CE , /* NS_MATHBOLD */
    0x1D7D8 , /* NS_MATHDBL */
    0x1D7F6 , /* NS_MATHMONO */
    0x1D7EC , /* NS_MATHSANB */
    0x1D7E2 , /* NS_MATHSANS */
    0x0D66  , /* NS_MLYM */
    0x11650 , /* NS_MODI */
    0x1810  , /* NS_MONG */
    0x16A60 , /* NS_MROO */
    0xABF0  , /* NS_MTEI */
    0x1040  , /* NS_MYMR */
    0x116DA , /* NS_MYMREPKA */
    0x116D0 , /* NS_MYMRPAO */
    0x1090  , /* NS_MYMRSHAN */
    0xA9F0  , /* NS_MYMRTLNG */
    0x1E4F0 , /* NS_NAGM */
    0       , /* NS_NATIVE */
    0x11450 , /* NS_NEWA */
    0x07C0  , /* NS_NKOO */
    0x1C50  , /* NS_OLCK */
    0x1E5F1 , /* NS_ONAO */
    0x0B66  , /* NS_ORYA */
    0x104A0 , /* NS_OSMA */
    0x1CCF0 , /* NS_OUTLINED */
    0x10D30 , /* NS_ROHG */
    0       , /* NS_ROMAN */
    0       , /* NS_ROMANLOW */
    0xA8D0  , /* NS_SAUR */
    0x1FBF0 , /* NS_SEGMENT */
    0x111D0 , /* NS_SHRD */
    0x112F0 , /* NS_SIND */
    0x0DE6  , /* NS_SINH */
    0x110F0 , /* NS_SORA */
    0x1BB0  , /* NS_SUND */
    0x11BF0 , /* NS_SUNU */
    0x116C0 , /* NS_TAKR */
    0x19D0  , /* NS_TALU */
    0       , /* NS_TAML */
    0x0BE6  , /* NS_TAMLDEC */
    0x0C66  , /* NS_TELU */
    0x0E50  , /* NS_THAI */
    0x0F20  , /* NS_TIBT */
    0x114D0 , /* NS_TIRH */
    0x16AC0 , /* NS_TNSA */
    0x11DE0 , /* NS_TOLS */
    0       , /* NS_TRADITIO */
    0xA620  , /* NS_VAII */
    0x118E0 , /* NS_WARA */
    0x1E2F0 , /* NS_WCHO */
};

static const uint32_t hanidecCps[10] = {
    0x3007, 0x4E00, 0x4E8C, 0x4E09, 0x56DB,
    0x4E94, 0x516D, 0x4E03, 0x516B, 0x4E5D
};

uint32_t numberFormatGetDigit(int ns, int d)
{
    if (ns == NS_HANIDEC)
        return hanidecCps[d];
    if (ns >= 0 && ns < NS_COUNT && numberFormatDigitBase[ns] != 0)
        return numberFormatDigitBase[ns] + (uint32_t)d;
    return 0;
}

void numberFormatPutDigit(DynBuf *db, int ns, int d)
{
    uint8_t buffer[4];
    uint32_t cp = numberFormatGetDigit(ns, d);
    int length;
    if (cp != 0) {
        length = unicodeToUtf8(buffer, cp);
        dynamicBufferPut(db, buffer, (size_t)length);
    } else {
        dynamicBufferPutc(db, (uint8_t)('0' + d));
    }
}

/* --------------------------------------------------------------------- */
/* Locale data lookup                                                    */
/* --------------------------------------------------------------------- */

const LocaleData *jsIntlFindLocaleData(const char *locale)
{
    int i;
    for (i = 0; i < localeDataCount; i++) {
        if (!strcmp(localeDataTable[i].locale, locale))
            return &localeDataTable[i];
    }
    for (i = 0; i < localeDataCount; i++) {
        const char *p = localeDataTable[i].locale;
        int length = (int)strlen(p);
        if (!strncmp(locale, p, (size_t)length) && (locale[length] == '\0' || locale[length] == '-'))
            return &localeDataTable[i];
    }
    return &localeDataTable[0];
}

int jsIntlGetCurrencyDigits(const char *currency)
{
    if (!strcmp(currency, "JPY") || !strcmp(currency, "KRW") ||
        !strcmp(currency, "VND") || !strcmp(currency, "ISK"))
        return 0;
    if (!strcmp(currency, "CLF") || !strcmp(currency, "BHD") ||
        !strcmp(currency, "JOD") || !strcmp(currency, "KWD") ||
        !strcmp(currency, "OMR") || !strcmp(currency, "TND"))
        return 3;
    if (!strcmp(currency, "CLP") || !strcmp(currency, "KMF") ||
        !strcmp(currency, "GNF") || !strcmp(currency, "PYG") ||
        !strcmp(currency, "RWF"))
        return 0;
    return 2;
}

static int decodeLeb128(const uint8_t **pp)
{
    const uint8_t *p = *pp;
    int value = 0;
    int shift = 0;
    uint8_t b;
    do {
        b = *p++;
        value |= (b & 0x7f) << shift;
        shift += 7;
    } while (b & 0x80);
    *pp = p;
    return value;
}

const char *jsIntlGetCurrencySymbol(const char *currency, const char *locale)
{
    const LocaleData *ld = jsIntlFindLocaleData(locale);
    const uint8_t *p = localeCurrencyData + ld->currencyOffset;
    int i;
    for (i = 0; i < ld->numberCurrencies; i++) {
        int codeIndex = decodeLeb128(&p);
        int symbolIndex = decodeLeb128(&p);
        if (!strcmp(currencyCodeTable[codeIndex], currency))
            return currencySymbolTable[symbolIndex];
    }
    return currency;
}

/* --------------------------------------------------------------------- */
/* Locale callbacks registration                                         */
static int jsIntlGetStringLocaleLang(JSContext *context, int argumentCount, JSValueConst *argumentValues)
{
    char *canonical;
    int lang = 0;
    if (js_canonicalizeLocaleList_first(context, argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED, &canonical) < 0)
        return -1;
    if (!canonical)
        return 0;
    if (!strncasecmp(canonical, "tr", 2) || !strncasecmp(canonical, "az", 2))
        lang = 1; /* Turkish / Azeri */
    else if (!strncasecmp(canonical, "lt", 2))
        lang = 2; /* Lithuanian */
    jsFree(context, canonical);
    return lang;
}

/* --------------------------------------------------------------------- */

/* DisplayNames lookup in a zero-separated key\0value\0key\0value... pool */
const char *jsIntlFindDisplayName(const char *pool, const char *code)
{
    const char *p = pool;
    while (*p) {
        if (!strcmp(p, code))
            return p + strlen(p) + 1;
        p += strlen(p) + 1;
        p += strlen(p) + 1;
    }
    return NULL;
}

static void jsIntlSetLocaleCallbacks(JSContext *context)
{
    static JSLocaleCallbacks callbacks;
    memset(&callbacks, 0, sizeof(callbacks));
    callbacks.number_toLocaleString = js_intl_number_toLocaleString;
    callbacks.bigint_toLocaleString = js_intl_bigint_toLocaleString;
    callbacks.date_toLocaleString = js_intl_date_toLocaleString;
    callbacks.string_localeCompare = js_intl_string_localeCompare;
    callbacks.getStringLocaleLang = jsIntlGetStringLocaleLang;
    context->SetLocaleCallbacks(&callbacks);
}
