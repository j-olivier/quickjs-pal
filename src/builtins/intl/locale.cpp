/*
 * QuickJS Intl.Locale implementation (ECMA-402)
 */

#include <string.h>
#include <ctype.h>
#include <stdlib.h>

#include "internal.h"
#include "util/cutils.h"
#include "../temporal/temporal_private.h"
#include "intl_private.h"

static JSClassID jsLocaleClassId;

typedef struct {
    char *locale;
    char *baseName;
    char *language;
    char *script;
    char *region;
    char *variants;
    char *calendar;
    char *collation;
    char *hourCycle;
    char *numberingSystem;
    char *caseFirst;
    char *firstDayOfWeek;
    int numeric; /* -1 = undefined, 0 = false, 1 = true */
} JSLocaleData;

static void jsLocaleFinalizer(JSRuntime *runtime, JSValue value)
{
    JSLocaleData *s = (JSLocaleData*)JS_GetOpaque(value, jsLocaleClassId);
    if (s) {
# define FREE_FIELD(f) if (s->f) runtime->Free(s->f)
        FREE_FIELD(locale);
        FREE_FIELD(baseName);
        FREE_FIELD(language);
        FREE_FIELD(script);
        FREE_FIELD(region);
        FREE_FIELD(variants);
        FREE_FIELD(calendar);
        FREE_FIELD(collation);
        FREE_FIELD(hourCycle);
        FREE_FIELD(numberingSystem);
        FREE_FIELD(caseFirst);
        FREE_FIELD(firstDayOfWeek);
#undef FREE_FIELD
        runtime->Free(s);
    }
}

static JSClassDef jsLocaleClass = {
    "Locale",
    .finalizer = jsLocaleFinalizer,
};

/* --------------------------------------------------------------------- */
/* Locale subtag validation helpers                                      */
/* --------------------------------------------------------------------- */

static int isValidLanguageSubtag(const char *s)
{
    int length = (int)strlen(s);
    int i;
    if (length < 2 || length > 8) return 0;
    if (length == 4) return 0; /* 4-letter is script, not language */
    for (i = 0; i < length; i++)
        if (!isalpha((unsigned char)s[i])) return 0;
    return 1;
}

static int isValidScriptSubtag(const char *s)
{
    int length = (int)strlen(s);
    int i;
    if (length != 4) return 0;
    for (i = 0; i < length; i++)
        if (!isalpha((unsigned char)s[i])) return 0;
    return 1;
}

static int isValidRegionSubtag(const char *s)
{
    int length = (int)strlen(s);
    int i;
    if (length == 2) {
        for (i = 0; i < length; i++)
            if (!isalpha((unsigned char)s[i])) return 0;
        return 1;
    }
    if (length == 3) {
        for (i = 0; i < length; i++)
            if (!isdigit((unsigned char)s[i])) return 0;
        return 1;
    }
    return 0;
}

static int isValidVariantSubtag(const char *s)
{
    int length = (int)strlen(s);
    int i;
    if (length >= 5 && length <= 8) {
        for (i = 0; i < length; i++)
            if (!isalnum((unsigned char)s[i])) return 0;
        return 1;
    }
    if (length == 4) {
        if (!isdigit((unsigned char)s[0])) return 0;
        for (i = 1; i < 4; i++)
            if (!isalnum((unsigned char)s[i])) return 0;
        return 1;
    }
    return 0;
}

static void toTitleCase(char *s)
{
    if (s && s[0])
        s[0] = (char)toupper((unsigned char)s[0]);
    if (s) {
        int i;
        for (i = 1; s[i]; i++)
            s[i] = (char)tolower((unsigned char)s[i]);
    }
}

static void toUpperCase(char *s)
{
    int i;
    if (s) {
        for (i = 0; s[i]; i++)
            s[i] = (char)toupper((unsigned char)s[i]);
    }
}

static void toLowerCase(char *s)
{
    int i;
    if (s) {
        for (i = 0; s[i]; i++)
            s[i] = (char)tolower((unsigned char)s[i]);
    }
}

static int compareSubtagStrings(const void *a, const void *b)
{
    return strcmp(*(const char **)a, *(const char **)b);
}

/* Validate a Unicode locale "type" nonterminal: one or more 3-8 alphanum segments */
static int isValidType(const char *s)
{
    int length = (int)strlen(s);
    int i = 0;
    if (length == 0) return 0;
    while (i < length) {
        int seg_len = 0;
        while (i < length && s[i] != '-') {
            if (!isalnum((unsigned char)s[i])) return 0;
            seg_len++;
            i++;
        }
        if (seg_len < 3 || seg_len > 8) return 0;
        if (s[i] == '-') {
            i++;
            if (i >= length) return 0;
        }
    }
    return 1;
}

static int isValidHourCycle(const char *s)
{
    return !strcmp(s, "h11") || !strcmp(s, "h12") ||
           !strcmp(s, "h23") || !strcmp(s, "h24");
}

static int isValidCaseFirst(const char *s)
{
    return !strcmp(s, "upper") || !strcmp(s, "lower") || !strcmp(s, "false");
}

static const char *weekdayToUValue(const char *s)
{
    if (!strcasecmp(s, "0") || !strcasecmp(s, "7")) return "sun";
    if (!strcasecmp(s, "1")) return "mon";
    if (!strcasecmp(s, "2")) return "tue";
    if (!strcasecmp(s, "3")) return "wed";
    if (!strcasecmp(s, "4")) return "thu";
    if (!strcasecmp(s, "5")) return "fri";
    if (!strcasecmp(s, "6")) return "sat";
    return NULL;
}

/* --------------------------------------------------------------------- */
/* Locale option application                                             */
/* --------------------------------------------------------------------- */

typedef struct {
    char *key;
    char *value;
} UKeyword;

static int compareUkeyword(const void *a, const void *b)
{
    const UKeyword *ka = (const UKeyword*)a;
    const UKeyword *kb = (const UKeyword*)b;
    return strcmp(ka->key, kb->key);
}

static int localeFindUExtension(const char *tag, int *uStart, int *uEnd)
{
    int i = 0, length = (int)strlen(tag);
    int inExtension = 0;
    char extensionChar = 0;
    int sawOtherExtension = 0;
    *uStart = -1;
    *uEnd = -1;
    while (i < length) {
        int j = i;
        while (j < length && tag[j] != '-') j++;
        int slen = j - i;
        if (slen == 1 && isalpha((unsigned char)tag[i])) {
            if (inExtension && extensionChar == 'u' && *uStart >= 0) {
                *uEnd = i - 1;
                return 1;
            }
            extensionChar = tag[i];
            inExtension = 1;
            if (extensionChar == 'u' && !sawOtherExtension)
                *uStart = i;
            else
                sawOtherExtension = 1;
        }
        i = j + 1;
    }
    if (inExtension && extensionChar == 'u' && *uStart >= 0) {
        *uEnd = length;
        return 1;
    }
    return 0;
}

static const char *canonicalizeKeywordValue(const char *key, const char *value)
{
    if (!strcasecmp(key, "ca")) {
        if (!strcasecmp(value, "islamicc")) return "islamic-civil";
        if (!strcasecmp(value, "ethiopic-amete-alem")) return "ethioaa";
        if (!strcasecmp(value, "gregorian")) return "gregory";
    }
    return value;
}

/* CanonicalizeUValue (ecma402): ASCII-lowercase the value, then canonicalize
   it as a value of key per UTS35 Annex C. A value which canonicalizes to
   "true" is removed, i.e. the empty String is returned.
   Returns a newly allocated string. */
static char *canonicalizeUValue(JSContext *context, const char *key, const char *value)
{
    char *lower = context->Strdup(CString::FromNul(value, CSTRING_MAX_LEN));
    const char *canon;
    if (!lower)
        return NULL;
    toLowerCase(lower);
    canon = canonicalizeKeywordValue(key, lower);
    if (canon != lower) {
        jsFree(context, lower);
        lower = context->Strdup(CString::FromNul(canon, CSTRING_MAX_LEN));
        if (!lower)
            return NULL;
    }
    if (!strcmp(lower, "true")) {
        jsFree(context, lower);
        lower = context->Strdup(CSTR(""));
    }
    return lower;
}

static int localeParseUKeywords(JSContext *context, const char *uExtension, int uLength,
                                   UKeyword *keywords, int maximumKw,
                                   char **attributes)
{
    int i = 2; /* skip "u-" */
    int numberKw = 0;
    *attributes = NULL;
    while (i < uLength) {
        int j = i;
        while (j < uLength && uExtension[j] != '-') j++;
        int slen = j - i;
        if (slen == 2 && isalnum((unsigned char)uExtension[i]) &&
            isalpha((unsigned char)uExtension[i+1])) {
            /* keyword key */
            char key[3] = {uExtension[i], uExtension[i+1], '\0'};
            i = j + 1;
            /* read value(s) */
            int vstart = i;
            while (i < uLength) {
                int k = i;
                while (k < uLength && uExtension[k] != '-') k++;
                int vlen = k - i;
                if (vlen == 2 && isalpha((unsigned char)uExtension[i]) &&
                    (isalpha((unsigned char)uExtension[i+1]) || isdigit((unsigned char)uExtension[i+1])))
                    break; /* next keyword key */
                i = k + 1;
            }
            {
                int k;
                int alreadySeen = 0;
                for (k = 0; k < numberKw; k++) {
                    if (!strcmp(keywords[k].key, key)) {
                        alreadySeen = 1;
                        break;
                    }
                }
                if (!alreadySeen && numberKw < maximumKw) {
                    keywords[numberKw].key = context->Strdup(CString::FromNul(key, CSTRING_MAX_LEN));
                    {
                        int vlen = i - vstart - (i < uLength ? 1 : 0);
                        if (vlen < 0) vlen = 0;
                        if (vlen > 0 && uExtension[vstart + vlen - 1] == '-') vlen--;
                        keywords[numberKw].value = (char*)jsMalloc(context, (size_t)vlen + 1);
                        if (keywords[numberKw].value) {
                            const char *cval;
                            memcpy(keywords[numberKw].value, uExtension + vstart, (size_t)vlen);
                            keywords[numberKw].value[vlen] = '\0';
                            cval = canonicalizeKeywordValue(key, keywords[numberKw].value);
                            if (cval != keywords[numberKw].value) {
                                jsFree(context, keywords[numberKw].value);
                                keywords[numberKw].value = context->Strdup(CString::FromNul(cval, CSTRING_MAX_LEN));
                            }
                        }
                    }
                    numberKw++;
                }
            }
        } else if (slen >= 3 && slen <= 8) {
            /* attribute */
            int alen = j - i;
            if (!*attributes) {
                *attributes = (char*)jsMalloc(context, (size_t)alen + 1);
                if (*attributes) {
                    memcpy(*attributes, uExtension + i, (size_t)alen);
                    (*attributes)[alen] = '\0';
                }
            } else {
                int old_len = (int)strlen(*attributes);
                char *newAttribute = (char*)jsMalloc(context, (size_t)old_len + 1 + (size_t)alen + 1);
                if (newAttribute) {
                    memcpy(newAttribute, *attributes, (size_t)old_len);
                    newAttribute[old_len] = '-';
                    memcpy(newAttribute + old_len + 1, uExtension + i, (size_t)alen);
                    newAttribute[old_len + 1 + alen] = '\0';
                    jsFree(context, *attributes);
                    *attributes = newAttribute;
                }
            }
            i = j + 1;
        } else {
            i = j + 1;
        }
    }
    return numberKw;
}

