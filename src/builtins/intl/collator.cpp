/*
 * QuickJS Intl.Collator implementation
 */

#include <string.h>
#include <ctype.h>

#include "internal.h"
#include "util/cutils.h"
#include "unicode/libunicode.h"
#include "intl_private.h"

static JSClassID jsCollatorClassId;

enum {
    COLLATOR_USAGE_SORT = 0,
    COLLATOR_USAGE_SEARCH,
};
static const CString collatorUsageNames[] = {CSTR("sort"), CSTR("search")};

enum {
    COLLATOR_SENSITIVITY_BASE = 0,
    COLLATOR_SENSITIVITY_ACCENT,
    COLLATOR_SENSITIVITY_CASE,
    COLLATOR_SENSITIVITY_VARIANT,
};
static const CString collatorSensitivityNames[] = {CSTR("base"), CSTR("accent"), CSTR("case"), CSTR("variant")};

enum {
    COLLATOR_CASEFIRST_UPPER = 0,
    COLLATOR_CASEFIRST_LOWER,
    COLLATOR_CASEFIRST_FALSE,
};
static const CString collatorCasefirstNames[] = {CSTR("upper"), CSTR("lower"), CSTR("false")};

typedef struct {
    char *locale;
    char *localeCanonical;
    int usage;
    int sensitivity;
    int caseFirst;
    int numeric;
    int ignorePunctuation;
    char *collation;
    int hasNumeric;
    int hasCaseFirst;
} JSCollatorData;

static void jsCollatorFinalizer(JSRuntime *runtime, JSValue value)
{
    JSCollatorData *s = (JSCollatorData*)JS_GetOpaque(value, jsCollatorClassId);
    if (s) {
        runtime->Free(s->locale);
        runtime->Free(s->localeCanonical);
        runtime->Free(s->collation);
        runtime->Free(s);
    }
}

static int localeHasKey(const char *locale, const char *key)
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
        /* skip this subtag and continue */
        if (*next == '-')
            next++;
        u = next;
    }
    return 0;
}

static int isCollationSupported(const char *collation, const char *locale)
{
    if (!strcmp(collation, "default"))
        return 1;
    /* the root collations are inherited by every locale */
    if (!strcmp(collation, "emoji") || !strcmp(collation, "eor"))
        return 1;
    if (!strcmp(locale, "de") || !strncmp(locale, "de-", 3)) {
        if (!strcmp(collation, "phonebk"))
            return 1;
    }
    return 0;
}

BOOL jsIntlCollationIsSupported(const char *collation, const char *locale)
{
    return isCollationSupported(collation, locale);
}

static JSClassDef jsCollatorClass = {
    "Collator",
    .finalizer = jsCollatorFinalizer,
};

static int jsCollatorGetLocale(JSContext *context, JSCollatorData *s,
                                   int argumentCount, JSValueConst *argumentValues)
{
    char *loc = jsIntlExtractLocale(context, argumentCount, argumentValues);
    if (!loc)
        return -1;
    jsFree(context, s->locale);
    s->locale = loc;
    return 0;
}

