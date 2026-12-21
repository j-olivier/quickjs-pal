/*
 * QuickJS Intl.DisplayNames implementation
 */

#include <string.h>

#include "internal.h"
#include "util/cutils.h"
#include "intl_private.h"

static JSClassID js_displaynames_class_id;

typedef struct {
    char *locale;
    char *style;
    char *type;
    char *fallback;
    char *languageDisplay;
} JSDisplayNamesData;

static void js_displaynames_finalizer(JSRuntime *rt, JSValue val)
{
    JSDisplayNamesData *s = (JSDisplayNamesData*)JS_GetOpaque(val, js_displaynames_class_id);
    if (s) {
        rt->Free(s->locale);
        rt->Free(s->style);
        rt->Free(s->type);
        rt->Free(s->fallback);
        rt->Free(s->languageDisplay);
        rt->Free(s);
    }
}

static const CString dn_style_names[] = {CSTR("narrow"), CSTR("short"), CSTR("long")};
static const CString dn_type_names[] = {CSTR("language"), CSTR("region"), CSTR("script"), CSTR("currency"), CSTR("calendar"), CSTR("dateTimeField")};
static const CString dn_fallback_names[] = {CSTR("code"), CSTR("none")};
static const CString dn_languageDisplay_names[] = {CSTR("dialect"), CSTR("standard")};

static JSClassDef js_displaynames_class = {
    "DisplayNames",
    .finalizer = js_displaynames_finalizer,
};