/* Manual split of base name by '-' without strtok */
static int localeSplitSubtags(char *buffer, char **subtags, int maximumSubtags)
{
    int n = 0;
    char *p = buffer;
    while (*p && n < maximumSubtags) {
        char *start = p;
        while (*p && *p != '-') p++;
        subtags[n] = start;
        n++;
        if (*p == '-') {
            *p = '\0';
            p++;
        }
    }
    return n;
}

static char *localeBuildLocaleFromOptions(JSContext *context, const char *canonical,
                                               JSValueConst options, JSLocaleData *out)
{
    DynBuf db;
    char *baseName = NULL;
    char *result = NULL;
    char *language = NULL, *script = NULL, *region = NULL, *variants = NULL;
    char *uExtensionString = NULL;
    char *uAttributes = NULL;
    char *extensionSuffix = NULL;
    char *subtags[16];
    int nSubtags = 0;
    UKeyword uKeywords[16];
    int numberUKeywords = 0;
    int uStart = -1, uEnd = -1;
    int i, hasU = 0;
    JSValue value;
    const char *str;

    jsIntlDynamicBufferInitialize(context, &db);

    memset(out, 0, sizeof(*out));
    out->numeric = -1;
    memset(uKeywords, 0, sizeof(uKeywords));

    /* 1. Extract base name and existing u-extension */
    hasU = localeFindUExtension(canonical, &uStart, &uEnd);
    if (hasU) {
        baseName = (char*)jsMalloc(context, (size_t)uStart);
        if (baseName) {
            memcpy(baseName, canonical, (size_t)uStart - 1);
            baseName[uStart - 1] = '\0';
        }
        uExtensionString = (char*)jsMalloc(context, (size_t)(uEnd - uStart) + 1);
        if (uExtensionString) {
            memcpy(uExtensionString, canonical + uStart, (size_t)(uEnd - uStart));
            uExtensionString[uEnd - uStart] = '\0';
        }
        if (uExtensionString)
            numberUKeywords = localeParseUKeywords(context, uExtensionString, (int)strlen(uExtensionString),
                                                      uKeywords, 16, &uAttributes);
    } else {
        baseName = context->Strdup(CString::FromNul(canonical, CSTRING_MAX_LEN));
    }

    if (!baseName)
        goto fail;

    /* 2. Parse baseName into components and set defaults */
    {
        char buffer[256];
        int index;
        int extensionStart = -1;
        pstrcpy(buffer, sizeof(buffer), baseName);
        nSubtags = localeSplitSubtags(buffer, subtags, 16);
        for (i = 0; i < nSubtags; i++)
            subtags[i] = context->Strdup(CString::FromNul(subtags[i], CSTRING_MAX_LEN));
        /* find first extension singleton (length 1 alpha) */
        for (i = 1; i < nSubtags; i++) {
            if (strlen(subtags[i]) == 1 && isalpha((unsigned char)subtags[i][0])) {
                extensionStart = i;
                break;
            }
        }
        /* Save extension suffix from canonical */
        if (extensionStart >= 0 && !hasU) {
            /* find position of first extension in canonical */
            int canonLength = (int)strlen(canonical);
            int position = 0, subtagIndex = 0;
            while (position < canonLength && subtagIndex < extensionStart) {
                int dash = position;
                while (dash < canonLength && canonical[dash] != '-') dash++;
                subtagIndex++;
                position = dash + 1;
            }
            if (position <= canonLength) {
                extensionSuffix = context->Strdup(CString::FromNul(canonical + position - 1, CSTRING_MAX_LEN)); /* include leading dash */
            }
        }
        if (nSubtags > 0) language = context->Strdup(CString::FromNul(subtags[0], CSTRING_MAX_LEN));
        index = 1;
        if (index < nSubtags && (extensionStart < 0 || index < extensionStart) && strlen(subtags[index]) == 4 &&
            isalpha((unsigned char)subtags[index][0]) &&
            isalpha((unsigned char)subtags[index][1]) &&
            isalpha((unsigned char)subtags[index][2]) &&
            isalpha((unsigned char)subtags[index][3])) {
            script = context->Strdup(CString::FromNul(subtags[index], CSTRING_MAX_LEN));
            toTitleCase(script);
            index++;
        }
        if (index < nSubtags && (extensionStart < 0 || index < extensionStart) && (strlen(subtags[index]) == 2 || strlen(subtags[index]) == 3)) {
            int isRegion = 1;
            int j;
            for (j = 0; j < (int)strlen(subtags[index]); j++) {
                if (strlen(subtags[index]) == 2 && !isalpha((unsigned char)subtags[index][j])) isRegion = 0;
                if (strlen(subtags[index]) == 3 && !isdigit((unsigned char)subtags[index][j])) isRegion = 0;
            }
            if (isRegion) {
                region = context->Strdup(CString::FromNul(subtags[index], CSTRING_MAX_LEN));
                toUpperCase(region);
                index++;
            }
        }
        if (index < nSubtags && (extensionStart < 0 || index < extensionStart)) {
            int vlen = 0;
            int j;
            int numberVariants = extensionStart < 0 ? nSubtags - index : extensionStart - index;
            /* sort variants lexicographically */
            if (numberVariants > 1)
                qsort(&subtags[index], (size_t)numberVariants, sizeof(char *), compareSubtagStrings);
            for (j = index; j < index + numberVariants; j++) vlen += (int)strlen(subtags[j]) + 1;
            variants = (char*)jsMalloc(context, (size_t)vlen);
            if (variants) {
                variants[0] = '\0';
                for (j = index; j < index + numberVariants; j++) {
                    if (j > index) pstrcat(variants, vlen, "-");
                    pstrcat(variants, vlen, subtags[j]);
                }
                toLowerCase(variants);
            }
        }
        for (i = 0; i < nSubtags; i++)
            jsFree(context, subtags[i]);
        nSubtags = 0;
    }

    /* 3. Read language option */
    value = context->GetPropertyStr(options, CSTR("language"));
    if (JS_IsException(value)) goto fail;
    if (!JS_IsUndefined(value)) {
        str = context->ToCStringNZ(value);
        context->FreeValue(value);
        if (!str) goto fail;
        if (!isValidLanguageSubtag(str)) {
            context->FreeCString(str);
            context->ThrowRangeError("invalid language subtag");
            goto fail;
        }
        jsFree(context, language);
        language = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
        context->FreeCString(str);
    }

    /* 4. Read script option */
    value = context->GetPropertyStr(options, CSTR("script"));
    if (JS_IsException(value)) goto fail;
    if (!JS_IsUndefined(value)) {
        str = context->ToCStringNZ(value);
        context->FreeValue(value);
        if (!str) goto fail;
        if (!isValidScriptSubtag(str)) {
            context->FreeCString(str);
            context->ThrowRangeError("invalid script subtag");
            goto fail;
        }
        jsFree(context, script);
        script = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
        toTitleCase(script);
        context->FreeCString(str);
    }

    /* 5. Read region option */
    value = context->GetPropertyStr(options, CSTR("region"));
    if (JS_IsException(value)) goto fail;
    if (!JS_IsUndefined(value)) {
        str = context->ToCStringNZ(value);
        context->FreeValue(value);
        if (!str) goto fail;
        if (!isValidRegionSubtag(str)) {
            context->FreeCString(str);
            context->ThrowRangeError("invalid region subtag");
            goto fail;
        }
        jsFree(context, region);
        region = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
        toUpperCase(region);
        context->FreeCString(str);
    }

    /* 6. Read variants option */
    value = context->GetPropertyStr(options, CSTR("variants"));
    if (JS_IsException(value)) goto fail;
    if (!JS_IsUndefined(value)) {
        str = context->ToCStringNZ(value);
        context->FreeValue(value);
        if (!str) goto fail;
        if (strlen(str) == 0) {
            context->FreeCString(str);
            context->ThrowRangeError("invalid variants");
            goto fail;
        }
        {
            char vbuf[256];
            char *vsubtags[16];
            int vn;
            pstrcpy(vbuf, sizeof(vbuf), str);
            vn = localeSplitSubtags(vbuf, vsubtags, 16);
            {
                int dashCount = 0;
                for (i = 0; str[i]; i++) if (str[i] == '-') dashCount++;
                if ((vn == 0 && dashCount > 0) || (vn > 0 && dashCount != vn - 1)) {
                    context->FreeCString(str);
                    context->ThrowRangeError("invalid variant subtag");
                    goto fail;
                }
            }
            for (i = 0; i < vn; i++) {
                if (!isValidVariantSubtag(vsubtags[i])) {
                    context->FreeCString(str);
                    context->ThrowRangeError("invalid variant subtag");
                    goto fail;
                }
            }
            /* check duplicates (case-insensitive) */
            for (i = 0; i < vn; i++) {
                int j;
                for (j = i + 1; j < vn; j++) {
                    if (!strcasecmp(vsubtags[i], vsubtags[j])) {
                        context->FreeCString(str);
                        context->ThrowRangeError("duplicate variant subtag");
                        goto fail;
                    }
                }
            }
            /* sort variants lexicographically */
            qsort(vsubtags, (size_t)vn, sizeof(char *), compareSubtagStrings);
            {
                int j, vlen = 0;
                for (j = 0; j < vn; j++) vlen += (int)strlen(vsubtags[j]) + 1;
                jsFree(context, variants);
                variants = (char*)jsMalloc(context, (size_t)vlen);
                if (variants) {
                    variants[0] = '\0';
                    for (j = 0; j < vn; j++) {
                        if (j > 0) pstrcat(variants, vlen, "-");
                        pstrcat(variants, vlen, vsubtags[j]);
                    }
                    toLowerCase(variants);
                }
            }
        }
        context->FreeCString(str);
    }

    /* 7. Rebuild baseName */
    if (language) dynamicBufferPutstr(&db, language);
    if (script) {
        dynamicBufferPutc(&db, (uint8_t)'-');
        dynamicBufferPutstr(&db, script);
    }
    if (region) {
        dynamicBufferPutc(&db, (uint8_t)'-');
        dynamicBufferPutstr(&db, region);
    }
    if (variants) {
        dynamicBufferPutc(&db, (uint8_t)'-');
        dynamicBufferPutstr(&db, variants);
    }
    dynamicBufferPutc(&db, '\0');
    {
        char *newBase = context->Strdup(CString::FromNul((const char *)db.buffer, CSTRING_MAX_LEN));
        jsFree(context, baseName);
        baseName = newBase;
    }
    db.size = 0;

    /* 8. Read and validate unicode extension options */
    {
        /* calendar */
        value = context->GetPropertyStr(options, CSTR("calendar"));
        if (JS_IsException(value)) goto fail;
        if (!JS_IsUndefined(value)) {
            str = context->ToCStringNZ(value);
context->FreeValue(value);
if (!str) goto fail;
            if (!isValidType(str)) {
                context->FreeCString(str);
                context->ThrowRangeError("invalid calendar");
                goto fail;
            }
            {
                const char *calendarValueRaw = canonicalizeKeywordValue("ca", str);
                char *calendarValue = canonicalizeUValue(context, "ca", calendarValueRaw);
                if (!calendarValue) {
                    context->FreeCString(str);
                    goto fail;
                }
                /* replace or add keyword */
                for (i = 0; i < numberUKeywords; i++) {
                    if (!strcmp(uKeywords[i].key, "ca")) {
                        jsFree(context, uKeywords[i].value);
                        uKeywords[i].value = context->Strdup(CString::FromNul(calendarValue, CSTRING_MAX_LEN));
                        break;
                    }
                }
                if (i == numberUKeywords && numberUKeywords < 16) {
                    uKeywords[numberUKeywords].key = context->Strdup(CSTR("ca"));
                    uKeywords[numberUKeywords].value = context->Strdup(CString::FromNul(calendarValue, CSTRING_MAX_LEN));
                    numberUKeywords++;
                }
                jsFree(context, out->calendar);
                out->calendar = context->Strdup(CString::FromNul(calendarValue, CSTRING_MAX_LEN));
                jsFree(context, calendarValue);
                context->FreeCString(str);
            }
        }

        /* collation */
        value = context->GetPropertyStr(options, CSTR("collation"));
        if (JS_IsException(value)) goto fail;
        if (!JS_IsUndefined(value)) {
            str = context->ToCStringNZ(value);
context->FreeValue(value);
if (!str) goto fail;
            if (!isValidType(str)) {
                context->FreeCString(str);
                context->ThrowRangeError("invalid collation");
                goto fail;
            }
            if (!isValidType(str)) {
                context->FreeCString(str);
                context->ThrowRangeError("invalid collation");
                goto fail;
            }
            {
                char *coValue = canonicalizeUValue(context, "co", str);
                if (!coValue) {
                    context->FreeCString(str);
                    goto fail;
                }
                for (i = 0; i < numberUKeywords; i++) {
                    if (!strcmp(uKeywords[i].key, "co")) {
                        jsFree(context, uKeywords[i].value);
                        uKeywords[i].value = context->Strdup(CString::FromNul(coValue, CSTRING_MAX_LEN));
                        break;
                    }
                }
                if (i == numberUKeywords && numberUKeywords < 16) {
                    uKeywords[numberUKeywords].key = context->Strdup(CSTR("co"));
                    uKeywords[numberUKeywords].value = context->Strdup(CString::FromNul(coValue, CSTRING_MAX_LEN));
                    numberUKeywords++;
                }
                jsFree(context, out->collation);
                out->collation = context->Strdup(CString::FromNul(coValue, CSTRING_MAX_LEN));
                jsFree(context, coValue);
            }
            context->FreeCString(str);
        }

        /* firstDayOfWeek */
        value = context->GetPropertyStr(options, CSTR("firstDayOfWeek"));
        if (JS_IsException(value)) goto fail;
        if (!JS_IsUndefined(value)) {
            str = context->ToCStringNZ(value);
context->FreeValue(value);
if (!str) goto fail;
            {
                const char *fwValue = weekdayToUValue(str);
                char *fwCanon = NULL;
                if (!fwValue) {
                    /* not a weekday name, validate as type */
                    if (!isValidType(str)) {
                        context->FreeCString(str);
                        context->ThrowRangeError("invalid firstDayOfWeek");
                        goto fail;
                    }
                    fwCanon = canonicalizeUValue(context, "fw", str);
                    if (!fwCanon) {
                        context->FreeCString(str);
                        goto fail;
                    }
                    fwValue = fwCanon;
                }
                for (i = 0; i < numberUKeywords; i++) {
                    if (!strcmp(uKeywords[i].key, "fw")) {
                        jsFree(context, uKeywords[i].value);
                        uKeywords[i].value = context->Strdup(CString::FromNul(fwValue, CSTRING_MAX_LEN));
                        break;
                    }
                }
                if (i == numberUKeywords && numberUKeywords < 16) {
                    uKeywords[numberUKeywords].key = context->Strdup(CSTR("fw"));
                    uKeywords[numberUKeywords].value = context->Strdup(CString::FromNul(fwValue, CSTRING_MAX_LEN));
                    numberUKeywords++;
                }
                jsFree(context, out->firstDayOfWeek);
                out->firstDayOfWeek = context->Strdup(CString::FromNul(fwValue, CSTRING_MAX_LEN));
                jsFree(context, fwCanon);
            }
            context->FreeCString(str);
        }

        /* hourCycle */
        value = context->GetPropertyStr(options, CSTR("hourCycle"));
        if (JS_IsException(value)) goto fail;
        if (!JS_IsUndefined(value)) {
            str = context->ToCStringNZ(value);
context->FreeValue(value);
if (!str) goto fail;
            if (!isValidHourCycle(str)) {
                context->FreeCString(str);
                context->ThrowRangeError("invalid hourCycle");
                goto fail;
            }
            for (i = 0; i < numberUKeywords; i++) {
                if (!strcmp(uKeywords[i].key, "hc")) {
                    jsFree(context, uKeywords[i].value);
                    uKeywords[i].value = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
                    break;
                }
            }
            if (i == numberUKeywords && numberUKeywords < 16) {
                uKeywords[numberUKeywords].key = context->Strdup(CSTR("hc"));
                uKeywords[numberUKeywords].value = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
                numberUKeywords++;
            }
            out->hourCycle = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
            context->FreeCString(str);
        }

        /* caseFirst */
        value = context->GetPropertyStr(options, CSTR("caseFirst"));
        if (JS_IsException(value)) goto fail;
        if (!JS_IsUndefined(value)) {
            str = context->ToCStringNZ(value);
context->FreeValue(value);
if (!str) goto fail;
            if (!isValidCaseFirst(str)) {
                context->FreeCString(str);
                context->ThrowRangeError("invalid caseFirst");
                goto fail;
            }
            for (i = 0; i < numberUKeywords; i++) {
                if (!strcmp(uKeywords[i].key, "kf")) {
                    jsFree(context, uKeywords[i].value);
                    uKeywords[i].value = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
                    break;
                }
            }
            if (i == numberUKeywords && numberUKeywords < 16) {
                uKeywords[numberUKeywords].key = context->Strdup(CSTR("kf"));
                uKeywords[numberUKeywords].value = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
                numberUKeywords++;
            }
            out->caseFirst = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
            context->FreeCString(str);
        }

        /* numeric */
        value = context->GetPropertyStr(options, CSTR("numeric"));
        if (JS_IsException(value)) goto fail;
        if (!JS_IsUndefined(value)) {
            int boolValue = context->ToBool(value);
            context->FreeValue(value);
            {
                const char *numberString = boolValue ? "true" : "false";
                for (i = 0; i < numberUKeywords; i++) {
                    if (!strcmp(uKeywords[i].key, "kn")) {
                        jsFree(context, uKeywords[i].value);
                        uKeywords[i].value = context->Strdup(CString::FromNul(numberString, CSTRING_MAX_LEN));
                        break;
                    }
                }
                if (i == numberUKeywords && numberUKeywords < 16) {
                    uKeywords[numberUKeywords].key = context->Strdup(CSTR("kn"));
                    uKeywords[numberUKeywords].value = context->Strdup(CString::FromNul(numberString, CSTRING_MAX_LEN));
                    numberUKeywords++;
                }
                out->numeric = boolValue;
            }
        }

        /* numberingSystem */
        value = context->GetPropertyStr(options, CSTR("numberingSystem"));
        if (JS_IsException(value)) goto fail;
        if (!JS_IsUndefined(value)) {
            str = context->ToCStringNZ(value);
context->FreeValue(value);
if (!str) goto fail;
            if (!isValidType(str)) {
                context->FreeCString(str);
                context->ThrowRangeError("invalid numberingSystem");
                goto fail;
            }
            if (!isValidType(str)) {
                context->FreeCString(str);
                context->ThrowRangeError("invalid numberingSystem");
                goto fail;
            }
            {
                char *nuValue = canonicalizeUValue(context, "nu", str);
                if (!nuValue) {
                    context->FreeCString(str);
                    goto fail;
                }
                for (i = 0; i < numberUKeywords; i++) {
                    if (!strcmp(uKeywords[i].key, "nu")) {
                        jsFree(context, uKeywords[i].value);
                        uKeywords[i].value = context->Strdup(CString::FromNul(nuValue, CSTRING_MAX_LEN));
                        break;
                    }
                }
                if (i == numberUKeywords && numberUKeywords < 16) {
                    uKeywords[numberUKeywords].key = context->Strdup(CSTR("nu"));
                    uKeywords[numberUKeywords].value = context->Strdup(CString::FromNul(nuValue, CSTRING_MAX_LEN));
                    numberUKeywords++;
                }
                jsFree(context, out->numberingSystem);
                out->numberingSystem = context->Strdup(CString::FromNul(nuValue, CSTRING_MAX_LEN));
                jsFree(context, nuValue);
            }
            context->FreeCString(str);
        }
    }

    /* 9. Extract values from existing u-extension for slots not set by options */
    for (i = 0; i < numberUKeywords; i++) {
        if (!out->calendar && !strcmp(uKeywords[i].key, "ca"))
            out->calendar = context->Strdup(CString::FromNul(uKeywords[i].value, CSTRING_MAX_LEN));
        if (!out->collation && !strcmp(uKeywords[i].key, "co"))
            out->collation = context->Strdup(CString::FromNul(uKeywords[i].value, CSTRING_MAX_LEN));
        if (!out->firstDayOfWeek && !strcmp(uKeywords[i].key, "fw"))
            out->firstDayOfWeek = context->Strdup(CString::FromNul(uKeywords[i].value, CSTRING_MAX_LEN));
        if (!out->hourCycle && !strcmp(uKeywords[i].key, "hc"))
            out->hourCycle = context->Strdup(CString::FromNul(uKeywords[i].value, CSTRING_MAX_LEN));
        if (!out->caseFirst && !strcmp(uKeywords[i].key, "kf")) {
            if (!strcmp(uKeywords[i].value, "true") || uKeywords[i].value[0] == '\0')
                out->caseFirst = context->Strdup(CSTR(""));
            else
                out->caseFirst = context->Strdup(CString::FromNul(uKeywords[i].value, CSTRING_MAX_LEN));
        }
        if (out->numeric < 0 && !strcmp(uKeywords[i].key, "kn")) {
            if (!strcmp(uKeywords[i].value, "true") || uKeywords[i].value[0] == '\0')
                out->numeric = 1;
            else
                out->numeric = 0;
        }
        if (!out->numberingSystem && !strcmp(uKeywords[i].key, "nu"))
            out->numberingSystem = context->Strdup(CString::FromNul(uKeywords[i].value, CSTRING_MAX_LEN));
    }
    /* Default numeric to false when kn keyword is absent */
    if (out->numeric < 0)
        out->numeric = 0;

    /* 10. Rebuild full locale string: baseName + other extensions + u-extension */
    dynamicBufferPutstr(&db, baseName);

    /* Append non-u extensions from original locale */
    if (hasU) {
        /* extensions before u */
        if (uStart > 0) {
            int beforeU = 0;
            /* find start of first extension in canonical */
            for (i = 0; canonical[i]; i++) {
                if (canonical[i] == '-' && canonical[i+1] && strlen(canonical+i+1) == 1 &&
                    isalpha((unsigned char)canonical[i+1])) {
                    beforeU = i;
                    break;
                }
            }
            if (beforeU > 0 && beforeU < uStart) {
                dynamicBufferPutc(&db, (uint8_t)'-');
                dynamicBufferPut(&db, (const uint8_t *)(canonical + beforeU + 1), (size_t)(uStart - beforeU - 2));
            }
        }
    }

    /* Sort u-extension keywords alphabetically by key */
    if (numberUKeywords > 1) {
        qsort(uKeywords, (size_t)numberUKeywords, sizeof(UKeyword), compareUkeyword);
    }
    /* Sort u-extension attributes alphabetically */
    if (uAttributes && uAttributes[0]) {
        char attributeBuffer[256];
        char *attributeSubtags[16];
        int attributeN;
        pstrcpy(attributeBuffer, sizeof(attributeBuffer), uAttributes);
        attributeN = localeSplitSubtags(attributeBuffer, attributeSubtags, 16);
        if (attributeN > 1) {
            int alen = 0;
            qsort(attributeSubtags, (size_t)attributeN, sizeof(char *), compareSubtagStrings);
            for (i = 0; i < attributeN; i++) alen += (int)strlen(attributeSubtags[i]) + 1;
            {
                char *newAttribute = (char*)jsMalloc(context, (size_t)alen);
                if (newAttribute) {
                    newAttribute[0] = '\0';
                    for (i = 0; i < attributeN; i++) {
                        if (i > 0) pstrcat(newAttribute, alen, "-");
                        pstrcat(newAttribute, alen, attributeSubtags[i]);
                    }
                    jsFree(context, uAttributes);
                    uAttributes = newAttribute;
                }
            }
        }
    }

    /* Build u-extension */
    if (numberUKeywords > 0 || uAttributes) {
        dynamicBufferPutc(&db, (uint8_t)'-');
        dynamicBufferPutc(&db, 'u');
        if (uAttributes && uAttributes[0]) {
            dynamicBufferPutc(&db, (uint8_t)'-');
            dynamicBufferPutstr(&db, uAttributes);
        }
        for (i = 0; i < numberUKeywords; i++) {
            dynamicBufferPutc(&db, (uint8_t)'-');
            dynamicBufferPutstr(&db, uKeywords[i].key);
            if (uKeywords[i].value && uKeywords[i].value[0] &&
                strcmp(uKeywords[i].value, "true") != 0) {
                dynamicBufferPutc(&db, (uint8_t)'-');
                dynamicBufferPutstr(&db, uKeywords[i].value);
            }
        }
    }

    /* Append extensions after u */
    if (hasU && uEnd < (int)strlen(canonical)) {
        dynamicBufferPut(&db, (const uint8_t *)(canonical + uEnd), strlen(canonical) - (size_t)uEnd);
    }
    /* Append non-u extensions from canonical */
    if (extensionSuffix && extensionSuffix[0]) {
        dynamicBufferPutstr(&db, extensionSuffix);
    }

    dynamicBufferPutc(&db, '\0');
    if (dynamicBufferError(&db))
        goto fail;
    result = context->Strdup(CString::FromNul((const char *)db.buffer, CSTRING_MAX_LEN));

    /* Re-canonicalize the rebuilt locale (ApplyOptionsToTag step 13) */
    {
        char *canonicalized = canonicalizeLocale(context, result);
        if (canonicalized) {
            jsFree(context, result);
            result = canonicalized;
            /* Re-extract baseName and components from re-canonicalized result */
            {
                int newUStart = 0, newUEnd = 0;
                localeFindUExtension(result, &newUStart, &newUEnd);
                if (newUStart > 0) {
                    char *newBase = (char*)jsMalloc(context, (size_t)newUStart);
                    if (newBase) {
                        memcpy(newBase, result, (size_t)(newUStart - 1));
                        newBase[newUStart - 1] = '\0';
                        jsFree(context, baseName);
                        baseName = newBase;
                    }
                } else {
                    char *newBase = context->Strdup(CString::FromNul(result, CSTRING_MAX_LEN));
                    if (newBase) {
                        jsFree(context, baseName);
                        baseName = newBase;
                    }
                }
                /* Re-parse baseName components */
                jsFree(context, language);
                jsFree(context, script);
                jsFree(context, region);
                jsFree(context, variants);
                language = NULL; script = NULL; region = NULL; variants = NULL;
                {
                    char buf2[256];
                    char *subtags2[16];
                    int n2, index;
                    pstrcpy(buf2, sizeof(buf2), baseName);
                    n2 = localeSplitSubtags(buf2, subtags2, 16);
                    if (n2 > 0) language = context->Strdup(CString::FromNul(subtags2[0], CSTRING_MAX_LEN));
                    index = 1;
                    if (index < n2 && strlen(subtags2[index]) == 4 &&
                        isalpha((unsigned char)subtags2[index][0]) &&
                        isalpha((unsigned char)subtags2[index][1]) &&
                        isalpha((unsigned char)subtags2[index][2]) &&
                        isalpha((unsigned char)subtags2[index][3])) {
                        script = context->Strdup(CString::FromNul(subtags2[index], CSTRING_MAX_LEN));
                        toTitleCase(script);
                        index++;
                    }
                    if (index < n2 && (strlen(subtags2[index]) == 2 || strlen(subtags2[index]) == 3)) {
                        int is_reg = 1;
                        int j;
                        for (j = 0; j < (int)strlen(subtags2[index]); j++) {
                            if (strlen(subtags2[index]) == 2 && !isalpha((unsigned char)subtags2[index][j])) is_reg = 0;
                            if (strlen(subtags2[index]) == 3 && !isdigit((unsigned char)subtags2[index][j])) is_reg = 0;
                        }
                        if (is_reg) {
                            region = context->Strdup(CString::FromNul(subtags2[index], CSTRING_MAX_LEN));
                            toUpperCase(region);
                            index++;
                        }
                    }
                    if (index < n2) {
                        int j, vlen = 0;
                        qsort(&subtags2[index], (size_t)(n2 - index), sizeof(char *), compareSubtagStrings);
                        for (j = index; j < n2; j++) vlen += (int)strlen(subtags2[j]) + 1;
                        variants = (char*)jsMalloc(context, (size_t)vlen);
                        if (variants) {
                            variants[0] = '\0';
                            for (j = index; j < n2; j++) {
                                if (j > index) pstrcat(variants, vlen, "-");
                                pstrcat(variants, vlen, subtags2[j]);
                            }
                            toLowerCase(variants);
                        }
                    }
                }
            }
        }
    }

    /* 11. Set remaining internal slots */
    out->locale = result;
    out->baseName = baseName;
    out->language = language;
    out->script = script;
    out->region = region;
    out->variants = variants;

    /* cleanup temporaries */
    jsFree(context, extensionSuffix);
    jsFree(context, uAttributes);
    jsFree(context, uExtensionString);
    for (i = 0; i < numberUKeywords; i++) {
        jsFree(context, uKeywords[i].key);
        jsFree(context, uKeywords[i].value);
    }
    dynamicBufferFree(&db);

    return result;

fail:
    for (i = 0; i < nSubtags; i++)
        jsFree(context, subtags[i]);
    jsFree(context, language);
    jsFree(context, script);
    jsFree(context, region);
    jsFree(context, variants);
    jsFree(context, baseName);
    jsFree(context, uAttributes);
    jsFree(context, uExtensionString);
    jsFree(context, extensionSuffix);
    for (i = 0; i < numberUKeywords; i++) {
        jsFree(context, uKeywords[i].key);
        jsFree(context, uKeywords[i].value);
    }
    dynamicBufferFree(&db);
    return NULL;
}