static JSValue jsCollatorConstructor(JSContext *context,
                                        JSValueConst functionObject,
                                        JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues,
                                        int flags)
{
    JSCollatorData *s;
    JSValue object = JS_UNDEFINED;
    JSValue options = JS_UNDEFINED;
    JSValueConst new_target;
    int isNew = (flags & JS_CALL_FLAG_CONSTRUCTOR) != 0;

    if (isNew) {
        new_target = thisValue;
    } else {
        new_target = functionObject;
    }

    s = (JSCollatorData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;

    s->locale = context->Strdup(CSTR("en-US"));
    s->usage = COLLATOR_USAGE_SORT;
    s->sensitivity = COLLATOR_SENSITIVITY_VARIANT;
    s->caseFirst = COLLATOR_CASEFIRST_FALSE;
    s->numeric = 0;
    s->ignorePunctuation = 0;
    s->collation = context->Strdup(CSTR("default"));

    if (jsCollatorGetLocale(context, s, argumentCount, argumentValues) < 0)
        goto fail;

    /* Get canonical locale with extensions for resolvedOptions */
    {
        char *canonical = NULL;
        if (js_canonicalizeLocaleList_first(context, argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED, &canonical) < 0)
            goto fail;
        s->localeCanonical = canonical;
    }

    /* Default ignorePunctuation for Thai */
    if (s->locale && (!strcmp(s->locale, "th") || !strncmp(s->locale, "th-", 3))) {
        s->ignorePunctuation = 1;
    }

    /* Apply locale extensions as defaults */
    if (s->localeCanonical) {
        if (localeHasKey(s->localeCanonical, "kn")) {
            char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "kn");
            s->hasNumeric = 1;
            s->numeric = (v == NULL) ? 1 : 0;
            jsFree(context, v);
        }
        if (localeHasKey(s->localeCanonical, "kf")) {
            char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "kf");
            s->hasCaseFirst = 1;
            if (v) {
                if (!strcmp(v, "upper")) s->caseFirst = COLLATOR_CASEFIRST_UPPER;
                else if (!strcmp(v, "lower")) s->caseFirst = COLLATOR_CASEFIRST_LOWER;
                else s->caseFirst = COLLATOR_CASEFIRST_FALSE;
            } else {
                s->caseFirst = COLLATOR_CASEFIRST_FALSE;
            }
            jsFree(context, v);
        }
        {
            char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "co");
            if (v) {
                if (isCollationSupported(v, s->locale)) {
                    jsFree(context, s->collation);
                    s->collation = context->Strdup(CString::FromNul(v, CSTRING_MAX_LEN));
                }
                jsFree(context, v);
            }
        }
    }

    /* parse options */
    if (argumentCount > 1 && !JS_IsUndefined(argumentValues[1])) {
        options = context->ToObject(argumentValues[1]);
        if (JS_IsException(options))
            goto fail;
    } else {
        options = context->NewObjectProto(JS_NULL);
        if (JS_IsException(options))
            goto fail;
    }

    {
        int index = jsIntlGetStringOption(context, options, CSTR("localeMatcher"),
                                             intl_localeMatcher_names,
                                             countof(intl_localeMatcher_names),
                                             INTL_LOCALEMATCHER_BESTFIT);
        if (index < 0)
            goto fail;
    }

    {
        int index = jsIntlGetStringOption(context, options, CSTR("usage"),
                                             collatorUsageNames,
                                             countof(collatorUsageNames),
                                             COLLATOR_USAGE_SORT);
        if (index < 0)
            goto fail;
        s->usage = index;
    }

    {
        int index = jsIntlGetStringOption(context, options, CSTR("sensitivity"),
                                             collatorSensitivityNames,
                                             countof(collatorSensitivityNames),
                                             COLLATOR_SENSITIVITY_VARIANT);
        if (index < 0)
            goto fail;
        s->sensitivity = index;
    }

    {
        JSValue value = context->GetPropertyStr(options, CSTR("ignorePunctuation"));
        if (JS_IsException(value))
            goto fail;
        if (!JS_IsUndefined(value)) {
            s->ignorePunctuation = context->ToBool(value);
        }
        context->FreeValue(value);
    }

    {
        JSValue value = context->GetPropertyStr(options, CSTR("collation"));
        if (JS_IsException(value))
            goto fail;
        if (!JS_IsUndefined(value)) {
            const char *str = context->ToCString(value);
            context->FreeValue(value);
            if (str) {
                int valid = 1;
                int length = (int)strlen(str);
                int i;
                if (length < 3 || length > 8) valid = 0;
                for (i = 0; i < length && valid; i++) {
                    if (!isalnum((unsigned char)str[i]))
                        valid = 0;
                }
                if (!valid) {
                    context->FreeCString(str);
                    context->ThrowRangeError("invalid collation option");
                    goto fail;
                }
                if (isCollationSupported(str, s->locale)) {
                    jsFree(context, s->collation);
                    s->collation = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
                } else {
                    /* Unsupported option: keep locale extension if supported */
                    char *coValue = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "co");
                    if (coValue && isCollationSupported(coValue, s->locale)) {
                        jsFree(context, s->collation);
                        s->collation = context->Strdup(CString::FromNul(coValue, CSTRING_MAX_LEN));
                    } else {
                        jsFree(context, s->collation);
                        s->collation = context->Strdup(CSTR("default"));
                    }
                    jsFree(context, coValue);
                }
                context->FreeCString(str);
            }
        }
    }

    {
        JSValue value = context->GetPropertyStr(options, CSTR("numeric"));
        if (JS_IsException(value))
            goto fail;
        if (!JS_IsUndefined(value)) {
            s->numeric = context->ToBool(value);
            s->hasNumeric = 1;
        }
        context->FreeValue(value);
    }

    {
        JSValue value = context->GetPropertyStr(options, CSTR("caseFirst"));
        if (JS_IsException(value))
            goto fail;
        if (!JS_IsUndefined(value)) {
            size_t slen;
            const char *str = context->ToCStringLen(&slen, value);
            context->FreeValue(value);
            if (str) {
                int index = -1;
                int i;
                for (i = 0; i < (int)countof(collatorCasefirstNames); i++) {
                    if (collatorCasefirstNames[i].Equals(str, slen)) {
                        index = i;
                        break;
                    }
                }
                context->FreeCString(str);
                if (index < 0) {
                    context->ThrowRangeError("invalid caseFirst option");
                    goto fail;
                }
                s->caseFirst = index;
                s->hasCaseFirst = 1;
            }
        } else {
            context->FreeValue(value);
        }
    }

    context->FreeValue(options);
    options = JS_UNDEFINED;

    /* Rebuild locale with preserved Unicode extensions */
    if (s->localeCanonical) {
        int preserveKn = 0, preserveKf = 0, preserveCo = 0;

        if (localeHasKey(s->localeCanonical, "kn")) {
            char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "kn");
            int knValue = (v == NULL) ? 1 : 0;
            jsFree(context, v);
            if (s->hasNumeric && s->numeric == knValue)
                preserveKn = 1;
        }
        if (localeHasKey(s->localeCanonical, "kf")) {
            char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "kf");
            const char *resolvedKf = collatorCasefirstNames[s->caseFirst].p;
            int kfMatches = 0;
            if (v) {
                kfMatches = !strcmp(v, resolvedKf);
            } else {
                kfMatches = !strcmp(resolvedKf, "false");
            }
            jsFree(context, v);
            if (s->hasCaseFirst && kfMatches)
                preserveKf = 1;
        }
        {
            char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "co");
            if (v) {
                if (!strcmp(v, s->collation))
                    preserveCo = 1;
                jsFree(context, v);
            }
        }

        if (preserveKn || preserveKf || preserveCo) {
            DynBuf db;
            jsIntlDynamicBufferInitialize(context, &db);
            dynamicBufferPutstr(&db, s->locale);
            dynamicBufferPut(&db, (uint8_t *)"-u", 2);
            if (preserveKn) {
                char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "kn");
                if (v) {
                    dynamicBufferPut(&db, (uint8_t *)"-kn-", 4);
                    dynamicBufferPutstr(&db, v);
                    jsFree(context, v);
                } else {
                    dynamicBufferPut(&db, (uint8_t *)"-kn", 3);
                }
            }
            if (preserveKf) {
                char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "kf");
                if (v) {
                    dynamicBufferPut(&db, (uint8_t *)"-kf-", 4);
                    dynamicBufferPutstr(&db, v);
                    jsFree(context, v);
                } else {
                    dynamicBufferPut(&db, (uint8_t *)"-kf", 3);
                }
            }
            if (preserveCo) {
                char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "co");
                if (v) {
                    dynamicBufferPut(&db, (uint8_t *)"-co-", 4);
                    dynamicBufferPutstr(&db, v);
                    jsFree(context, v);
                }
            }
            dynamicBufferPut(&db, (uint8_t *)"", 1);
            if (dynamicBufferError(&db)) {
                dynamicBufferFree(&db);
                return JS_EXCEPTION;
            }
            jsFree(context, s->locale);
            s->locale = context->Strdup(CString::FromNul((char *)db.buffer, CSTRING_MAX_LEN));
            dynamicBufferFree(&db);
        }
    }

    object = context->CreateFromConstructor(new_target, jsCollatorClassId);
    if (JS_IsException(object))
        goto fail;
    JS_SetOpaque(object, s);
    return object;
 fail:
    context->FreeValue(options);
    if (s->locale) jsFree(context, s->locale);
    if (s->localeCanonical) jsFree(context, s->localeCanonical);
    if (s->collation) jsFree(context, s->collation);
    jsFree(context, s);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