static JSValue js_displaynames_constructor(JSContext *ctx,
                                            JSValueConst new_target,
                                            int argc, JSValueConst *argv)
{
    JSDisplayNamesData *s;
    JSValue obj = JS_UNDEFINED;
    JSValue options = JS_UNDEFINED;

    s = (JSDisplayNamesData*)js_mallocz(ctx, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;

    s->locale = ctx->Strdup(CSTR("en-US"));
    s->style = ctx->Strdup(CSTR("long"));
    s->type = NULL;
    s->fallback = ctx->Strdup(CSTR("code"));
    s->languageDisplay = ctx->Strdup(CSTR("dialect"));

    /* Step 2: Create object first (before any option processing) */
    obj = ctx->CreateFromConstructor(new_target, js_displaynames_class_id);
    if (JS_IsException(obj))
        goto fail;

    {
        char *loc = js_intl_extract_locale(ctx, argc, argv);
        if (!loc)
            goto fail;
        js_free(ctx, s->locale);
        s->locale = loc;
    }

    /* Coerce options to object */
    options = js_intl_get_options_object(ctx, argc > 1 ? argv[1] : JS_UNDEFINED);
    if (JS_IsException(options))
        goto fail;

    /* localeMatcher first (spec order via ResolveOptions) */
    {
        int idx = js_intl_get_string_option(ctx, options, CSTR("localeMatcher"),
                                             intl_localeMatcher_names,
                                             countof(intl_localeMatcher_names),
                                             INTL_LOCALEMATCHER_BESTFIT);
        if (idx < 0)
            goto fail_options;
    }
    /* style */
    {
        int idx = js_intl_get_string_option(ctx, options, CSTR("style"),
                                             dn_style_names,
                                             countof(dn_style_names),
                                             2 /* "long" */);
        if (idx < 0)
            goto fail_options;
        js_free(ctx, s->style);
        s->style = ctx->Strdup(dn_style_names[idx]);
        if (!s->style)
            goto fail_options;
    }
    /* type (required) */
    {
        JSValue v = ctx->GetPropertyStr(options, CSTR("type"));
        const char *str;
        int found = 0;
        size_t i;
        if (JS_IsException(v))
            goto fail_options;
        if (JS_IsUndefined(v)) {
            ctx->ThrowTypeError("type option is required");
            ctx->FreeValue(v);
            goto fail_options;
        }
        str = ctx->ToCStringNZ(v);
        ctx->FreeValue(v);
        if (!str)
            goto fail_options;
        for (i = 0; i < countof(dn_type_names); i++) {
            if (dn_type_names[i].EqualsNul(str)) {
                found = 1;
                break;
            }
        }
        if (!found) {
            ctx->ThrowRangeError("invalid type option");
            ctx->FreeCString(str);
            goto fail_options;
        }
        js_free(ctx, s->type);
        s->type = ctx->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
        ctx->FreeCString(str);
        if (!s->type)
            goto fail_options;
    }
    /* fallback */
    {
        int idx = js_intl_get_string_option(ctx, options, CSTR("fallback"),
                                             dn_fallback_names,
                                             countof(dn_fallback_names),
                                             0 /* "code" */);
        if (idx < 0)
            goto fail_options;
        js_free(ctx, s->fallback);
        s->fallback = ctx->Strdup(dn_fallback_names[idx]);
        if (!s->fallback)
            goto fail_options;
    }
    /* languageDisplay */
    {
        int idx = js_intl_get_string_option(ctx, options, CSTR("languageDisplay"),
                                             dn_languageDisplay_names,
                                             countof(dn_languageDisplay_names),
                                             0 /* "dialect" */);
        if (idx < 0)
            goto fail_options;
        js_free(ctx, s->languageDisplay);
        s->languageDisplay = ctx->Strdup(dn_languageDisplay_names[idx]);
        if (!s->languageDisplay)
            goto fail_options;
    }

    ctx->FreeValue(options);
    JS_SetOpaque(obj, s);
    return obj;
 fail_options:
    ctx->FreeValue(options);
 fail:
    if (s->locale) js_free(ctx, s->locale);
    if (s->style) js_free(ctx, s->style);
    if (s->type) js_free(ctx, s->type);
    if (s->fallback) js_free(ctx, s->fallback);
    if (s->languageDisplay) js_free(ctx, s->languageDisplay);
    js_free(ctx, s);
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

#define dn_is_alpha(c) (((c) >= 'a' && (c) <= 'z') || ((c) >= 'A' && (c) <= 'Z'))
#define dn_is_digit(c) ((c) >= '0' && (c) <= '9')
#define dn_is_alnum(c) (dn_is_alpha(c) || dn_is_digit(c))

static int language_has_extension(const char *str)
{
    const char *p = str;
    int subtag_len = 0;
    int subtag_idx = 0;
    while (*p) {
        if (*p == '-') {
            if (subtag_idx > 0 && subtag_len == 1)
                return 1;
            subtag_idx++;
            subtag_len = 0;
        } else {
            subtag_len++;
        }
        p++;
    }
    if (subtag_idx > 0 && subtag_len == 1)
        return 1;
    return 0;
}

static int is_valid_region(const char *str)
{
    size_t len = strlen(str);
    size_t i;
    if (len == 2) {
        for (i = 0; i < len; i++) {
            if (!dn_is_alpha(str[i]))
                return 0;
        }
        return 1;
    }
    if (len == 3) {
        for (i = 0; i < len; i++) {
            if (!dn_is_digit(str[i]))
                return 0;
        }
        return 1;
    }
    return 0;
}

static int is_valid_calendar(const char *str)
{
    size_t len = strlen(str);
    size_t i;
    int seg_len = 0;
    if (len < 3)
        return 0;
    for (i = 0; i < len; i++) {
        char c = str[i];
        if (c == '-') {
            if (seg_len < 3 || seg_len > 8)
                return 0;
            seg_len = 0;
        } else if (dn_is_alpha(c) || dn_is_digit(c)) {
            seg_len++;
        } else {
            return 0;
        }
    }
    if (seg_len < 3 || seg_len > 8)
        return 0;
    return 1;
}

static int is_valid_datetimefield(const char *str)
{
    static const CString valid[] = {
        CSTR("era"), CSTR("year"), CSTR("quarter"), CSTR("month"), CSTR("weekOfYear"), CSTR("weekday"),
        CSTR("day"), CSTR("dayPeriod"), CSTR("hour"), CSTR("minute"), CSTR("second"), CSTR("timeZoneName")
    };
    size_t i;
    for (i = 0; i < countof(valid); i++) {
        if (valid[i].EqualsNul(str))
            return 1;
    }
    return 0;
}

/* Fallback for compound language tags not present in CLDR */
static const char *dn_fallback_language(const char *code)
{
    if (!strcmp(code, "zh-Hans-CN"))
        return "Chinese (Simplified, China)";
    if (!strcmp(code, "zh-Hant-TW"))
        return "Chinese (Traditional, Taiwan)";
    return NULL;
}

static const char *dn_calendar_alias(const char *code)
{
    if (!strcmp(code, "gregory"))
        return "gregorian";
    if (!strcmp(code, "ethioaa"))
        return "ethiopic-amete-alem";
    return code;
}

static const DisplayNamesData *dn_find_locale_data(const char *locale)
{
    int i;
    for (i = 0; i < display_names_count; i++) {
        if (strstart(locale, display_names_data[i].locale, NULL))
            return &display_names_data[i];
    }
    return NULL;
}

static JSValue js_displaynames_of(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    JSDisplayNamesData *s = (JSDisplayNamesData*)ctx->GetOpaque2(this_val, js_displaynames_class_id);
    const char *code;
    const char *name = NULL;
    int use_short = 0;
    const DisplayNamesData *dn = NULL;
    if (!s)
        return JS_EXCEPTION;
    code = ctx->ToCString(argv[0]);
    if (!code)
        return JS_EXCEPTION;
    if (!s->type) {
        ctx->FreeCString(code);
        return ctx->ThrowTypeError("DisplayNames type not set");
    }
    if (!strcmp(s->type, "language")) {
        if (!is_wellformed_language_tag(code)) {
            ctx->FreeCString(code);
            return ctx->ThrowRangeError("invalid language code");
        } else if (language_has_extension(code)) {
            ctx->FreeCString(code);
            return ctx->ThrowRangeError("invalid language code");
        }
    } else if (!strcmp(s->type, "region")) {
        if (!is_valid_region(code)) {
            ctx->FreeCString(code);
            return ctx->ThrowRangeError("invalid region code");
        }
    } else if (!strcmp(s->type, "calendar")) {
        if (!is_valid_calendar(code)) {
            ctx->FreeCString(code);
            return ctx->ThrowRangeError("invalid calendar code");
        }
    } else if (!strcmp(s->type, "dateTimeField")) {
        if (!is_valid_datetimefield(code)) {
            ctx->FreeCString(code);
            return ctx->ThrowRangeError("invalid dateTimeField code");
        }
    } else if (!strcmp(s->type, "currency")) {
        size_t len = strlen(code);
        if (len != 3 || !(code[0] >= 'A' && code[0] <= 'Z') ||
            !(code[1] >= 'A' && code[1] <= 'Z') ||
            !(code[2] >= 'A' && code[2] <= 'Z')) {
            ctx->FreeCString(code);
            return ctx->ThrowRangeError("invalid currency code");
        }
    }

    dn = dn_find_locale_data(s->locale);
    if (dn) {
        if (!strcmp(s->type, "language")) {
            name = js_intl_find_display_name(dn->languages, code);
            if (!name)
                name = dn_fallback_language(code);
        } else if (!strcmp(s->type, "region")) {
            if (!strcmp(s->style, "short") || !strcmp(s->style, "narrow"))
                use_short = 1;
            if (use_short)
                name = js_intl_find_display_name(dn->regions_short, code);
            if (!name)
                name = js_intl_find_display_name(dn->regions, code);
        } else if (!strcmp(s->type, "script")) {
            name = js_intl_find_display_name(dn->scripts, code);
        } else if (!strcmp(s->type, "calendar")) {
            name = js_intl_find_display_name(dn->calendars, dn_calendar_alias(code));
        } else if (!strcmp(s->type, "dateTimeField")) {
            name = js_intl_find_display_name(dn->dateTimeFields, code);
        } else if (!strcmp(s->type, "currency")) {
            name = js_intl_find_display_name(dn->currencies, code);
        }
    }

    if (!name) {
        JSValue v;
        if (!strcmp(s->fallback, "none")) {
            ctx->FreeCString(code);
            return JS_UNDEFINED;
        }
        /* fallback "code": return the code itself */
        v = ctx->NewString(CString::FromNul(code, CSTRING_MAX_LEN));
        ctx->FreeCString(code);
        return v;
    }

    ctx->FreeCString(code);
    return ctx->NewString(CString::FromNul(name, CSTRING_MAX_LEN));
}

static JSValue js_displaynames_resolvedOptions(JSContext *ctx, JSValueConst this_val,
                                                int argc, JSValueConst *argv)
{
    JSValue obj;
    JSDisplayNamesData *s = (JSDisplayNamesData*)ctx->GetOpaque2(this_val, js_displaynames_class_id);
    if (!s)
        return JS_EXCEPTION;

    obj = ctx->NewObject();
    if (JS_IsException(obj))
        return JS_EXCEPTION;

    ctx->DefinePropertyValueStr(obj, CSTR("locale"),
                               ctx->NewString(CString::FromNul(s->locale, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    ctx->DefinePropertyValueStr(obj, CSTR("style"),
                               ctx->NewString(CString::FromNul(s->style, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    ctx->DefinePropertyValueStr(obj, CSTR("type"),
                               ctx->NewString(CString::FromNul(s->type, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    ctx->DefinePropertyValueStr(obj, CSTR("fallback"),
                               ctx->NewString(CString::FromNul(s->fallback, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    if (s->type && !strcmp(s->type, "language"))
        ctx->DefinePropertyValueStr(obj, CSTR("languageDisplay"),
                                   ctx->NewString(CString::FromNul(s->languageDisplay, CSTRING_MAX_LEN)), JS_PROP_C_W_E);

    return obj;
}

static JSValue js_displaynames_supportedLocalesOf(JSContext *ctx, JSValueConst this_val,
                                                   int argc, JSValueConst *argv)
{
    return js_intl_supportedLocalesOf(ctx, this_val, argc, argv);
}

static const JSCFunctionListEntry js_displaynames_proto_funcs[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Intl.DisplayNames", JS_PROP_CONFIGURABLE),
    JS_CFUNC_DEF("of", 1, js_displaynames_of),
    JS_CFUNC_DEF("resolvedOptions", 0, js_displaynames_resolvedOptions),
};

static const JSCFunctionListEntry js_displaynames_static_funcs[] = {
    JS_CFUNC_DEF("supportedLocalesOf", 1, js_displaynames_supportedLocalesOf),
};

int js_add_displaynames(JSContext *ctx, JSValue intl_obj)
{
    JS_NewClassID(&js_displaynames_class_id, ctx->GetRuntime()->GetRuntimePal());
    ctx->GetRuntime()->NewClass(js_displaynames_class_id, &js_displaynames_class);

    if (JS_IsException(js_intl_new_constructor(ctx, intl_obj,
                                                -1,
                                                js_displaynames_class_id, CSTR("DisplayNames"),
                                                (JSCFunction *)js_displaynames_constructor, 2,
                                                JS_CFUNC_constructor, 0,
                                                js_displaynames_static_funcs, countof(js_displaynames_static_funcs),
                                                js_displaynames_proto_funcs, countof(js_displaynames_proto_funcs))))
        return -1;

    return 0;
}