/* --------------------------------------------------------------------- */
/* Locale object detection                                               */
/* --------------------------------------------------------------------- */

JSValue jsLocaleGetLocaleString(JSContext *context, JSValueConst value)
{
    JSLocaleData *s = (JSLocaleData*)JS_GetOpaque(value, jsLocaleClassId);
    if (s)
        return context->NewString(CString::FromNul(s->locale, CSTRING_MAX_LEN));
    return JS_UNDEFINED;
}

/* --------------------------------------------------------------------- */
/* Intl.Locale constructor                                               */
/* --------------------------------------------------------------------- */

static JSValue jsLocaleConstructor(JSContext *context, JSValueConst new_target,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSValue object = JS_UNDEFINED;
    JSLocaleData *s = NULL;
    const char *tag = "und";
    JSValue options = JS_UNDEFINED;
    char *canonical = NULL;

    /* Step 8: If tag is not a String and not an Object, throw TypeError */
    if (argumentCount == 0 || (!JS_IsString(argumentValues[0]) && !JS_IsObject(argumentValues[0]))) {
        context->ThrowTypeError("tag must be a string or object");
        return JS_EXCEPTION;
    }
    if (JS_IsObject(argumentValues[0])) {
        /* Step 9: If tag has [[InitializedLocale]], use tag.[[Locale]] */
        JSValue locString = jsLocaleGetLocaleString(context, argumentValues[0]);
        if (JS_IsException(locString))
            return JS_EXCEPTION;
        if (!JS_IsUndefined(locString)) {
            tag = context->ToCStringNZ(locString);
            context->FreeValue(locString);
            if (!tag)
                return JS_EXCEPTION;
        } else {
            /* Step 10: Else, let tag be ? ToString(tag) */
            tag = context->ToCStringNZ(argumentValues[0]);
            if (!tag)
                return JS_EXCEPTION;
        }
    } else {
        tag = context->ToCStringNZ(argumentValues[0]);
        if (!tag)
            return JS_EXCEPTION;
    }

    /* Step 11: Coerce options to object */
    options = jsIntlGetOptionsObject(context, argumentCount > 1 ? argumentValues[1] : JS_UNDEFINED);
    if (JS_IsException(options))
        goto fail;

    /* Step 12: If IsWellFormedLanguageTag(tag) is false, throw RangeError */
    if (!isWellformedLanguageTag(tag)) {
        context->ThrowRangeError("invalid language tag");
        goto fail;
    }

    /* Step 13: CanonicalizeUnicodeLocaleId */
    canonical = canonicalizeLocale(context, tag);
    if (!canonical)
        goto fail;

    /* Apply options: UpdateLanguageId + MakeLocaleRecord */
    s = (JSLocaleData*)jsMallocz(context, sizeof(*s));
    if (!s)
        goto fail;
    s->numeric = -1;

    {
        char *newLocale = localeBuildLocaleFromOptions(context, canonical, options, s);
        context->FreeValue(options);
        options = JS_UNDEFINED;
        if (!newLocale) {
            /* exception already thrown */
            goto fail;
        }
        jsFree(context, canonical);
        canonical = NULL;
    }

    object = context->CreateFromConstructor(new_target, jsLocaleClassId);
    if (JS_IsException(object))
        goto fail;

    JS_SetOpaque(object, s);

    context->FreeCString(tag);
    return object;

fail:
    context->FreeCString(tag);
    context->FreeValue(options);
    jsFree(context, canonical);
    if (s) {
        jsLocaleFinalizer(context->GetRuntime(), JS_UNDEFINED);
        /* Note: js_locale_finalizer needs a JSValue to get opaque, but we don't have one.
         * We'll free manually. */
# define FREE_FIELD(f) if (s->f) jsFree(context, s->f)
        FREE_FIELD(locale);
        FREE_FIELD(baseName);
        FREE_FIELD(language);
        FREE_FIELD(script);
        FREE_FIELD(region);
        FREE_FIELD(variants);
        FREE_FIELD(calendar);
        FREE_FIELD(collation);
        FREE_FIELD(hourCycle);
        FREE_FIELD(numberingSystem);
        FREE_FIELD(caseFirst);
        FREE_FIELD(firstDayOfWeek);
# undef FREE_FIELD
        jsFree(context, s);
    }
    context->FreeValue(object);
    return JS_EXCEPTION;
}

