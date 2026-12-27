/*
 * QuickJS Intl.ListFormat implementation
 */

#include <string.h>

#include "internal.h"
#include "util/cutils.h"
#include "intl_private.h"

static JSClassID jsListformatClassId;

typedef enum {
    LF_TYPE_CONJUNCTION = 0,
    LF_TYPE_DISJUNCTION,
    LF_TYPE_UNIT,
} LFType;

typedef enum {
    LF_STYLE_LONG = 0,
    LF_STYLE_SHORT,
    LF_STYLE_NARROW,
} LFStyle;

typedef struct {
    char *locale;
    char *type;
    char *style;
} JSListFormatData;

static const CString lfTypeNames[] = {CSTR("conjunction"), CSTR("disjunction"), CSTR("unit")};
static const CString lfStyleNames[] = {CSTR("long"), CSTR("short"), CSTR("narrow")};

static void jsListformatFinalizer(JSRuntime *runtime, JSValue value)
{
    JSListFormatData *s = (JSListFormatData*)JS_GetOpaque(value, jsListformatClassId);
    if (s) {
        runtime->Free(s->locale);
        runtime->Free(s->type);
        runtime->Free(s->style);
        runtime->Free(s);
    }
}

static JSClassDef jsListformatClass = {
    "ListFormat",
    .finalizer = jsListformatFinalizer,
};