/* Check if character is a Unicode combining mark */
static int isCombiningMark(uint32_t c)
{
    return (c >= 0x0300 && c <= 0x036F) ||
           (c >= 0x1AB0 && c <= 0x1AFF) ||
           (c >= 0x1DC0 && c <= 0x1DFF) ||
           (c >= 0x20D0 && c <= 0x20FF) ||
           (c >= 0xFE20 && c <= 0xFE2F);
}

/* Check if character is significant when ignorePunctuation is true */
static int isSignificant(uint32_t c)
{
    if (c >= '0' && c <= '9')
        return 1;
    if (c < 128)
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    return lreIsIdStart(c);
}

/* Compare two characters with caseFirst ordering */
static int compareCaseOrder(uint32_t c1, uint32_t c2, int caseFirst)
{
    int upper1 = (c1 >= 'A' && c1 <= 'Z');
    int upper2 = (c2 >= 'A' && c2 <= 'Z');
    int lower1 = (c1 >= 'a' && c1 <= 'z');
    int lower2 = (c2 >= 'a' && c2 <= 'z');

    if (upper1 && lower2) {
        if (caseFirst == COLLATOR_CASEFIRST_UPPER)
            return -1;
        else
            return 1;
    }
    if (lower1 && upper2) {
        if (caseFirst == COLLATOR_CASEFIRST_UPPER)
            return 1;
        else
            return -1;
    }
    if (c1 < c2) return -1;
    if (c1 > c2) return 1;
    return 0;
}