/* --------------------------------------------------------------------- */
/* Intl.Locale prototype getters                                         */
/* --------------------------------------------------------------------- */

static JSValue jsLocaleGetLanguage(JSContext *context, JSValueConst thisValue)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    if (!s)
        return JS_EXCEPTION;
    if (s->language)
        return context->NewString(CString::FromNul(s->language, CSTRING_MAX_LEN));
    return JS_UNDEFINED;
}

static JSValue jsLocaleGetScript(JSContext *context, JSValueConst thisValue)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    if (!s)
        return JS_EXCEPTION;
    if (s->script)
        return context->NewString(CString::FromNul(s->script, CSTRING_MAX_LEN));
    return JS_UNDEFINED;
}

static JSValue jsLocaleGetRegion(JSContext *context, JSValueConst thisValue)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    if (!s)
        return JS_EXCEPTION;
    if (s->region)
        return context->NewString(CString::FromNul(s->region, CSTRING_MAX_LEN));
    return JS_UNDEFINED;
}

static JSValue js_locale_get_baseName(JSContext *context, JSValueConst thisValue)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    if (!s)
        return JS_EXCEPTION;
    if (s->baseName)
        return context->NewString(CString::FromNul(s->baseName, CSTRING_MAX_LEN));
    return JS_UNDEFINED;
}

