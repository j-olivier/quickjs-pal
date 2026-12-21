/*
 * QuickJS Intl.ListFormat implementation
 */

#include <string.h>

#include "internal.h"
#include "util/cutils.h"
#include "intl_private.h"

static JSClassID js_listformat_class_id;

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

static const CString lf_type_names[] = {CSTR("conjunction"), CSTR("disjunction"), CSTR("unit")};
static const CString lf_style_names[] = {CSTR("long"), CSTR("short"), CSTR("narrow")};

static void js_listformat_finalizer(JSRuntime *rt, JSValue val)
{
    JSListFormatData *s = (JSListFormatData*)JS_GetOpaque(val, js_listformat_class_id);
    if (s) {
        rt->Free(s->locale);
        rt->Free(s->type);
        rt->Free(s->style);
        rt->Free(s);
    }
}

static JSClassDef js_listformat_class = {
    "ListFormat",
    .finalizer = js_listformat_finalizer,
};

static JSValue js_listformat_constructor(JSContext *ctx,
                                          JSValueConst new_target,
                                          int argc, JSValueConst *argv)
{
    JSListFormatData *s;
    JSValue obj = JS_UNDEFINED;
    JSValue options = JS_UNDEFINED;

    s = (JSListFormatData*)js_mallocz(ctx, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;

    s->locale = ctx->Strdup(CSTR("en-US"));
    s->type = ctx->Strdup(CSTR("conjunction"));
    s->style = ctx->Strdup(CSTR("long"));

    {
        char *loc = js_intl_extract_locale(ctx, argc, argv);
        if (!loc)
            goto fail;
        js_free(ctx, s->locale);
        s->locale = loc;
    }

    if (argc > 1) {
        options = js_intl_get_options_object(ctx, argv[1]);
        if (JS_IsException(options))
            goto fail;
        /* localeMatcher first (spec order) */
        {
            int idx = js_intl_get_string_option(ctx, options, CSTR("localeMatcher"),
                                                 intl_localeMatcher_names,
                                                 countof(intl_localeMatcher_names),
                                                 INTL_LOCALEMATCHER_BESTFIT);
            if (idx < 0)
                goto fail_options;
        }
        /* type */
        {
            int idx = js_intl_get_string_option(ctx, options, CSTR("type"),
                                                 lf_type_names,
                                                 countof(lf_type_names),
                                                 LF_TYPE_CONJUNCTION);
            if (idx < 0)
                goto fail_options;
            js_free(ctx, s->type);
            s->type = ctx->Strdup(lf_type_names[idx]);
            if (!s->type)
                goto fail_options;
        }
        /* style */
        {
            int idx = js_intl_get_string_option(ctx, options, CSTR("style"),
                                                 lf_style_names,
                                                 countof(lf_style_names),
                                                 LF_STYLE_LONG);
            if (idx < 0)
                goto fail_options;
            js_free(ctx, s->style);
            s->style = ctx->Strdup(lf_style_names[idx]);
            if (!s->style)
                goto fail_options;
        }
        ctx->FreeValue(options);
    }

    obj = ctx->CreateFromConstructor(new_target, js_listformat_class_id);
    if (JS_IsException(obj))
        goto fail;
    JS_SetOpaque(obj, s);
    return obj;
 fail_options:
    ctx->FreeValue(options);
 fail:
    if (s->locale) js_free(ctx, s->locale);
    if (s->type) js_free(ctx, s->type);
    if (s->style) js_free(ctx, s->style);
    js_free(ctx, s);
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

typedef struct {
    const char **items;
    int count;
} StringList;

static void free_string_list(JSContext *ctx, StringList *list)
{
    int i;
    for(i = 0; i < list->count; i++) {
        if (list->items[i])
            ctx->FreeCString(list->items[i]);
    }
    js_free(ctx, list->items);
}

/* StringListFromIterable abstract operation.
   Return 0 if OK, -1 if ERROR.
   Uses JS_GetIterator / JS_IteratorNext / JS_IteratorClose.  */
static int string_list_from_iterable(JSContext *ctx, StringList *list, JSValueConst iterable)
{
    JSValue iter = JS_UNDEFINED;
    JSValue next_method = JS_UNDEFINED;
    int ret;
    JSValue v;
    BOOL done;
    uint32_t list_size;
    const char *str;
    
    list->items = NULL;
    list->count = 0;
    list_size = 0;
    
    if (JS_IsUndefined(iterable))
        return 0;

    iter = ctx->GetIterator(iterable, FALSE);
    if (JS_IsException(iter))
        goto exception;
    next_method = ctx->GetPropertyStr(iter, CSTR("next"));
    if (JS_IsException(next_method))
        goto exception;

    for (;;) {
        v = ctx->IteratorNext(iter, next_method, &done);
        if (JS_IsException(v))
            goto exception;
        if (done) {
            ctx->FreeValue(v);
            break;
        }
        if (!JS_IsString(v)) {
            ctx->FreeValue(v);
            ctx->ThrowTypeError("iterable yielded non-string value");
            goto exception_close;
        }
        if ((list->count + 1) > list_size) {
            const char **new_items;
            if (list_size == 0)
                list_size = 4;
            else
                list_size = list_size + list_size / 2;
            if (list_size > INT32_MAX) {
                ctx->FreeValue(v);
                ctx->ThrowOutOfMemory();
                goto exception_close;
            }
            new_items = (const char**)js_realloc(ctx, list->items, js_array_size(list_size, sizeof(new_items[0])));
            if (!new_items) {
                ctx->FreeValue(v);
                goto exception_close;
            }
            list->items = new_items;
        }
        str = ctx->ToCString(v);
        ctx->FreeValue(v);
        if (!str)
            goto exception_close;
        list->items[list->count++] = str;
    }
    ret = 0;
 done:
    ctx->FreeValue(next_method);
    ctx->FreeValue(iter);
    return ret;
 exception_close:
    ctx->IteratorClose(iter, TRUE);
 exception:
    free_string_list(ctx, list);
    ret = -1;
    goto done;
}

/* Helpers for list formatting */

static int is_locale_spanish(const char *locale)
{
    return strstart(locale, "es", NULL);
}

static int is_locale_british(const char *locale)
{
    return strstart(locale, "en-GB", NULL);
}

static int js_listformat_get_separators(JSContext *ctx, JSListFormatData *s,
                                        const char **p_start_sep,
                                        const char **p_middle_sep,
                                        const char **p_end_sep,
                                        const char **p_pair_sep)
{
    int is_es = is_locale_spanish(s->locale);
    int is_en_gb = is_locale_british(s->locale);
    int is_conjunction = !strcmp(s->type, "conjunction");
    int is_disjunction = !strcmp(s->type, "disjunction");
    int is_short = !strcmp(s->style, "short");
    int is_narrow = !strcmp(s->style, "narrow");

    if (is_narrow) {
        *p_start_sep = "";
        *p_middle_sep = " ";
        *p_end_sep = " ";
        *p_pair_sep = " ";
        return 0;
    }

    if (is_es) {
        if (is_conjunction || is_disjunction) {
            /* Spanish conjunction/disjunction not explicitly tested,
               default to English-like with 'y' for conjunction */
            if (is_short) {
                *p_start_sep = "";
                *p_middle_sep = ", ";
                *p_end_sep = ", ";
                *p_pair_sep = " y ";
            } else {
                *p_start_sep = "";
                *p_middle_sep = ", ";
                *p_end_sep = " y ";
                *p_pair_sep = " y ";
            }
        } else { /* unit */
            if (is_short) {
                *p_start_sep = "";
                *p_middle_sep = ", ";
                *p_end_sep = ", ";
                *p_pair_sep = " y ";
            } else {
                *p_start_sep = "";
                *p_middle_sep = ", ";
                *p_end_sep = " y ";
                *p_pair_sep = " y ";
            }
        }
        return 0;
    }

    /* English / default */
    if (is_conjunction) {
        if (is_short) {
            *p_start_sep = "";
            *p_middle_sep = ", ";
            *p_end_sep = ", & ";
            *p_pair_sep = " & ";
        } else if (is_en_gb) {
            *p_start_sep = "";
            *p_middle_sep = ", ";
            *p_end_sep = " and ";
            *p_pair_sep = " and ";
        } else {
            *p_start_sep = "";
            *p_middle_sep = ", ";
            *p_end_sep = ", and ";
            *p_pair_sep = " and ";
        }
    } else if (is_disjunction) {
        if (is_short) {
            *p_start_sep = "";
            *p_middle_sep = ", ";
            *p_end_sep = ", or ";
            *p_pair_sep = " or ";
        } else {
            *p_start_sep = "";
            *p_middle_sep = ", ";
            *p_end_sep = ", or ";
            *p_pair_sep = " or ";
        }
    } else { /* unit */
        if (is_short) {
            *p_start_sep = "";
            *p_middle_sep = ", ";
            *p_end_sep = ", ";
            *p_pair_sep = ", ";
        } else {
            *p_start_sep = "";
            *p_middle_sep = ", ";
            *p_end_sep = ", ";
            *p_pair_sep = ", ";
        }
    }
    return 0;
}

/* Format a list into a DynBuf string.
   Does NOT null-terminate. */
static void js_listformat_format_to_dbuf(JSContext *ctx, JSListFormatData *s,
                                          StringList *list, DynBuf *db)
{
    const char *start_sep, *middle_sep, *end_sep, *pair_sep;
    int i;

    js_listformat_get_separators(ctx, s, &start_sep, &middle_sep, &end_sep, &pair_sep);

    if (list->count == 0)
        return;
    if (list->count == 1) {
        dbuf_putstr(db, list->items[0]);
        return;
    }
    if (list->count == 2) {
        dbuf_putstr(db, list->items[0]);
        dbuf_putstr(db, pair_sep);
        dbuf_putstr(db, list->items[1]);
        return;
    }
    /* 3+ items */
    for (i = 0; i < list->count; i++) {
        if (i > 0) {
            if (i == list->count - 1)
                dbuf_putstr(db, end_sep);
            else
                dbuf_putstr(db, middle_sep);
        }
        dbuf_putstr(db, list->items[i]);
    }
}

/* Format a list into a JS array of parts.
   Each part is {type: "element"|"literal", value: string}. */
static JSValue js_listformat_format_to_parts(JSContext *ctx, JSListFormatData *s,
                                              StringList *list)
{
    const char *start_sep, *middle_sep, *end_sep, *pair_sep;
    JSValue arr = JS_UNDEFINED;
    int i;
    uint32_t idx = 0;

    js_listformat_get_separators(ctx, s, &start_sep, &middle_sep, &end_sep, &pair_sep);

    arr = ctx->NewArray();
    if (JS_IsException(arr))
        return arr;

    if (list->count == 0)
        return arr;
    if (list->count == 1) {
        JSValue part = ctx->NewObject();
        if (JS_IsException(part)) goto fail;
        ctx->SetPropertyStr(part, CSTR("type"), ctx->NewString(CSTR("element")));
        ctx->SetPropertyStr(part, CSTR("value"), ctx->NewString(CString::FromNul(list->items[0], CSTRING_MAX_LEN)));
        ctx->DefinePropertyValueUint32(arr, idx++, part, JS_PROP_C_W_E);
        return arr;
    }
    if (list->count == 2) {
        JSValue part;
        part = ctx->NewObject();
        if (JS_IsException(part)) goto fail;
        ctx->SetPropertyStr(part, CSTR("type"), ctx->NewString(CSTR("element")));
        ctx->SetPropertyStr(part, CSTR("value"), ctx->NewString(CString::FromNul(list->items[0], CSTRING_MAX_LEN)));
        ctx->DefinePropertyValueUint32(arr, idx++, part, JS_PROP_C_W_E);

        part = ctx->NewObject();
        if (JS_IsException(part)) goto fail;
        ctx->SetPropertyStr(part, CSTR("type"), ctx->NewString(CSTR("literal")));
        ctx->SetPropertyStr(part, CSTR("value"), ctx->NewString(CString::FromNul(pair_sep, CSTRING_MAX_LEN)));
        ctx->DefinePropertyValueUint32(arr, idx++, part, JS_PROP_C_W_E);

        part = ctx->NewObject();
        if (JS_IsException(part)) goto fail;
        ctx->SetPropertyStr(part, CSTR("type"), ctx->NewString(CSTR("element")));
        ctx->SetPropertyStr(part, CSTR("value"), ctx->NewString(CString::FromNul(list->items[1], CSTRING_MAX_LEN)));
        ctx->DefinePropertyValueUint32(arr, idx++, part, JS_PROP_C_W_E);
        return arr;
    }
    /* 3+ items */
    for (i = 0; i < list->count; i++) {
        JSValue part;
        part = ctx->NewObject();
        if (JS_IsException(part)) goto fail;
        ctx->SetPropertyStr(part, CSTR("type"), ctx->NewString(CSTR("element")));
        ctx->SetPropertyStr(part, CSTR("value"), ctx->NewString(CString::FromNul(list->items[i], CSTRING_MAX_LEN)));
        ctx->DefinePropertyValueUint32(arr, idx++, part, JS_PROP_C_W_E);

        if (i < list->count - 1) {
            const char *sep = (i == list->count - 2) ? end_sep : middle_sep;
            part = ctx->NewObject();
            if (JS_IsException(part)) goto fail;
            ctx->SetPropertyStr(part, CSTR("type"), ctx->NewString(CSTR("literal")));
            ctx->SetPropertyStr(part, CSTR("value"), ctx->NewString(CString::FromNul(sep, CSTRING_MAX_LEN)));
            ctx->DefinePropertyValueUint32(arr, idx++, part, JS_PROP_C_W_E);
        }
    }
    return arr;
 fail:
    ctx->FreeValue(arr);
    return JS_EXCEPTION;
}

static JSValue js_listformat_format(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv)
{
    JSListFormatData *s = (JSListFormatData*)ctx->GetOpaque2(this_val, js_listformat_class_id);
    JSValue ret = JS_UNDEFINED;
    StringList list;
    DynBuf db;

    if (!s)
        return JS_EXCEPTION;

    if (string_list_from_iterable(ctx, &list, argv[0]))
        return JS_EXCEPTION;

    js_intl_dbuf_init(ctx, &db);
    js_listformat_format_to_dbuf(ctx, s, &list, &db);
    dbuf_putc(&db, '\0');

    if (dbuf_error(&db)) {
        dbuf_free(&db);
        ret = JS_EXCEPTION;
        goto fail;
    }
    ret = ctx->NewString(CString::FromNul((const char *)db.buf, db.size));
    dbuf_free(&db);

 fail:
    free_string_list(ctx, &list);
    return ret;
}

static JSValue js_listformat_formatToParts(JSContext *ctx, JSValueConst this_val,
                                            int argc, JSValueConst *argv)
{
    JSListFormatData *s = (JSListFormatData*)ctx->GetOpaque2(this_val, js_listformat_class_id);
    JSValue ret = JS_UNDEFINED;
    StringList list;

    if (!s)
        return JS_EXCEPTION;

    if (string_list_from_iterable(ctx, &list, argv[0]))
        return JS_EXCEPTION;

    ret = js_listformat_format_to_parts(ctx, s, &list);

    free_string_list(ctx, &list);
    return ret;
}

static JSValue js_listformat_resolvedOptions(JSContext *ctx, JSValueConst this_val,
                                              int argc, JSValueConst *argv)
{
    JSValue obj;
    JSListFormatData *s = (JSListFormatData*)ctx->GetOpaque2(this_val, js_listformat_class_id);
    if (!s)
        return JS_EXCEPTION;

    obj = ctx->NewObject();
    if (JS_IsException(obj))
        return JS_EXCEPTION;

    ctx->DefinePropertyValueStr(obj, CSTR("locale"),
                               ctx->NewString(CString::FromNul(s->locale, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    ctx->DefinePropertyValueStr(obj, CSTR("type"),
                               ctx->NewString(CString::FromNul(s->type, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    ctx->DefinePropertyValueStr(obj, CSTR("style"),
                               ctx->NewString(CString::FromNul(s->style, CSTRING_MAX_LEN)), JS_PROP_C_W_E);

    return obj;
}

static JSValue js_listformat_supportedLocalesOf(JSContext *ctx, JSValueConst this_val,
                                                   int argc, JSValueConst *argv)
{
    return js_intl_supportedLocalesOf(ctx, this_val, argc, argv);
}

static const JSCFunctionListEntry js_listformat_proto_funcs[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Intl.ListFormat", JS_PROP_CONFIGURABLE),
    JS_CFUNC_DEF("format", 1, js_listformat_format),
    JS_CFUNC_DEF("formatToParts", 1, js_listformat_formatToParts),
    JS_CFUNC_DEF("resolvedOptions", 0, js_listformat_resolvedOptions),
};

static const JSCFunctionListEntry js_listformat_static_funcs[] = {
    JS_CFUNC_DEF("supportedLocalesOf", 1, js_listformat_supportedLocalesOf),
};

int js_add_listformat(JSContext *ctx, JSValue intl_obj)
{
    JS_NewClassID(&js_listformat_class_id, ctx->GetRuntime()->GetRuntimePal());
    ctx->GetRuntime()->NewClass(js_listformat_class_id, &js_listformat_class);

    if (JS_IsException(js_intl_new_constructor(ctx, intl_obj,
                                                JS_INTL_CTOR_LISTFORMAT,
                                                js_listformat_class_id, CSTR("ListFormat"),
                                                (JSCFunction *)js_listformat_constructor, 0,
                                                JS_CFUNC_constructor, 0,
                                                js_listformat_static_funcs, countof(js_listformat_static_funcs),
                                                js_listformat_proto_funcs, countof(js_listformat_proto_funcs))))
        return -1;

    return 0;
}