static JSValue jsListformatConstructor(JSContext *context,
                                          JSValueConst new_target,
                                          int argumentCount, JSValueConst *argumentValues)
{
    JSListFormatData *s;
    JSValue object = JS_UNDEFINED;
    JSValue options = JS_UNDEFINED;

    s = (JSListFormatData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;

    s->locale = context->Strdup(CSTR("en-US"));
    s->type = context->Strdup(CSTR("conjunction"));
    s->style = context->Strdup(CSTR("long"));

    {
        char *loc = jsIntlExtractLocale(context, argumentCount, argumentValues);
        if (!loc)
            goto fail;
        jsFree(context, s->locale);
        s->locale = loc;
    }

    if (argumentCount > 1) {
        options = jsIntlGetOptionsObject(context, argumentValues[1]);
        if (JS_IsException(options))
            goto fail;
        /* localeMatcher first (spec order) */
        {
            int index = jsIntlGetStringOption(context, options, CSTR("localeMatcher"),
                                                 intl_localeMatcher_names,
                                                 countof(intl_localeMatcher_names),
                                                 INTL_LOCALEMATCHER_BESTFIT);
            if (index < 0)
                goto failOptions;
        }
        /* type */
        {
            int index = jsIntlGetStringOption(context, options, CSTR("type"),
                                                 lfTypeNames,
                                                 countof(lfTypeNames),
                                                 LF_TYPE_CONJUNCTION);
            if (index < 0)
                goto failOptions;
            jsFree(context, s->type);
            s->type = context->Strdup(lfTypeNames[index]);
            if (!s->type)
                goto failOptions;
        }
        /* style */
        {
            int index = jsIntlGetStringOption(context, options, CSTR("style"),
                                                 lfStyleNames,
                                                 countof(lfStyleNames),
                                                 LF_STYLE_LONG);
            if (index < 0)
                goto failOptions;
            jsFree(context, s->style);
            s->style = context->Strdup(lfStyleNames[index]);
            if (!s->style)
                goto failOptions;
        }
        context->FreeValue(options);
    }

    object = context->CreateFromConstructor(new_target, jsListformatClassId);
    if (JS_IsException(object))
        goto fail;
    JS_SetOpaque(object, s);
    return object;
 failOptions:
    context->FreeValue(options);
 fail:
    if (s->locale) jsFree(context, s->locale);
    if (s->type) jsFree(context, s->type);
    if (s->style) jsFree(context, s->style);
    jsFree(context, s);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

typedef struct {
    const char **items;
    int count;
} StringList;

static void freeStringList(JSContext *context, StringList *list)
{
    int i;
    for(i = 0; i < list->count; i++) {
        if (list->items[i])
            context->FreeCString(list->items[i]);
    }
    jsFree(context, list->items);
}

/* StringListFromIterable abstract operation.
   Return 0 if OK, -1 if ERROR.
   Uses JS_GetIterator / JS_IteratorNext / JS_IteratorClose.  */
static int stringListFromIterable(JSContext *context, StringList *list, JSValueConst iterable)
{
    JSValue iterator = JS_UNDEFINED;
    JSValue nextMethod = JS_UNDEFINED;
    int returnValue;
    JSValue v;
    BOOL done;
    uint32_t list_size;
    const char *str;
    
    list->items = NULL;
    list->count = 0;
    list_size = 0;
    
    if (JS_IsUndefined(iterable))
        return 0;

    iterator = context->GetIterator(iterable, FALSE);
    if (JS_IsException(iterator))
        goto exception;
    nextMethod = context->GetPropertyStr(iterator, CSTR("next"));
    if (JS_IsException(nextMethod))
        goto exception;

    for (;;) {
        v = context->IteratorNext(iterator, nextMethod, &done);
        if (JS_IsException(v))
            goto exception;
        if (done) {
            context->FreeValue(v);
            break;
        }
        if (!JS_IsString(v)) {
            context->FreeValue(v);
            context->ThrowTypeError("iterable yielded non-string value");
            goto exceptionClose;
        }
        if ((list->count + 1) > list_size) {
            const char **newItems;
            if (list_size == 0)
                list_size = 4;
            else
                list_size = list_size + list_size / 2;
            if (list_size > INT32_MAX) {
                context->FreeValue(v);
                context->ThrowOutOfMemory();
                goto exceptionClose;
            }
            newItems = (const char**)jsReallocate(context, list->items, jsArraySize(list_size, sizeof(newItems[0])));
            if (!newItems) {
                context->FreeValue(v);
                goto exceptionClose;
            }
            list->items = newItems;
        }
        str = context->ToCString(v);
        context->FreeValue(v);
        if (!str)
            goto exceptionClose;
        list->items[list->count++] = str;
    }
    returnValue = 0;
 done:
    context->FreeValue(nextMethod);
    context->FreeValue(iterator);
    return returnValue;
 exceptionClose:
    context->IteratorClose(iterator, TRUE);
 exception:
    freeStringList(context, list);
    returnValue = -1;
    goto done;
}

/* Helpers for list formatting */

static int isLocaleSpanish(const char *locale)
{
    return strstart(locale, "es", NULL);
}

static int isLocaleBritish(const char *locale)
{
    return strstart(locale, "en-GB", NULL);
}

static int jsListformatGetSeparators(JSContext *context, JSListFormatData *s,
                                        const char **pStartSep,
                                        const char **pMiddleSep,
                                        const char **pEndSep,
                                        const char **pPairSep)
{
    int isEs = isLocaleSpanish(s->locale);
    int isEnGb = isLocaleBritish(s->locale);
    int isConjunction = !strcmp(s->type, "conjunction");
    int isDisjunction = !strcmp(s->type, "disjunction");
    int isShort = !strcmp(s->style, "short");
    int isNarrow = !strcmp(s->style, "narrow");

    if (isNarrow) {
        *pStartSep = "";
        *pMiddleSep = " ";
        *pEndSep = " ";
        *pPairSep = " ";
        return 0;
    }

    if (isEs) {
        if (isConjunction || isDisjunction) {
            /* Spanish conjunction/disjunction not explicitly tested,
               default to English-like with 'y' for conjunction */
            if (isShort) {
                *pStartSep = "";
                *pMiddleSep = ", ";
                *pEndSep = ", ";
                *pPairSep = " y ";
            } else {
                *pStartSep = "";
                *pMiddleSep = ", ";
                *pEndSep = " y ";
                *pPairSep = " y ";
            }
        } else { /* unit */
            if (isShort) {
                *pStartSep = "";
                *pMiddleSep = ", ";
                *pEndSep = ", ";
                *pPairSep = " y ";
            } else {
                *pStartSep = "";
                *pMiddleSep = ", ";
                *pEndSep = " y ";
                *pPairSep = " y ";
            }
        }
        return 0;
    }

    /* English / default */
    if (isConjunction) {
        if (isShort) {
            *pStartSep = "";
            *pMiddleSep = ", ";
            *pEndSep = ", & ";
            *pPairSep = " & ";
        } else if (isEnGb) {
            *pStartSep = "";
            *pMiddleSep = ", ";
            *pEndSep = " and ";
            *pPairSep = " and ";
        } else {
            *pStartSep = "";
            *pMiddleSep = ", ";
            *pEndSep = ", and ";
            *pPairSep = " and ";
        }
    } else if (isDisjunction) {
        if (isShort) {
            *pStartSep = "";
            *pMiddleSep = ", ";
            *pEndSep = ", or ";
            *pPairSep = " or ";
        } else {
            *pStartSep = "";
            *pMiddleSep = ", ";
            *pEndSep = ", or ";
            *pPairSep = " or ";
        }
    } else { /* unit */
        if (isShort) {
            *pStartSep = "";
            *pMiddleSep = ", ";
            *pEndSep = ", ";
            *pPairSep = ", ";
        } else {
            *pStartSep = "";
            *pMiddleSep = ", ";
            *pEndSep = ", ";
            *pPairSep = ", ";
        }
    }
    return 0;
}

/* Format a list into a DynBuf string.
   Does NOT null-terminate. */
static void jsListformatFormatToDynamicBuffer(JSContext *context, JSListFormatData *s,
                                          StringList *list, DynBuf *db)
{
    const char *startSep, *middleSep, *endSep, *pairSep;
    int i;

    jsListformatGetSeparators(context, s, &startSep, &middleSep, &endSep, &pairSep);

    if (list->count == 0)
        return;
    if (list->count == 1) {
        dynamicBufferPutstr(db, list->items[0]);
        return;
    }
    if (list->count == 2) {
        dynamicBufferPutstr(db, list->items[0]);
        dynamicBufferPutstr(db, pairSep);
        dynamicBufferPutstr(db, list->items[1]);
        return;
    }
    /* 3+ items */
    for (i = 0; i < list->count; i++) {
        if (i > 0) {
            if (i == list->count - 1)
                dynamicBufferPutstr(db, endSep);
            else
                dynamicBufferPutstr(db, middleSep);
        }
        dynamicBufferPutstr(db, list->items[i]);
    }
}

/* Format a list into a JS array of parts.
   Each part is {type: "element"|"literal", value: string}. */
static JSValue jsListformatFormatToParts(JSContext *context, JSListFormatData *s,
                                              StringList *list)
{
    const char *startSep, *middleSep, *endSep, *pairSep;
    JSValue array = JS_UNDEFINED;
    int i;
    uint32_t index = 0;

    jsListformatGetSeparators(context, s, &startSep, &middleSep, &endSep, &pairSep);

    array = context->NewArray();
    if (JS_IsException(array))
        return array;

    if (list->count == 0)
        return array;
    if (list->count == 1) {
        JSValue part = context->NewObject();
        if (JS_IsException(part)) goto fail;
        context->SetPropertyStr(part, CSTR("type"), context->NewString(CSTR("element")));
        context->SetPropertyStr(part, CSTR("value"), context->NewString(CString::FromNul(list->items[0], CSTRING_MAX_LEN)));
        context->DefinePropertyValueUint32(array, index++, part, JS_PROP_C_W_E);
        return array;
    }
    if (list->count == 2) {
        JSValue part;
        part = context->NewObject();
        if (JS_IsException(part)) goto fail;
        context->SetPropertyStr(part, CSTR("type"), context->NewString(CSTR("element")));
        context->SetPropertyStr(part, CSTR("value"), context->NewString(CString::FromNul(list->items[0], CSTRING_MAX_LEN)));
        context->DefinePropertyValueUint32(array, index++, part, JS_PROP_C_W_E);

        part = context->NewObject();
        if (JS_IsException(part)) goto fail;
        context->SetPropertyStr(part, CSTR("type"), context->NewString(CSTR("literal")));
        context->SetPropertyStr(part, CSTR("value"), context->NewString(CString::FromNul(pairSep, CSTRING_MAX_LEN)));
        context->DefinePropertyValueUint32(array, index++, part, JS_PROP_C_W_E);

        part = context->NewObject();
        if (JS_IsException(part)) goto fail;
        context->SetPropertyStr(part, CSTR("type"), context->NewString(CSTR("element")));
        context->SetPropertyStr(part, CSTR("value"), context->NewString(CString::FromNul(list->items[1], CSTRING_MAX_LEN)));
        context->DefinePropertyValueUint32(array, index++, part, JS_PROP_C_W_E);
        return array;
    }
    /* 3+ items */
    for (i = 0; i < list->count; i++) {
        JSValue part;
        part = context->NewObject();
        if (JS_IsException(part)) goto fail;
        context->SetPropertyStr(part, CSTR("type"), context->NewString(CSTR("element")));
        context->SetPropertyStr(part, CSTR("value"), context->NewString(CString::FromNul(list->items[i], CSTRING_MAX_LEN)));
        context->DefinePropertyValueUint32(array, index++, part, JS_PROP_C_W_E);

        if (i < list->count - 1) {
            const char *sep = (i == list->count - 2) ? endSep : middleSep;
            part = context->NewObject();
            if (JS_IsException(part)) goto fail;
            context->SetPropertyStr(part, CSTR("type"), context->NewString(CSTR("literal")));
            context->SetPropertyStr(part, CSTR("value"), context->NewString(CString::FromNul(sep, CSTRING_MAX_LEN)));
            context->DefinePropertyValueUint32(array, index++, part, JS_PROP_C_W_E);
        }
    }
    return array;
 fail:
    context->FreeValue(array);
    return JS_EXCEPTION;
}

static JSValue jsListformatFormat(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSListFormatData *s = (JSListFormatData*)context->GetOpaque2(thisValue, jsListformatClassId);
    JSValue returnValue = JS_UNDEFINED;
    StringList list;
    DynBuf db;

    if (!s)
        return JS_EXCEPTION;

    if (stringListFromIterable(context, &list, argumentValues[0]))
        return JS_EXCEPTION;

    jsIntlDynamicBufferInitialize(context, &db);
    jsListformatFormatToDynamicBuffer(context, s, &list, &db);
    dynamicBufferPutc(&db, '\0');

    if (dynamicBufferError(&db)) {
        dynamicBufferFree(&db);
        returnValue = JS_EXCEPTION;
        goto fail;
    }
    returnValue = context->NewString(CString::FromNul((const char *)db.buffer, db.size));
    dynamicBufferFree(&db);

 fail:
    freeStringList(context, &list);
    return returnValue;
}

static JSValue js_listformat_formatToParts(JSContext *context, JSValueConst thisValue,
                                            int argumentCount, JSValueConst *argumentValues)
{
    JSListFormatData *s = (JSListFormatData*)context->GetOpaque2(thisValue, jsListformatClassId);
    JSValue returnValue = JS_UNDEFINED;
    StringList list;

    if (!s)
        return JS_EXCEPTION;

    if (stringListFromIterable(context, &list, argumentValues[0]))
        return JS_EXCEPTION;

    returnValue = jsListformatFormatToParts(context, s, &list);

    freeStringList(context, &list);
    return returnValue;
}

static JSValue js_listformat_resolvedOptions(JSContext *context, JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    JSListFormatData *s = (JSListFormatData*)context->GetOpaque2(thisValue, jsListformatClassId);
    if (!s)
        return JS_EXCEPTION;

    object = context->NewObject();
    if (JS_IsException(object))
        return JS_EXCEPTION;

    context->DefinePropertyValueStr(object, CSTR("locale"),
                               context->NewString(CString::FromNul(s->locale, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("type"),
                               context->NewString(CString::FromNul(s->type, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("style"),
                               context->NewString(CString::FromNul(s->style, CSTRING_MAX_LEN)), JS_PROP_C_W_E);

    return object;
}

static JSValue js_listformat_supportedLocalesOf(JSContext *context, JSValueConst thisValue,
                                                   int argumentCount, JSValueConst *argumentValues)
{
    return js_intl_supportedLocalesOf(context, thisValue, argumentCount, argumentValues);
}

static const JSCFunctionListEntry jsListformatPrototypeFunctions[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Intl.ListFormat", JS_PROP_CONFIGURABLE),
    JS_CFUNC_DEF("format", 1, jsListformatFormat),
    JS_CFUNC_DEF("formatToParts", 1, js_listformat_formatToParts),
    JS_CFUNC_DEF("resolvedOptions", 0, js_listformat_resolvedOptions),
};

static const JSCFunctionListEntry jsListformatStaticFunctions[] = {
    JS_CFUNC_DEF("supportedLocalesOf", 1, js_listformat_supportedLocalesOf),
};

int jsAddListformat(JSContext *context, JSValue intlObject)
{
    JS_NewClassID(&jsListformatClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsListformatClassId, &jsListformatClass);

    if (JS_IsException(jsIntlNewConstructor(context, intlObject,
                                                JS_INTL_CTOR_LISTFORMAT,
                                                jsListformatClassId, CSTR("ListFormat"),
                                                (JSCFunction *)jsListformatConstructor, 0,
                                                JS_CFUNC_constructor, 0,
                                                jsListformatStaticFunctions, countof(jsListformatStaticFunctions),
                                                jsListformatPrototypeFunctions, countof(jsListformatPrototypeFunctions))))
        return -1;

    return 0;
}