/* Transform a string for collation comparison.
   level: 0=base, 1=accent/secondary, 2=case, 3=tertiary */
static uint32_t *transformString(JSContext *context, JSCollatorData *s,
                                  const uint32_t *source, int src_len, int *outLength,
                                  int level)
{
    uint32_t *nfd = NULL;
    int nfdLength;
    uint32_t *result;
    int resultCap, resultLength = 0;
    int i;
    int phonebook = 0;
    int germanSort = 0;
    int turkish = 0;

    if (s->collation && !strcmp(s->collation, "phonebk"))
        phonebook = 1;
    if (s->usage == COLLATOR_USAGE_SEARCH && s->locale &&
        (!strcmp(s->locale, "de") || !strncmp(s->locale, "de-", 3)))
        phonebook = 1;
    if (s->usage == COLLATOR_USAGE_SORT && s->locale &&
        (!strcmp(s->locale, "de") || !strncmp(s->locale, "de-", 3)) &&
        !phonebook)
        germanSort = 1;
    if (s->locale &&
        (!strcmp(s->locale, "tr") || !strncmp(s->locale, "tr-", 3) ||
         !strcmp(s->locale, "az") || !strncmp(s->locale, "az-", 3)))
        turkish = 1;

    nfdLength = unicodeNormalize(&nfd, source, src_len, UNICODE_NFD,
                                context->GetRuntime(), (DynBufReallocFunc *)jsReallocateRuntime);
    if (nfdLength < 0) return NULL;

    resultCap = nfdLength * 4 + 4;
    result = (uint32_t*)jsMalloc(context, jsArraySize(resultCap, sizeof(uint32_t)));
    if (!result) {
        jsFree(context, nfd);
        return NULL;
    }

    for (i = 0; i < nfdLength; i++) {
        uint32_t c = nfd[i];
        uint32_t folded[3];
        int flen;

        if (s->ignorePunctuation && !isSignificant(c))
            continue;

        if ((level == 0 || level == 2) && isCombiningMark(c))
            continue;

        if (level == 0 || level == 1) {
            /* Casefold for base and accent/secondary */
            int mapped = 0;

            /* Handle NFD decomposed umlauts: base + combining diaeresis */
            if (i + 1 < nfdLength && nfd[i + 1] == 0x0308) {
                if (phonebook) {
                    if (c == 'A' || c == 'a') {
                        result[resultLength++] = 'a';
                        result[resultLength++] = 'e';
                        mapped = 1;
                    } else if (c == 'O' || c == 'o') {
                        result[resultLength++] = 'o';
                        result[resultLength++] = 'e';
                        mapped = 1;
                    } else if (c == 'U' || c == 'u') {
                        result[resultLength++] = 'u';
                        result[resultLength++] = 'e';
                        mapped = 1;
                    }
                } else if (germanSort) {
                    if (c == 'A' || c == 'a') {
                        result[resultLength++] = 'a';
                        result[resultLength++] = 1;
                        mapped = 1;
                    } else if (c == 'O' || c == 'o') {
                        result[resultLength++] = 'o';
                        result[resultLength++] = 1;
                        mapped = 1;
                    } else if (c == 'U' || c == 'u') {
                        result[resultLength++] = 'u';
                        result[resultLength++] = 1;
                        mapped = 1;
                    }
                }
                if (mapped) {
                    i++; /* skip combining diaeresis */
                    continue;
                }
            }

            if (phonebook) {
                switch (c) {
                case 0x00DF:
                    result[resultLength++] = 's';
                    result[resultLength++] = 's';
                    continue;
                }
            }

            flen = lreCaseConv(folded, c, 2);
            /* Turkish: map dotless i (ı) to sort before dotted i */
            if (turkish && flen == 1 && folded[0] == 0x0131) {
                if (resultLength + 2 > resultCap) {
                    int newCap = resultCap * 2;
                    uint32_t *newResult = (uint32_t*)jsReallocate(context, result, jsArraySize(newCap, sizeof(uint32_t)));
                    if (!newResult) {
                        jsFree(context, nfd);
                        jsFree(context, result);
                        return NULL;
                    }
                    result = newResult;
                    resultCap = newCap;
                }
                result[resultLength++] = 0x0068; /* h */
                result[resultLength++] = 0xFFFF; /* synthetic weight between h and i */
                continue;
            }
            if (resultLength + flen > resultCap) {
                int newCap = resultCap * 2;
                uint32_t *newResult = (uint32_t*)jsReallocate(context, result, jsArraySize(newCap, sizeof(uint32_t)));
                if (!newResult) {
                    jsFree(context, nfd);
                    jsFree(context, result);
                    return NULL;
                }
                result = newResult;
                resultCap = newCap;
            }
            memcpy(&result[resultLength], folded, (size_t)flen * sizeof(uint32_t));
            resultLength += flen;
        } else {
            /* Preserve case for case and tertiary */
            if (resultLength >= resultCap) {
                int newCap = resultCap * 2;
                uint32_t *newResult = (uint32_t*)jsReallocate(context, result, jsArraySize(newCap, sizeof(uint32_t)));
                if (!newResult) {
                    jsFree(context, nfd);
                    jsFree(context, result);
                    return NULL;
                }
                result = newResult;
                resultCap = newCap;
            }
            result[resultLength++] = c;
        }
    }

    jsFree(context, nfd);
    *outLength = resultLength;
    return result;
}