static JSValue jsLocaleGetVariants(JSContext *context, JSValueConst thisValue)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    if (!s)
        return JS_EXCEPTION;
    if (s->variants)
        return context->NewString(CString::FromNul(s->variants, CSTRING_MAX_LEN));
    return JS_UNDEFINED;
}

static JSValue jsLocaleGetCalendar(JSContext *context, JSValueConst thisValue)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    if (!s)
        return JS_EXCEPTION;
    if (s->calendar)
        return context->NewString(CString::FromNul(s->calendar, CSTRING_MAX_LEN));
    return JS_UNDEFINED;
}

static JSValue jsLocaleGetCollation(JSContext *context, JSValueConst thisValue)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    if (!s)
        return JS_EXCEPTION;
    if (s->collation)
        return context->NewString(CString::FromNul(s->collation, CSTRING_MAX_LEN));
    return JS_UNDEFINED;
}

static JSValue js_locale_get_hourCycle(JSContext *context, JSValueConst thisValue)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    if (!s)
        return JS_EXCEPTION;
    if (s->hourCycle)
        return context->NewString(CString::FromNul(s->hourCycle, CSTRING_MAX_LEN));
    return JS_UNDEFINED;
}

static JSValue js_locale_get_numberingSystem(JSContext *context, JSValueConst thisValue)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    if (!s)
        return JS_EXCEPTION;
    if (s->numberingSystem)
        return context->NewString(CString::FromNul(s->numberingSystem, CSTRING_MAX_LEN));
    return JS_UNDEFINED;
}

static JSValue js_locale_get_caseFirst(JSContext *context, JSValueConst thisValue)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    if (!s)
        return JS_EXCEPTION;
    if (s->caseFirst)
        return context->NewString(CString::FromNul(s->caseFirst, CSTRING_MAX_LEN));
    return JS_UNDEFINED;
}

static JSValue jsLocaleGetNumeric(JSContext *context, JSValueConst thisValue)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    if (!s)
        return JS_EXCEPTION;
    if (s->numeric >= 0)
        return context->NewBool(s->numeric);
    return JS_UNDEFINED;
}

static JSValue js_locale_get_firstDayOfWeek(JSContext *context, JSValueConst thisValue)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    if (!s)
        return JS_EXCEPTION;
    if (s->firstDayOfWeek)
        return context->NewString(CString::FromNul(s->firstDayOfWeek, CSTRING_MAX_LEN));
    return JS_UNDEFINED;
}

/* Split locale into base (before first extension singleton) and suffix */
static void localeSplitBaseSuffix(const char *locale, char *base, int baseSize, char *suffix, int suffixSize)
{
    int length = (int)strlen(locale);
    int i = 0;
    int extensionPosition = -1;
    base[0] = '\0';
    suffix[0] = '\0';
    while (i < length) {
        int j = i;
        while (j < length && locale[j] != '-') j++;
        int slen = j - i;
        if (slen == 1 && isalpha((unsigned char)locale[i]) && i > 0) {
            extensionPosition = i - 1; /* include leading dash */
            break;
        }
        i = j + 1;
    }
    if (extensionPosition >= 0) {
        pstrcpy(base, baseSize, locale);
        base[extensionPosition] = '\0';
        pstrcpy(suffix, suffixSize, locale + extensionPosition);
    } else {
        pstrcpy(base, baseSize, locale);
    }
}

