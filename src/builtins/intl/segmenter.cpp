/*
 * QuickJS Intl.Segmenter implementation
 */

#include <string.h>
#include <ctype.h>

#include "internal.h"
#include "util/cutils.h"
#include "unicode/libunicode.h"
#include "intl_private.h"

static JSClassID jsSegmenterClassId;
static JSClassID jsSegmentsClassId;
static JSClassID jsSegmentIteratorClassId;

enum {
    GRANULARITY_GRAPHEME = 0,
    GRANULARITY_WORD,
    GRANULARITY_SENTENCE,
};

static const CString granularityNames[] = {
    CSTR("grapheme"), CSTR("word"), CSTR("sentence")
};

typedef struct {
    char *locale;
    int granularity;
} JSSegmenterData;

typedef struct {
    JSValue segmenter;   /* strong ref */
    JSValue string;      /* strong ref */
} JSSegmentsData;

typedef struct {
    JSValue segmenter;   /* strong ref */
    JSValue string;      /* strong ref */
    int nextIndex;      /* next code unit index */
} JSSegmentIteratorData;

static void jsSegmenterFinalizer(JSRuntime *runtime, JSValue value)
{
    JSSegmenterData *s = (JSSegmenterData*)JS_GetOpaque(value, jsSegmenterClassId);
    if (s) {
        runtime->Free(s->locale);
        runtime->Free(s);
    }
}

static void jsSegmentsFinalizer(JSRuntime *runtime, JSValue value)
{
    JSSegmentsData *s = (JSSegmentsData*)JS_GetOpaque(value, jsSegmentsClassId);
    if (s) {
        runtime->FreeValue(s->segmenter);
        runtime->FreeValue(s->string);
        runtime->Free(s);
    }
}

static void jsSegmentsMark(JSRuntime *runtime, JSValueConst value,
                              JS_MarkFunc *markFunction)
{
    JSSegmentsData *s = (JSSegmentsData*)JS_GetOpaque(value, jsSegmentsClassId);
    if (s) {
        runtime->MarkValue(s->segmenter, markFunction);
        runtime->MarkValue(s->string, markFunction);
    }
}

static void jsSegmentIteratorFinalizer(JSRuntime *runtime, JSValue value)
{
    JSSegmentIteratorData *s = (JSSegmentIteratorData*)JS_GetOpaque(value, jsSegmentIteratorClassId);
    if (s) {
        runtime->FreeValue(s->segmenter);
        runtime->FreeValue(s->string);
        runtime->Free(s);
    }
}

static void jsSegmentIteratorMark(JSRuntime *runtime, JSValueConst value,
                                      JS_MarkFunc *markFunction)
{
    JSSegmentIteratorData *s = (JSSegmentIteratorData*)JS_GetOpaque(value, jsSegmentIteratorClassId);
    if (s) {
        runtime->MarkValue(s->segmenter, markFunction);
        runtime->MarkValue(s->string, markFunction);
    }
}

static JSClassDef jsSegmenterClass = {
    "Segmenter",
    .finalizer = jsSegmenterFinalizer,
};

static JSClassDef jsSegmentsClass = {
    "Segments",
    .finalizer = jsSegmentsFinalizer,
    .gc_mark = jsSegmentsMark,
};

static JSClassDef jsSegmentIteratorClass = {
    "SegmentIterator",
    .finalizer = jsSegmentIteratorFinalizer,
    .gc_mark = jsSegmentIteratorMark,
};

/* --------------------------------------------------------------------- */
/* Segmenter constructor                                                 */
/* --------------------------------------------------------------------- */