static int js_UTF32_compare_len(const uint32_t *buf1, int len1,
                                 const uint32_t *buf2, int len2)
{
    int i, length, c;
    length = len1 < len2 ? len1 : len2;
    for (i = 0; i < length; i++) {
        c = (int)buf1[i] - (int)buf2[i];
        if (c != 0)
            return c;
    }
    if (len1 == len2)
        return 0;
    else if (len1 < len2)
        return -1;
    else
        return 1;
}

/* bound compare function */
static int jsStringNormalize1(JSContext *context, uint32_t **poutBuffer,
                                 JSValueConst value, int n_type)
{
    int bufferLength, outLength;
    uint32_t *buffer, *out_buf;

    bufferLength = context->ToUTF32String(&buffer, value);
    if (bufferLength < 0)
        return -1;
    outLength = unicodeNormalize(&out_buf, buffer, bufferLength, (UnicodeNormalizationEnum)n_type,
                                context->GetRuntime(), (DynBufReallocFunc *)jsReallocateRuntime);
    jsFree(context, buffer);
    if (outLength < 0)
        return -1;
    *poutBuffer = out_buf;
    return outLength;
}

static JSValue jsCollatorBoundCompare(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues,
                                          int magic, JSValue *functionData)
{
    JSValue a, b;
    int cmp = 0, a_len, bLength;
    uint32_t *aBuffer, *bBuffer;
    uint32_t *aKey = NULL, *bKey = NULL;
    int aKeyLength = 0, bKeyLength = 0;
    uint32_t *aKey2 = NULL, *bKey2 = NULL;
    int aKey2Length = 0, bKey2Length = 0;
    JSCollatorData *s = (JSCollatorData*)context->GetOpaque2(functionData[0], jsCollatorClassId);
    if (!s)
        return JS_EXCEPTION;

    a = context->ToString(argumentValues[0]);
    if (JS_IsException(a))
        return JS_EXCEPTION;
    b = context->ToString(argumentValues[1]);
    if (JS_IsException(b)) {
        context->FreeValue(a);
        return JS_EXCEPTION;
    }

    a_len = jsStringNormalize1(context, &aBuffer, a, UNICODE_NFD);
    context->FreeValue(a);
    if (a_len < 0) {
        context->FreeValue(b);
        return JS_EXCEPTION;
    }

    bLength = jsStringNormalize1(context, &bBuffer, b, UNICODE_NFD);
    context->FreeValue(b);
    if (bLength < 0) {
        jsFree(context, aBuffer);
        return JS_EXCEPTION;
    }

    switch (s->sensitivity) {
    case COLLATOR_SENSITIVITY_BASE:
        aKey = transformString(context, s, aBuffer, a_len, &aKeyLength, 0);
        bKey = transformString(context, s, bBuffer, bLength, &bKeyLength, 0);
        if (aKey && bKey)
            cmp = js_UTF32_compare_len(aKey, aKeyLength, bKey, bKeyLength);
        break;
    case COLLATOR_SENSITIVITY_ACCENT:
        aKey = transformString(context, s, aBuffer, a_len, &aKeyLength, 1);
        bKey = transformString(context, s, bBuffer, bLength, &bKeyLength, 1);
        if (aKey && bKey)
            cmp = js_UTF32_compare_len(aKey, aKeyLength, bKey, bKeyLength);
        break;
    case COLLATOR_SENSITIVITY_CASE:
        aKey = transformString(context, s, aBuffer, a_len, &aKeyLength, 2);
        bKey = transformString(context, s, bBuffer, bLength, &bKeyLength, 2);
        if (aKey && bKey)
            cmp = js_UTF32_compare_len(aKey, aKeyLength, bKey, bKeyLength);
        break;
    case COLLATOR_SENSITIVITY_VARIANT:
        aKey = transformString(context, s, aBuffer, a_len, &aKeyLength, 1);
        bKey = transformString(context, s, bBuffer, bLength, &bKeyLength, 1);
        if (aKey && bKey)
            cmp = js_UTF32_compare_len(aKey, aKeyLength, bKey, bKeyLength);
        if (cmp == 0) {
            int i;
            aKey2 = transformString(context, s, aBuffer, a_len, &aKey2Length, 3);
            bKey2 = transformString(context, s, bBuffer, bLength, &bKey2Length, 3);
            if (aKey2 && bKey2) {
                int min_len = aKey2Length < bKey2Length ? aKey2Length : bKey2Length;
                for (i = 0; i < min_len; i++) {
                    cmp = compareCaseOrder(aKey2[i], bKey2[i], s->caseFirst);
                    if (cmp != 0)
                        break;
                }
                if (cmp == 0) {
                    if (aKey2Length < bKey2Length) cmp = -1;
                    else if (aKey2Length > bKey2Length) cmp = 1;
                }
            }
        }
        break;
    }

    jsFree(context, aBuffer);
    jsFree(context, bBuffer);
    jsFree(context, aKey);
    jsFree(context, bKey);
    jsFree(context, aKey2);
    jsFree(context, bKey2);
    return context->NewInt32(cmp);
}