/* --------------------------------------------------------------------- */
/* UTS 35 likely subtags                                                  */
/* --------------------------------------------------------------------- */

static BOOL isScriptSubtag(const char *s)
{
    int i, length = (int)strlen(s);
    if (length != 4)
        return FALSE;
    for (i = 0; i < 4; i++) {
        if (!isalpha((unsigned char)s[i]))
            return FALSE;
    }
    return TRUE;
}

static BOOL isRegionSubtag(const char *s)
{
    int i, length = (int)strlen(s);
    if (length == 2) {
        for (i = 0; i < 2; i++) {
            if (!isalpha((unsigned char)s[i]))
                return FALSE;
        }
        return TRUE;
    }
    if (length == 3) {
        for (i = 0; i < 3; i++) {
            if (!isdigit((unsigned char)s[i]))
                return FALSE;
        }
        return TRUE;
    }
    return FALSE;
}

static BOOL isAlphanumLength(const char *s, int min_len, int max_len)
{
    int i, length = (int)strlen(s);
    if (length < min_len || length > max_len)
        return FALSE;
    for (i = 0; i < length; i++) {
        if (!isalnum((unsigned char)s[i]))
            return FALSE;
    }
    return TRUE;
}

/* Look up a key in the likely subtags data. Returns the associated
   language-script-region value, or NULL if the key is unknown. */