static JSValue jsSegmenterConstructor(JSContext *context,
                                         JSValueConst new_target,
                                         int argumentCount, JSValueConst *argumentValues)
{
    JSSegmenterData *s;
    JSValue object = JS_UNDEFINED;
    JSValue options = JS_UNDEFINED;
    int granularityIndex;
    s = (JSSegmenterData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;

    s->locale = context->Strdup(CSTR("en-US"));

    {
        static const CString available[] = {
            CSTR("ar"), CSTR("de"), CSTR("en"), CSTR("fr"), CSTR("hi"), CSTR("it"), CSTR("ja"), CSTR("ko"), CSTR("sr"), CSTR("zh")
        };
        char **locales = NULL;
        int count = 0;
        int k;
        if (js_canonicalizeLocaleList_c(context, argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED,
                                         &locales, &count) < 0)
            goto fail;
        for (k = 0; k < count; k++) {
            const char *str = locales[k];
            size_t i;
            for (i = 0; i < countof(available); i++) {
                size_t alen = available[i].length;
                if (!strncmp(str, available[i].p, alen) &&
                    (str[alen] == '\0' || str[alen] == '-')) {
                    jsFree(context, s->locale);
                    s->locale = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
                    break;
                }
            }
            if (i < countof(available))
                break;
        }
        js_canonicalizeLocaleList_free_c(context, locales, count);
    }

    if (argumentCount > 1 && !JS_IsUndefined(argumentValues[1]))
        options = context->ToObject(argumentValues[1]);
    else
        options = context->NewObjectProto(JS_NULL);
    if (JS_IsException(options))
        goto fail;

    /* Read localeMatcher first (spec order) */
    {
        int index = jsIntlGetStringOption(context, options, CSTR("localeMatcher"),
                                             intl_localeMatcher_names,
                                             countof(intl_localeMatcher_names),
                                             INTL_LOCALEMATCHER_BESTFIT);
        if (index < 0)
            goto fail;
    }

    granularityIndex = jsIntlGetStringOption(context, options, CSTR("granularity"),
                                                 granularityNames,
                                                 countof(granularityNames),
                                                 GRANULARITY_GRAPHEME);
    if (granularityIndex < 0)
        goto fail;

    context->FreeValue(options);
    options = JS_UNDEFINED;

    s->granularity = granularityIndex;

    object = context->CreateFromConstructor(new_target, jsSegmenterClassId);
    if (JS_IsException(object))
        goto fail;
    JS_SetOpaque(object, s);
    return object;
 fail:
    context->FreeValue(options);
    if (s->locale) jsFree(context, s->locale);
    jsFree(context, s);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

/* --------------------------------------------------------------------- */
/* Helper: create a segment data object                                  */
/* --------------------------------------------------------------------- */

static JSValue createSegmentData(JSContext *context, JSValueConst stringValue,
                                    int index, int segmentLength, int isWordLike,
                                    int includeIsWordLike)
{
    JSValue object = context->NewObject();
    JSValue segString;
    if (JS_IsException(object))
        return JS_EXCEPTION;

    segString = jsSubtractStringValue(context, stringValue, index, index + segmentLength);
    if (JS_IsException(segString)) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    context->DefinePropertyValueStr(object, CSTR("segment"), segString, JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("index"),
                               context->NewInt32(index), JS_PROP_C_W_E);
    {
        JSValue inputString = context->DupValue(stringValue);
        context->DefinePropertyValueStr(object, CSTR("input"), inputString, JS_PROP_C_W_E);
    }
    if (includeIsWordLike) {
        context->DefinePropertyValueStr(object, CSTR("isWordLike"),
                                   context->NewBool(isWordLike), JS_PROP_C_W_E);
    }
    return object;
}

/* --------------------------------------------------------------------- */
/* Segments helper: find segment boundaries                              */
/* --------------------------------------------------------------------- */

/* Returns 1 if c is "word-like" (letter, digit, non-ASCII, or some punct) */
static int isWordChar(int c)
{
    return c > 127 || isalnum(c) ||
           c == '.' || c == '-' || c == '+' ||
           c == '%' || c == '$' || c == '_' || c == '\'';
}

/* Determine if a code point should be part of the current grapheme cluster.
   Returns 1 if c combines with the preceding base or extender. */
static int isGraphemeExtender(int previousC, int c)
{
    if (unicodeGetCc((uint32_t)c) > 0)
        return 1;
    /* Thai vowels and marks with combining class 0 */
    if ((c >= 0x0E31 && c <= 0x0E3A) || (c >= 0x0E47 && c <= 0x0E4E))
        return 1;
    /* Emoji skin tone modifiers */
    if (c >= 0x1F3FB && c <= 0x1F3FF)
        return 1;
    /* Variation selectors */
    if (c >= 0xFE00 && c <= 0xFE0F)
        return 1;
    /* ZWJ - combines to form emoji sequences */
    if (c == 0x200D)
        return 1;
    /* After ZWJ, consume the next char (emoji sequence continuation) */
    if (previousC == 0x200D)
        return 1;
    /* Regional indicators form flag pairs */
    if (previousC >= 0x1F1E6 && previousC <= 0x1F1FF &&
        c >= 0x1F1E6 && c <= 0x1F1FF)
        return 1;
    return 0;
}

/* Get Hangul Jamo type: 0=none, 1=L, 2=V, 3=LV, 4=LVT, 5=T */
static int hangulJamoType(int c)
{
    if (c >= 0x1100 && c <= 0x115F)
        return 1; /* L */
    if (c >= 0x1160 && c <= 0x11A7)
        return 2; /* V */
    if (c >= 0x11A8 && c <= 0x11FF)
        return 5; /* T */
    if (c >= 0xAC00 && c <= 0xD7A3) {
        int t = (c - 0xAC00) % 28;
        return t == 0 ? 3 : 4; /* LV or LVT */
    }
    return 0;
}

/* Check if two Hangul characters should be in the same cluster */
static int hangulCombine(int previousType, int type)
{
    if (previousType == 1 && (type == 1 || type == 2 || type == 3 || type == 4)) /* L × (L|V|LV|LVT) */
        return 1;
    if (previousType == 2 && (type == 2 || type == 5)) /* V × (V|T) */
        return 1;
    if (previousType == 3 && (type == 2 || type == 5)) /* LV × (V|T) */
        return 1;
    if (previousType == 4 && type == 5) /* LVT × T */
        return 1;
    if (previousType == 5 && type == 5) /* T × T */
        return 1;
    return 0;
}

/* --------------------------------------------------------------------- */
/* Segments prototype                                                    */
/* --------------------------------------------------------------------- */

static JSValue jsSegmentsContaining(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSSegmentsData *seg = (JSSegmentsData*)context->GetOpaque2(thisValue, jsSegmentsClassId);
    JSSegmenterData *s;
    JSValue stringValue;
    int length, position, start, segmentLength, isWordLike;

    if (!seg)
        return JS_EXCEPTION;

    s = (JSSegmenterData*)JS_GetOpaque(seg->segmenter, jsSegmenterClassId);
    if (!s)
        return JS_EXCEPTION;

    stringValue = context->DupValue(seg->string);
    length = jsStringGetLength(stringValue);

    /* ToInteger(index) */
    if (context->ToInt32Sat(&position, argumentValues[0]) < 0) {
        context->FreeValue(stringValue);
        return JS_EXCEPTION;
    }

    if (position < 0 || position >= length) {
        context->FreeValue(stringValue);
        return JS_UNDEFINED;
    }

    if (s->granularity == GRANULARITY_SENTENCE) {
        context->FreeValue(stringValue);
        return createSegmentData(context, stringValue, 0, length, 0, 0);
    }

    /* For grapheme and word, find the segment containing pos */
    {
        int index = 0;
        start = 0;
        segmentLength = 0;
        isWordLike = 0;

        if (s->granularity == GRANULARITY_GRAPHEME) {
            while (index < length) {
                int segStart = index;
                int c = jsStringGetc(stringValue, &index);
                int previousC = c;
                int previousType = hangulJamoType(c);
                while (index < length) {
                    int next_idx = index;
                    int c2 = jsStringGetc(stringValue, &next_idx);
                    int type2 = hangulJamoType(c2);
                    if (hangulCombine(previousType, type2) ||
                        isGraphemeExtender(previousC, c2)) {
                        previousC = c2;
                        previousType = type2;
                        index = next_idx;
                    } else {
                        break;
                    }
                }
                if (segStart <= position && position < index) {
                    start = segStart;
                    segmentLength = index - segStart;
                    break;
                }
            }
        } else { /* word */
            int firstWord = -1;
            index = 0;
            start = 0;
            while (index < length) {
                int c = jsStringGetc(stringValue, &index);
                int w = isWordChar(c);
                if (firstWord < 0)
                    firstWord = w;
                if (index < length) {
                    int indexAfterC = index;
                    int nextC = jsStringGetc(stringValue, &index);
                    int nextW = isWordChar(nextC);
                    int isLoneSurrogate = (c >= 0xD800 && c <= 0xDFFF) || (nextC >= 0xD800 && nextC <= 0xDFFF);
                    index = indexAfterC; /* restore after peek */
                    if (w != nextW || isLoneSurrogate) {
                        if (start <= position && position < index) {
                            segmentLength = index - start;
                            isWordLike = firstWord;
                            break;
                        }
                        start = index;
                        firstWord = nextW;
                    }
                } else {
                    segmentLength = index - start;
                    isWordLike = firstWord;
                    break;
                }
            }
        }
        {
            JSValue result = createSegmentData(context, stringValue, start, segmentLength,
                                               isWordLike,
                                               s->granularity == GRANULARITY_WORD);
            context->FreeValue(stringValue);
            return result;
        }
    }
}

static JSValue jsSegmentsIterator(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSSegmentsData *seg = (JSSegmentsData*)context->GetOpaque2(thisValue, jsSegmentsClassId);
    JSValue object = JS_UNDEFINED;
    JSValue prototype;
    JSSegmentIteratorData *it;

    if (!seg)
        return JS_EXCEPTION;

    it = (JSSegmentIteratorData*)jsMallocz(context, sizeof(*it));
    if (!it)
        return JS_EXCEPTION;

    it->segmenter = context->DupValue(seg->segmenter);
    it->string = context->DupValue(seg->string);
    it->nextIndex = 0;

    prototype = context->GetClassProto(jsSegmentIteratorClassId);
    object = context->NewObjectProtoClass(prototype, jsSegmentIteratorClassId);
    context->FreeValue(prototype);
    if (JS_IsException(object))
        goto fail;
    JS_SetOpaque(object, it);
    return object;
 fail:
    context->FreeValue(it->segmenter);
    context->FreeValue(it->string);
    jsFree(context, it);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static const JSCFunctionListEntry jsSegmentsPrototypeFunctions[] = {
    JS_CFUNC_DEF("containing", 1, jsSegmentsContaining),
    JS_CFUNC_DEF("[Symbol.iterator]", 0, jsSegmentsIterator),
};

/* --------------------------------------------------------------------- */
/* SegmentIterator prototype                                             */
/* --------------------------------------------------------------------- */

static JSValue jsSegmentIteratorNext(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues,
                                         int *pdone, int magic)
{
    JSSegmentIteratorData *it = (JSSegmentIteratorData*)context->GetOpaque2(thisValue, jsSegmentIteratorClassId);
    JSSegmenterData *s;
    JSValue stringValue;
    int length, start, segmentLength, isWordLike;
    JSValue value;

    if (!it)
        return JS_EXCEPTION;

    s = (JSSegmenterData*)JS_GetOpaque(it->segmenter, jsSegmenterClassId);
    if (!s)
        return JS_EXCEPTION;

    stringValue = context->DupValue(it->string);
    length = jsStringGetLength(stringValue);

    if (it->nextIndex >= length) {
        context->FreeValue(stringValue);
        *pdone = 1;
        return JS_UNDEFINED;
    }

    if (s->granularity == GRANULARITY_SENTENCE) {
        start = 0;
        segmentLength = length;
        isWordLike = 0;
    } else if (s->granularity == GRANULARITY_GRAPHEME) {
        int index = it->nextIndex;
        start = index;
        int c = jsStringGetc(stringValue, &index);
        int previousC = c;
        int previousType = hangulJamoType(c);
        while (index < length) {
            int next_idx = index;
            int c2 = jsStringGetc(stringValue, &next_idx);
            int type2 = hangulJamoType(c2);
            if (hangulCombine(previousType, type2) ||
                isGraphemeExtender(previousC, c2)) {
                previousC = c2;
                previousType = type2;
                index = next_idx;
            } else {
                break;
            }
        }
        segmentLength = index - start;
        isWordLike = 0;
    } else { /* word */
        int index = it->nextIndex;
        int c = jsStringGetc(stringValue, &index);
        int firstWord = isWordChar(c);
        start = it->nextIndex;
        while (index < length) {
            int previousIndex = index;
            int c2 = jsStringGetc(stringValue, &index);
            if (isWordChar(c2) != firstWord) {
                index = previousIndex;
                break;
            }
        }
        segmentLength = index - start;
        isWordLike = firstWord;
    }

    it->nextIndex = start + segmentLength;

    value = createSegmentData(context, stringValue, start, segmentLength, isWordLike,
                                 s->granularity == GRANULARITY_WORD);
    context->FreeValue(stringValue);

    if (JS_IsException(value))
        return JS_EXCEPTION;

    *pdone = 0;
    return value;
}

static const JSCFunctionListEntry jsSegmentIteratorPrototypeFunctions[] = {
    JS_ITERATOR_NEXT_DEF("next", 0, jsSegmentIteratorNext, 0),
};

/* --------------------------------------------------------------------- */
/* Segmenter prototype methods                                           */
/* --------------------------------------------------------------------- */

static JSValue jsSegmenterSegment(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSSegmenterData *s = (JSSegmenterData*)context->GetOpaque2(thisValue, jsSegmenterClassId);
    JSValue stringValue, object = JS_UNDEFINED, prototype;
    JSSegmentsData *seg;

    if (!s)
        return JS_EXCEPTION;

    /* 3. Let string be ? ToString(string). */
    stringValue = context->ToString(argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED);
    if (JS_IsException(stringValue))
        return JS_EXCEPTION;

    seg = (JSSegmentsData*)jsMallocz(context, sizeof(*seg));
    if (!seg) {
        context->FreeValue(stringValue);
        return JS_EXCEPTION;
    }

    seg->segmenter = context->DupValue(thisValue);
    seg->string = stringValue;

    prototype = context->GetClassProto(jsSegmentsClassId);
    object = context->NewObjectProtoClass(prototype, jsSegmentsClassId);
    context->FreeValue(prototype);
    if (JS_IsException(object))
        goto fail;
    JS_SetOpaque(object, seg);
    return object;
 fail:
    context->FreeValue(seg->segmenter);
    context->FreeValue(seg->string);
    jsFree(context, seg);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue js_segmenter_resolvedOptions(JSContext *context, JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    JSSegmenterData *s = (JSSegmenterData*)context->GetOpaque2(thisValue, jsSegmenterClassId);
    if (!s)
        return JS_EXCEPTION;

    object = context->NewObject();
    if (JS_IsException(object))
        return JS_EXCEPTION;

    context->DefinePropertyValueStr(object, CSTR("locale"),
                               context->NewString(CString::FromNul(s->locale, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("granularity"),
                               context->NewString(granularityNames[s->granularity]), JS_PROP_C_W_E);

    return object;
}

static JSValue js_segmenter_supportedLocalesOf(JSContext *context, JSValueConst thisValue,
                                                   int argumentCount, JSValueConst *argumentValues)
{
    return js_intl_supportedLocalesOf(context, thisValue, argumentCount, argumentValues);
}

static const JSCFunctionListEntry jsSegmenterPrototypeFunctions[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Intl.Segmenter", JS_PROP_CONFIGURABLE),
    JS_CFUNC_DEF("segment", 1, jsSegmenterSegment),
    JS_CFUNC_DEF("resolvedOptions", 0, js_segmenter_resolvedOptions),
};

static const JSCFunctionListEntry jsSegmenterStaticFunctions[] = {
    JS_CFUNC_DEF("supportedLocalesOf", 1, js_segmenter_supportedLocalesOf),
};

int jsAddSegmenter(JSContext *context, JSValue intlObject)
{
    JSValue segmentsPrototype, segiterPrototype;

    JS_NewClassID(&jsSegmenterClassId, context->GetRuntime()->GetRuntimePal());
    JS_NewClassID(&jsSegmentsClassId, context->GetRuntime()->GetRuntimePal());
    JS_NewClassID(&jsSegmentIteratorClassId, context->GetRuntime()->GetRuntimePal());

    context->GetRuntime()->NewClass(jsSegmenterClassId, &jsSegmenterClass);
    context->GetRuntime()->NewClass(jsSegmentsClassId, &jsSegmentsClass);
    context->GetRuntime()->NewClass(jsSegmentIteratorClassId, &jsSegmentIteratorClass);

    /* Segments prototype */
    segmentsPrototype = context->NewObject();
    if (JS_IsException(segmentsPrototype))
        return -1;
    context->SetPropertyFunctionList(segmentsPrototype, jsSegmentsPrototypeFunctions,
                               countof(jsSegmentsPrototypeFunctions));
    context->SetClassProto(jsSegmentsClassId, segmentsPrototype);

    /* SegmentIterator prototype */
    segiterPrototype = context->NewObject();
    if (JS_IsException(segiterPrototype)) {
        context->FreeValue(segmentsPrototype);
        return -1;
    }
    context->SetPropertyFunctionList(segiterPrototype, jsSegmentIteratorPrototypeFunctions,
                               countof(jsSegmentIteratorPrototypeFunctions));
    context->SetClassProto(jsSegmentIteratorClassId, segiterPrototype);

    if (JS_IsException(jsIntlNewConstructor(context, intlObject,
                                                -1,
                                                jsSegmenterClassId, CSTR("Segmenter"),
                                                (JSCFunction *)jsSegmenterConstructor, 0,
                                                JS_CFUNC_constructor, 0,
                                                jsSegmenterStaticFunctions, countof(jsSegmenterStaticFunctions),
                                                jsSegmenterPrototypeFunctions, countof(jsSegmenterPrototypeFunctions)))) {
        return -1;
    }

    return 0;
}