/* getter for Intl.Collator.prototype.compare */
static JSValue jsCollatorGetCompare(JSContext *context, JSValueConst thisValue)
{
    JSCollatorData *s = (JSCollatorData*)context->GetOpaque2(thisValue, jsCollatorClassId);
    if (!s)
        return JS_EXCEPTION;

    JSValueConst data[1] = { thisValue };
    return context->NewCFunctionData(jsCollatorBoundCompare,
                               2, 0, 1, data);
}

static JSValue js_collator_resolvedOptions(JSContext *context, JSValueConst thisValue,
                                            int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    JSCollatorData *s = (JSCollatorData*)context->GetOpaque2(thisValue, jsCollatorClassId);
    if (!s)
        return JS_EXCEPTION;

    object = context->NewObject();
    if (JS_IsException(object))
        return JS_EXCEPTION;

    context->DefinePropertyValueStr(object, CSTR("locale"),
                               context->NewString(CString::FromNul(s->locale, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("usage"),
                               context->NewString(collatorUsageNames[s->usage]), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("sensitivity"),
                               context->NewString(collatorSensitivityNames[s->sensitivity]), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("ignorePunctuation"),
                               context->NewBool(s->ignorePunctuation), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("collation"),
                               context->NewString(CString::FromNul(s->collation, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    if (s->hasNumeric)
        context->DefinePropertyValueStr(object, CSTR("numeric"),
                                   context->NewBool(s->numeric), JS_PROP_C_W_E);
    if (s->hasCaseFirst)
        context->DefinePropertyValueStr(object, CSTR("caseFirst"),
                                   context->NewString(collatorCasefirstNames[s->caseFirst]), JS_PROP_C_W_E);
    return object;
}

static JSValue js_collator_supportedLocalesOf(JSContext *context, JSValueConst thisValue,
                                               int argumentCount, JSValueConst *argumentValues)
{
    return js_intl_supportedLocalesOf(context, thisValue, argumentCount, argumentValues);
}

static const JSCFunctionListEntry jsCollatorPrototypeFunctions[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Intl.Collator", JS_PROP_CONFIGURABLE),
    JS_CGETSET_DEF("compare", jsCollatorGetCompare, NULL),
    JS_CFUNC_DEF("resolvedOptions", 0, js_collator_resolvedOptions),
};

static const JSCFunctionListEntry jsCollatorStaticFunctions[] = {
    JS_CFUNC_DEF("supportedLocalesOf", 1, js_collator_supportedLocalesOf),
};

int jsAddCollator(JSContext *context, JSValue intlObject)
{
    JS_NewClassID(&jsCollatorClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsCollatorClassId, &jsCollatorClass);

    JSCFunctionType ft = { .constructor_or_func_flags = jsCollatorConstructor };
    
    if (JS_IsException(jsIntlNewConstructor(context, intlObject,
                                                JS_INTL_CTOR_COLLATOR,
                                                jsCollatorClassId, CSTR("Collator"),
                                                ft.generic, 0,
                                                JS_CFUNC_constructor_or_func_flags, 0,
                                                jsCollatorStaticFunctions, countof(jsCollatorStaticFunctions),
                                                jsCollatorPrototypeFunctions, countof(jsCollatorPrototypeFunctions))))
        return -1;

    return 0;
}