static const char *likelySubtagsLookup(const char *key)
{
    int lo = 0, hi = likelySubtagsCount - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        const char *entry = likelySubtagsTable[mid];
        int c = strcmp(entry, key);
        if (c == 0)
            return entry + strlen(entry) + 1;
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

/* Add Likely Subtags (UTS 35). Store the maximized form of the language,
   script and region subtags in buf. The subtags which are present are kept,
   the missing ones are taken from the matched entry. Returns 0 on success,
   or -1 if no data matches (an error is signaled by the caller). */
static int localeAddLikelySubtags(const char *lang, const char *script,
                                     const char *region, char *buffer, int buf_size)
{
    char key[64], value[64], *vsubtags[4];
    const char *found = NULL;
    const char *prefix, *sc, *rg;
    BOOL hasLang = lang && *lang && strcmp(lang, "und") != 0;
    BOOL hasScript = script && *script && strcmp(script, "Zzzz") != 0;
    BOOL hasRegion = region && *region && strcmp(region, "ZZ") != 0;
    int n;

    prefix = hasLang ? lang : "und";
    if (hasLang && hasScript && hasRegion) {
        /* already in maximal form */
        snprintf(buffer, buf_size, "%s-%s-%s", lang, script, region);
        return 0;
    }
    /* Try the keys built from the subtags which are present, longest first */
    if (!hasLang && hasScript && hasRegion) {
        snprintf(key, sizeof(key), "und-%s-%s", script, region);
        found = likelySubtagsLookup(key);
    }
    if (!found && hasScript) {
        snprintf(key, sizeof(key), "%s-%s", prefix, script);
        found = likelySubtagsLookup(key);
    }
    if (!found && hasRegion) {
        snprintf(key, sizeof(key), "%s-%s", prefix, region);
        found = likelySubtagsLookup(key);
    }
    if (!found) {
        snprintf(key, sizeof(key), "%s", prefix);
        found = likelySubtagsLookup(key);
    }
    if (!found)
        return -1;
    pstrcpy(value, sizeof(value), found);
    n = localeSplitSubtags(value, vsubtags, 4);
    if (n != 3)
        return -1;
    sc = hasScript ? script : vsubtags[1];
    rg = hasRegion ? region : vsubtags[2];
    snprintf(buffer, buf_size, "%s", hasLang ? lang : vsubtags[0]);
    if (*sc) {
        pstrcat(buffer, buf_size, "-");
        pstrcat(buffer, buf_size, sc);
    }
    if (*rg) {
        pstrcat(buffer, buf_size, "-");
        pstrcat(buffer, buf_size, rg);
    }
    return 0;
}

/* A locale base name split into its language, script, region and variant
   subtags. The subtag pointers point into storage. */
typedef struct {
    char storage[256];
    char *subtags[16];
    int count;
    const char *lang;
    const char *script;
    const char *region;
    int firstVariant;
} LocaleNameParts;

static int localeParseName(const char *name, LocaleNameParts *p)
{
    memset(p, 0, sizeof(*p));
    pstrcpy(p->storage, sizeof(p->storage), name);
    p->count = localeSplitSubtags(p->storage, p->subtags, 16);
    if (p->count == 0)
        return -1;
    p->lang = p->subtags[0];
    p->firstVariant = 1;
    if (p->count > 1 && isScriptSubtag(p->subtags[1])) {
        p->script = p->subtags[1];
        p->firstVariant = 2;
    }
    if (p->count > p->firstVariant &&
        isRegionSubtag(p->subtags[p->firstVariant])) {
        p->region = p->subtags[p->firstVariant];
        p->firstVariant++;
    }
    return 0;
}

/* Apply Add Likely Subtags to lang/script/region and append the variants of
   name. Returns 0 on success, or -1 if an error is signaled. */
static int localeMaximizeParts(const LocaleNameParts *name, const char *lang,
                                 const char *script, const char *region,
                                 char *out, int out_size)
{
    char result[256];
    int i;
    if (localeAddLikelySubtags(lang, script, region, result, sizeof(result)) < 0)
        return -1;
    pstrcpy(out, out_size, result);
    for (i = name->firstVariant; i < name->count; i++) {
        pstrcat(out, out_size, "-");
        pstrcat(out, out_size, name->subtags[i]);
    }
    return 0;
}

/* Build a locale from the given subtags, appending the variants of name. */
static void localeJoinParts(const LocaleNameParts *name, const char *lang,
                              const char *script, const char *region,
                              char *out, int out_size)
{
    int i;
    pstrcpy(out, out_size, lang);
    if (script && *script) {
        pstrcat(out, out_size, "-");
        pstrcat(out, out_size, script);
    }
    if (region && *region) {
        pstrcat(out, out_size, "-");
        pstrcat(out, out_size, region);
    }
    for (i = name->firstVariant; i < name->count; i++) {
        pstrcat(out, out_size, "-");
        pstrcat(out, out_size, name->subtags[i]);
    }
}

/* Maximize a locale base name. Returns 0 and stores the result in out, or
   -1 if the Add Likely Subtags algorithm signaled an error. */
static int localeMaximizeTo(const char *base, char *out, int out_size)
{
    LocaleNameParts name;
    if (localeParseName(base, &name) < 0)
        return -1;
    return localeMaximizeParts(&name, name.lang, name.script, name.region,
                                 out, out_size);
}

static char *localeMaximizeBase(JSContext *context, const char *base)
{
    char result[256];
    if (localeMaximizeTo(base, result, sizeof(result)) == 0)
        return context->Strdup(CString::FromNul(result, CSTRING_MAX_LEN));
    return context->Strdup(CString::FromNul(base, CSTRING_MAX_LEN));
}

static JSValue jsLocaleMaximize(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    const char *locale;
    char base[256], suffix[256];
    char *newBase = NULL;
    DynBuf db;
    if (!s)
        return JS_EXCEPTION;
    locale = s->locale;
    localeSplitBaseSuffix(locale, base, sizeof(base), suffix, sizeof(suffix));
    newBase = localeMaximizeBase(context, base);
    if (newBase) {
        JSValue constructor, arguments[1], result;
        jsIntlDynamicBufferInitialize(context, &db);
        dynamicBufferPutstr(&db, newBase);
        if (suffix[0]) dynamicBufferPutstr(&db, suffix);
        dynamicBufferPutc(&db, '\0');
        if (dynamicBufferError(&db)) {
            dynamicBufferFree(&db);
            jsFree(context, newBase);
            return JS_EXCEPTION;
        }
        constructor = context->GetContextValue(JS_INTL_CTOR_LOCALE);
        arguments[0] = context->NewString(CString::FromNul((const char *)db.buffer, db.size));
        result = context->CallConstructor(constructor, 1, arguments);
        context->FreeValue(arguments[0]);
        context->FreeValue(constructor);
        jsFree(context, newBase);
        dynamicBufferFree(&db);
        return result;
    }
    return context->DupValue(thisValue);
}

static char *localeMinimizeBase(JSContext *context, const char *base)
{
    LocaleNameParts name, maximal;
    char maximum[256], test[256], result[256];

    if (localeParseName(base, &name) < 0)
        return context->Strdup(CString::FromNul(base, CSTRING_MAX_LEN));
    if (localeMaximizeParts(&name, name.lang, name.script, name.region,
                              maximum, sizeof(maximum)) < 0)
        return context->Strdup(CString::FromNul(base, CSTRING_MAX_LEN));
    if (localeParseName(maximum, &maximal) < 0)
        return context->Strdup(CString::FromNul(maximum, CSTRING_MAX_LEN));
    /* Remove Likely Subtags: try to remove the script and the region first,
       then the script only, then the region only. A subtag is removed only
       if the result still maximizes back to the maximal form. */
    if (localeMaximizeParts(&maximal, maximal.lang, NULL, NULL,
                              test, sizeof(test)) == 0 &&
        !strcmp(test, maximum)) {
        localeJoinParts(&maximal, maximal.lang, NULL, NULL, result, sizeof(result));
        return context->Strdup(CString::FromNul(result, CSTRING_MAX_LEN));
    }
    if (maximal.region &&
        localeMaximizeParts(&maximal, maximal.lang, NULL, maximal.region,
                              test, sizeof(test)) == 0 &&
        !strcmp(test, maximum)) {
        localeJoinParts(&maximal, maximal.lang, NULL, maximal.region,
                          result, sizeof(result));
        return context->Strdup(CString::FromNul(result, CSTRING_MAX_LEN));
    }
    if (maximal.script &&
        localeMaximizeParts(&maximal, maximal.lang, maximal.script, NULL,
                              test, sizeof(test)) == 0 &&
        !strcmp(test, maximum)) {
        localeJoinParts(&maximal, maximal.lang, maximal.script, NULL,
                          result, sizeof(result));
        return context->Strdup(CString::FromNul(result, CSTRING_MAX_LEN));
    }
    return context->Strdup(CString::FromNul(maximum, CSTRING_MAX_LEN));
}

static JSValue jsLocaleMinimize(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    const char *locale;
    char base[256], suffix[256];
    char *newBase = NULL;
    DynBuf db;
    if (!s)
        return JS_EXCEPTION;
    locale = s->locale;
    localeSplitBaseSuffix(locale, base, sizeof(base), suffix, sizeof(suffix));
    newBase = localeMinimizeBase(context, base);
    if (newBase) {
        JSValue constructor, arguments[1], result;
        jsIntlDynamicBufferInitialize(context, &db);
        dynamicBufferPutstr(&db, newBase);
        if (suffix[0]) dynamicBufferPutstr(&db, suffix);
        dynamicBufferPutc(&db, '\0');
        if (dynamicBufferError(&db)) {
            dynamicBufferFree(&db);
            jsFree(context, newBase);
            return JS_EXCEPTION;
        }
        constructor = context->GetContextValue(JS_INTL_CTOR_LOCALE);
        arguments[0] = context->NewString(CString::FromNul((const char *)db.buffer, db.size));
        result = context->CallConstructor(constructor, 1, arguments);
        context->FreeValue(arguments[0]);
        context->FreeValue(constructor);
        jsFree(context, newBase);
        dynamicBufferFree(&db);
        return result;
    }
    return context->DupValue(thisValue);
}

/* --------------------------------------------------------------------- */
/* Intl.Locale info methods (ECMA-402)                                    */
/* --------------------------------------------------------------------- */

/* Create an Array holding the n first strings of items. */
static JSValue localeNewStringArray(JSContext *context, const char *const *items, int n)
{
    JSValue array = context->NewArray();
    int i;
    if (JS_IsException(array))
        return array;
    for (i = 0; i < n; i++) {
        if (context->DefinePropertyValueUint32(array, (uint32_t)i,
                                          context->NewString(CString::FromNul(items[i], CSTRING_MAX_LEN)),
                                          JS_PROP_C_W_E) < 0) {
            context->FreeValue(array);
            return JS_EXCEPTION;
        }
    }
    return array;
}

/* Split a space separated list, modifying buf. */
static int localeSplitList(char *buffer, char **items, int maximumItems)
{
    int n = 0;
    char *p = buffer;
    while (*p && n < maximumItems) {
        char *start = p;
        while (*p && *p != ' ')
            p++;
        items[n++] = start;
        if (*p == ' ') {
            *p = '\0';
            p++;
        }
    }
    return n;
}

static int compareString(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Find the entry matching key in a table sorted by key. */
static const IntlPrefData *localeFindPref(const IntlPrefData *tab, int count,
                                            const char *key)
{
    int lo = 0, hi = count - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        int c = strcmp(tab[mid].key, key);
        if (c == 0)
            return &tab[mid];
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

static const IntlWeekData *localeFindWeek(const char *region)
{
    int lo = 0, hi = weekDataCount - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        int c = strcmp(weekDataTable[mid].region, region);
        if (c == 0)
            return &weekDataTable[mid];
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

/* LookupMatchingLocaleByPrefix: return the locale data matching the
   unicode_language_id of locale, or NULL if there is no match. */
static const LocaleData *localeMatchData(const char *locale)
{
    char base[256], suffix[256];
    int i;
    localeSplitBaseSuffix(locale, base, sizeof(base), suffix, sizeof(suffix));
    for (i = 0; i < localeDataCount; i++) {
        if (!strcmp(localeDataTable[i].locale, base))
            return &localeDataTable[i];
    }
    for (i = 0; i < localeDataCount; i++) {
        const char *p = localeDataTable[i].locale;
        int length = (int)strlen(p);
        if (!strncmp(base, p, (size_t)length) && (base[length] == '\0' || base[length] == '-'))
            return &localeDataTable[i];
    }
    return NULL;
}

/* CanonicalUnicodeSubdivision (ECMA-402): return the region carried by the
   "sd" or "rg" keyword of the locale, or NULL. */
static char *localeCanonicalSubdivision(JSContext *context, const char *locale,
                                          const char *key)
{
    char *value = jsIntlLocaleGetUnicodeKey(context, locale, key);
    char buffer[64], *parts[3], rbuf[8];
    int n, i, length;

    if (!value)
        return NULL;
    pstrcpy(buffer, sizeof(buffer), value);
    jsFree(context, value);
    /* unicode_subdivision_id = [unicode_region_subtag "-"] unicode_subdivision_subtag */
    n = localeSplitSubtags(buffer, parts, 3);
    rbuf[0] = '\0';
    if (n == 2) {
        if (isRegionSubtag(parts[0]) && isAlphanumLength(parts[1], 4, 8))
            pstrcpy(rbuf, sizeof(rbuf), parts[0]);
    } else if (n == 1 && isAlphanumLength(parts[0], 4, 8)) {
        /* the region is the longest prefix matching unicode_region_subtag */
        length = (int)strlen(parts[0]);
        for (i = 3; i >= 2; i--) {
            if (length < i)
                continue;
            pstrcpy(rbuf, sizeof(rbuf), parts[0]);
            rbuf[i] = '\0';
            if (isRegionSubtag(rbuf))
                break;
            rbuf[0] = '\0';
        }
    }
    if (!rbuf[0])
        return NULL;
    for (i = 0; rbuf[i]; i++)
        rbuf[i] = toupper((unsigned char)rbuf[i]);
    return context->Strdup(CString::FromNul(rbuf, CSTRING_MAX_LEN));
}

/* RegionPreference (ECMA-402): compute the region used to look up the
   calendar, time and week preference data, and the "rg" region override.
   The override must be freed by the caller. */
static void localeRegionPreference(JSContext *context, JSLocaleData *s,
                                     char *region, int region_size, char **override)
{
    char base[256], suffix[256], maximum[256];
    char *sd;
    LocaleNameParts name;

    region[0] = '\0';
    *override = localeCanonicalSubdivision(context, s->locale, "rg");
    if (s->region)
        pstrcpy(region, region_size, s->region);
    if (!region[0]) {
        sd = localeCanonicalSubdivision(context, s->locale, "sd");
        if (sd) {
            pstrcpy(region, region_size, sd);
            jsFree(context, sd);
        }
    }
    if (!region[0]) {
        localeSplitBaseSuffix(s->locale, base, sizeof(base), suffix, sizeof(suffix));
        if (localeMaximizeTo(base, maximum, sizeof(maximum)) == 0 &&
            localeParseName(maximum, &name) == 0 && name.region)
            pstrcpy(region, region_size, name.region);
    }
    if (!region[0])
        pstrcpy(region, region_size, "001");
}

static BOOL calendarIsAvailable(const char *name)
{
    int i;
    for (i = 0; i < CAL_COUNT; i++) {
        const char *c = tiCalendarEnumToString((CalendarType)i);
        if (c && !strcmp(c, name))
            return TRUE;
    }
    return FALSE;
}

/* WeekdayUValueToNumber (ECMA-402): convert a Unicode First Day Identifier
   to an ISO 8601 day of week, or -1. */
static int weekdayUValueToNumber(const char *s)
{
    static const char *const names[7] = {
        "mon", "tue", "wed", "thu", "fri", "sat", "sun"
    };
    int i;
    for (i = 0; i < 7; i++) {
        if (!strcmp(s, names[i]))
            return i + 1;
    }
    return -1;
}

static JSValue js_locale_getCalendars(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    const char *language, *items[16];
    const IntlPrefData *entry = NULL;
    const char *regions[2];
    char region[16], *override, key[64], list[128], id[32];
    char *parts[16], ids[16][32];
    int i, j, n = 0, nregions, nparts;

    if (!s)
        return JS_EXCEPTION;
    if (s->calendar) {
        items[0] = s->calendar;
        return localeNewStringArray(context, items, 1);
    }
    localeRegionPreference(context, s, region, sizeof(region), &override);
    language = s->language ? s->language : "und";
    nregions = 0;
    if (override && localeFindPref(calendarPrefTable, calendarPrefCount, override))
        regions[nregions++] = override;
    regions[nregions++] = region;
    for (i = 0; i < nregions && !entry; i++) {
        snprintf(key, sizeof(key), "%s-%s", language, regions[i]);
        entry = localeFindPref(calendarPrefTable, calendarPrefCount, key);
        if (!entry)
            entry = localeFindPref(calendarPrefTable, calendarPrefCount, regions[i]);
    }
    jsFree(context, override);
    if (entry) {
        pstrcpy(list, sizeof(list), entry->value);
        nparts = localeSplitList(list, parts, 16);
        for (i = 0; i < nparts; i++) {
            const char *canon;
            pstrcpy(id, sizeof(id), parts[i]);
            toLowerCase(id);
            canon = canonicalizeKeywordValue("ca", id);
            if (!calendarIsAvailable(canon))
                continue;
            for (j = 0; j < n; j++) {
                if (!strcmp(items[j], canon))
                    break;
            }
            if (j == n && n < 16) {
                pstrcpy(ids[n], sizeof(ids[0]), canon);
                items[n] = ids[n];
                n++;
            }
        }
    }
    if (n == 0)
        items[n++] = "gregory";
    return localeNewStringArray(context, items, n);
}

/* The canonical zone identifiers commonly used in region, sorted. */
static JSValue localeRegionTimeZones(JSContext *context, const char *region)
{
    JSValue array;
    const char *p;
    int lo = 0, hi = tiTimeZoneRegionCount - 1, index = -1, n = 0;

    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        int c = strcmp(tiTimeZoneRegionTable[mid].region, region);
        if (c == 0) {
            index = mid;
            break;
        }
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    array = context->NewArray();
    if (JS_IsException(array))
        return array;
    if (index >= 0) {
        for (p = tiTimeZoneRegionTable[index].zones; *p; ) {
            const char *end = p + strlen(p);
            if (context->DefinePropertyValueUint32(array, (uint32_t)n,
                                             context->NewStringLen(p, end - p),
                                             JS_PROP_C_W_E) < 0) {
                context->FreeValue(array);
                return JS_EXCEPTION;
            }
            n++;
            if (!*end)
                break;
            p = end + 1;
        }
    }
    return array;
}

static JSValue js_locale_getTimeZones(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    if (!s)
        return JS_EXCEPTION;
    /* TimeZonesOfLocale returns undefined if the locale has no region subtag */
    if (!s->region)
        return JS_UNDEFINED;
    return localeRegionTimeZones(context, s->region);
}

static JSValue js_locale_getTextInfo(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    const char *script;
    char base[256], suffix[256], maximum[256];
    LocaleNameParts name;
    JSValue object;
    int i;

    if (!s)
        return JS_EXCEPTION;
    script = s->script;
    object = context->NewObject();
    if (JS_IsException(object))
        return JS_EXCEPTION;
    if (!script) {
        /* the script comes from the Add Likely Subtags algorithm */
        localeSplitBaseSuffix(s->locale, base, sizeof(base), suffix, sizeof(suffix));
        if (localeMaximizeTo(base, maximum, sizeof(maximum)) == 0 &&
            localeParseName(maximum, &name) == 0)
            script = name.script;
    }
    for (i = 0; script && i < scriptDirectoryCount; i++) {
        if (!strcmp(scriptDirectoryTable[i].script, script)) {
            context->DefinePropertyValueStr(object, CSTR("direction"),
                                      context->NewString(scriptDirectoryTable[i].dir ? CSTR("rtl") : CSTR("ltr")),
                                      JS_PROP_C_W_E);
            return object;
        }
    }
    /* the direction of an unknown script cannot be determined */
    context->DefinePropertyValueStr(object, CSTR("direction"), JS_UNDEFINED, JS_PROP_C_W_E);
    return object;
}

static JSValue js_locale_getCollations(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    const LocaleData *ld;
    const char *items[8];
    int i, n = 0;

    if (!s)
        return JS_EXCEPTION;
    if (s->collation) {
        items[0] = s->collation;
        return localeNewStringArray(context, items, 1);
    }
    /* [[SortLocaleData]].[[co]] starts with the default collation, which is
       null and not part of the returned list, followed by the collations
       available for the locale. The root collations are inherited by every
       locale; if the locale does not match any locale data, only the root
       collations are returned. */
    ld = localeMatchData(s->locale);
    items[n++] = "emoji";
    items[n++] = "eor";
    for (i = 0; ld && i < intlSupportedCollationsCount; i++) {
        const char *c = intlSupportedCollations[i].p; /* built from a literal: nul-terminated */
        int j;
        if (!jsIntlCollationIsSupported(c, ld->locale))
            continue;
        for (j = 0; j < n; j++) {
            if (!strcmp(items[j], c))
                break;
        }
        if (j == n && n < 8)
            items[n++] = c;
    }
    qsort(items, n, sizeof(items[0]), compareString);
    return localeNewStringArray(context, items, n);
}

static JSValue js_locale_getHourCycles(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    const IntlPrefData *entry = NULL;
    const char *language, *regions[2], *items[8];
    char region[16], *override, key[64], list[64];
    char *parts[8];
    int i, n = 0, nregions, nparts;

    if (!s)
        return JS_EXCEPTION;
    if (s->hourCycle) {
        items[0] = s->hourCycle;
        return localeNewStringArray(context, items, 1);
    }
    localeRegionPreference(context, s, region, sizeof(region), &override);
    language = s->language ? s->language : "und";
    nregions = 0;
    if (override && localeFindPref(timeDataTable, timeDataCount, override))
        regions[nregions++] = override;
    regions[nregions++] = region;
    for (i = 0; i < nregions && !entry; i++) {
        snprintf(key, sizeof(key), "%s-%s", language, regions[i]);
        entry = localeFindPref(timeDataTable, timeDataCount, key);
        if (!entry)
            entry = localeFindPref(timeDataTable, timeDataCount, regions[i]);
    }
    jsFree(context, override);
    if (!entry) {
        items[n++] = "h23";
    } else {
        pstrcpy(list, sizeof(list), entry->value);
        nparts = localeSplitList(list, parts, 8);
        for (i = 0; i < nparts && n < 8; i++)
            items[n++] = parts[i];
    }
    return localeNewStringArray(context, items, n);
}

static JSValue js_locale_getNumberingSystems(JSContext *context, JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    const char *items[1];

    if (!s)
        return JS_EXCEPTION;
    if (s->numberingSystem) {
        items[0] = s->numberingSystem;
        return localeNewStringArray(context, items, 1);
    }
    /* The first numbering system ([[nu]][0]) of the matched NumberFormat
       locale data, or "latn" if there is no match. Our number formatter uses
       "latn" as the default numbering system of every locale. */
    items[0] = "latn";
    return localeNewStringArray(context, items, 1);
}

static JSValue js_locale_getWeekInfo(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    const IntlWeekData *wd = NULL;
    char region[16], *override;
    int firstDay, weekendStart, weekendEnd, days[7], ndays;
    int i;
    JSValue object, weekend;

    if (!s)
        return JS_EXCEPTION;
    localeRegionPreference(context, s, region, sizeof(region), &override);
    if (override)
        wd = localeFindWeek(override);
    if (!wd)
        wd = localeFindWeek(region);
    if (!wd)
        wd = localeFindWeek("001");
    jsFree(context, override);
    firstDay = wd ? wd->firstDay : 1;
    weekendStart = wd ? wd->weekendStart : 6;
    weekendEnd = wd ? wd->weekendEnd : 7;
    if (s->firstDayOfWeek) {
        int d = weekdayUValueToNumber(s->firstDayOfWeek);
        if (d > 0)
            firstDay = d;
    }
    object = context->NewObject();
    if (JS_IsException(object))
        return JS_EXCEPTION;
    context->DefinePropertyValueStr(object, CSTR("firstDay"), context->NewInt32(firstDay),
                              JS_PROP_C_W_E);
    /* the weekend runs from weekendStart to weekendEnd, wrapping around */
    ndays = 0;
    for (;;) {
        days[ndays++] = weekendStart;
        if (weekendStart == weekendEnd)
            break;
        weekendStart = weekendStart % 7 + 1;
    }
    /* sorted in ascending numeric order */
    for (i = 0; i < ndays; i++) {
        int j, v = days[i];
        for (j = i; j > 0 && days[j - 1] > v; j--)
            days[j] = days[j - 1];
        days[j] = v;
    }
    weekend = context->NewArray();
    if (JS_IsException(weekend)) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    for (i = 0; i < ndays; i++) {
        context->DefinePropertyValueUint32(weekend, (uint32_t)i,
                                     context->NewInt32(days[i]), JS_PROP_C_W_E);
    }
    context->DefinePropertyValueStr(object, CSTR("weekend"), weekend, JS_PROP_C_W_E);
    return object;
}

static JSValue js_locale_toString(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSLocaleData *s = (JSLocaleData*)context->GetOpaque2(thisValue, jsLocaleClassId);
    if (!s)
        return JS_EXCEPTION;
    return context->NewString(CString::FromNul(s->locale, CSTRING_MAX_LEN));
}

static const JSCFunctionListEntry jsLocalePrototypeFunctions[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Intl.Locale", JS_PROP_CONFIGURABLE),
    JS_CGETSET_DEF("language", jsLocaleGetLanguage, NULL),
    JS_CGETSET_DEF("script", jsLocaleGetScript, NULL),
    JS_CGETSET_DEF("region", jsLocaleGetRegion, NULL),
    JS_CGETSET_DEF("baseName", js_locale_get_baseName, NULL),
    JS_CGETSET_DEF("variants", jsLocaleGetVariants, NULL),
    JS_CGETSET_DEF("calendar", jsLocaleGetCalendar, NULL),
    JS_CGETSET_DEF("collation", jsLocaleGetCollation, NULL),
    JS_CGETSET_DEF("hourCycle", js_locale_get_hourCycle, NULL),
    JS_CGETSET_DEF("numberingSystem", js_locale_get_numberingSystem, NULL),
    JS_CGETSET_DEF("caseFirst", js_locale_get_caseFirst, NULL),
    JS_CGETSET_DEF("numeric", jsLocaleGetNumeric, NULL),
    JS_CGETSET_DEF("firstDayOfWeek", js_locale_get_firstDayOfWeek, NULL),
    JS_CFUNC_DEF("getCalendars", 0, js_locale_getCalendars),
    JS_CFUNC_DEF("getTimeZones", 0, js_locale_getTimeZones),
    JS_CFUNC_DEF("getTextInfo", 0, js_locale_getTextInfo),
    JS_CFUNC_DEF("getWeekInfo", 0, js_locale_getWeekInfo),
    JS_CFUNC_DEF("getCollations", 0, js_locale_getCollations),
    JS_CFUNC_DEF("getHourCycles", 0, js_locale_getHourCycles),
    JS_CFUNC_DEF("getNumberingSystems", 0, js_locale_getNumberingSystems),
    JS_CFUNC_DEF("maximize", 0, jsLocaleMaximize),
    JS_CFUNC_DEF("minimize", 0, jsLocaleMinimize),
    JS_CFUNC_DEF("toString", 0, js_locale_toString),
};

/* --------------------------------------------------------------------- */
/* Intl.Locale properties                                                */
/* --------------------------------------------------------------------- */

int jsAddLocale(JSContext *context, JSValue intlObject)
{
    JS_NewClassID(&jsLocaleClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsLocaleClassId, &jsLocaleClass);

    if (JS_IsException(jsIntlNewConstructor(context, intlObject,
                                                JS_INTL_CTOR_LOCALE,
                                                jsLocaleClassId, CSTR("Locale"),
                                                (JSCFunction *)jsLocaleConstructor, 1,
                                                JS_CFUNC_constructor, 0,
                                                NULL, 0,
                                                jsLocalePrototypeFunctions, countof(jsLocalePrototypeFunctions))))
        return -1;

    return 0;
}
