/*
 * QuickJS Intl.DisplayNames implementation
 */

#include <string.h>

#include "internal.h"
#include "util/cutils.h"
#include "intl_private.h"

static JSClassID jsDisplaynamesClassId;

typedef struct {
    char *locale;
    char *style;
    char *type;
    char *fallback;
    char *languageDisplay;
} JSDisplayNamesData;

static void jsDisplaynamesFinalizer(JSRuntime *runtime, JSValue value)
{
    JSDisplayNamesData *s = (JSDisplayNamesData*)JS_GetOpaque(value, jsDisplaynamesClassId);
    if (s) {
        runtime->Free(s->locale);
        runtime->Free(s->style);
        runtime->Free(s->type);
        runtime->Free(s->fallback);
        runtime->Free(s->languageDisplay);
        runtime->Free(s);
    }
}

static const CString dnStyleNames[] = {CSTR("narrow"), CSTR("short"), CSTR("long")};
static const CString dnTypeNames[] = {CSTR("language"), CSTR("region"), CSTR("script"), CSTR("currency"), CSTR("calendar"), CSTR("dateTimeField")};
static const CString dnFallbackNames[] = {CSTR("code"), CSTR("none")};
static const CString dn_languageDisplay_names[] = {CSTR("dialect"), CSTR("standard")};

static JSClassDef jsDisplaynamesClass = {
    "DisplayNames",
    .finalizer = jsDisplaynamesFinalizer,
};

static JSValue jsDisplaynamesConstructor(JSContext *context,
                                            JSValueConst new_target,
                                            int argumentCount, JSValueConst *argumentValues)
{
    JSDisplayNamesData *s;
    JSValue object = JS_UNDEFINED;
    JSValue options = JS_UNDEFINED;

    s = (JSDisplayNamesData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;

    s->locale = context->Strdup(CSTR("en-US"));
    s->style = context->Strdup(CSTR("long"));
    s->type = NULL;
    s->fallback = context->Strdup(CSTR("code"));
    s->languageDisplay = context->Strdup(CSTR("dialect"));

    /* Step 2: Create object first (before any option processing) */
    object = context->CreateFromConstructor(new_target, jsDisplaynamesClassId);
    if (JS_IsException(object))
        goto fail;

    {
        char *loc = jsIntlExtractLocale(context, argumentCount, argumentValues);
        if (!loc)
            goto fail;
        jsFree(context, s->locale);
        s->locale = loc;
    }

    /* Coerce options to object */
    options = jsIntlGetOptionsObject(context, argumentCount > 1 ? argumentValues[1] : JS_UNDEFINED);
    if (JS_IsException(options))
        goto fail;

    /* localeMatcher first (spec order via ResolveOptions) */
    {
        int index = jsIntlGetStringOption(context, options, CSTR("localeMatcher"),
                                             intl_localeMatcher_names,
                                             countof(intl_localeMatcher_names),
                                             INTL_LOCALEMATCHER_BESTFIT);
        if (index < 0)
            goto failOptions;
    }
    /* style */
    {
        int index = jsIntlGetStringOption(context, options, CSTR("style"),
                                             dnStyleNames,
                                             countof(dnStyleNames),
                                             2 /* "long" */);
        if (index < 0)
            goto failOptions;
        jsFree(context, s->style);
        s->style = context->Strdup(dnStyleNames[index]);
        if (!s->style)
            goto failOptions;
    }
    /* type (required) */
    {
        JSValue v = context->GetPropertyStr(options, CSTR("type"));
        const char *str;
        int found = 0;
        size_t i;
        if (JS_IsException(v))
            goto failOptions;
        if (JS_IsUndefined(v)) {
            context->ThrowTypeError("type option is required");
            context->FreeValue(v);
            goto failOptions;
        }
        str = context->ToCStringNZ(v);
        context->FreeValue(v);
        if (!str)
            goto failOptions;
        for (i = 0; i < countof(dnTypeNames); i++) {
            if (dnTypeNames[i].EqualsNul(str)) {
                found = 1;
                break;
            }
        }
        if (!found) {
            context->ThrowRangeError("invalid type option");
            context->FreeCString(str);
            goto failOptions;
        }
        jsFree(context, s->type);
        s->type = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
        context->FreeCString(str);
        if (!s->type)
            goto failOptions;
    }
    /* fallback */
    {
        int index = jsIntlGetStringOption(context, options, CSTR("fallback"),
                                             dnFallbackNames,
                                             countof(dnFallbackNames),
                                             0 /* "code" */);
        if (index < 0)
            goto failOptions;
        jsFree(context, s->fallback);
        s->fallback = context->Strdup(dnFallbackNames[index]);
        if (!s->fallback)
            goto failOptions;
    }
    /* languageDisplay */
    {
        int index = jsIntlGetStringOption(context, options, CSTR("languageDisplay"),
                                             dn_languageDisplay_names,
                                             countof(dn_languageDisplay_names),
                                             0 /* "dialect" */);
        if (index < 0)
            goto failOptions;
        jsFree(context, s->languageDisplay);
        s->languageDisplay = context->Strdup(dn_languageDisplay_names[index]);
        if (!s->languageDisplay)
            goto failOptions;
    }

    context->FreeValue(options);
    JS_SetOpaque(object, s);
    return object;
 failOptions:
    context->FreeValue(options);
 fail:
    if (s->locale) jsFree(context, s->locale);
    if (s->style) jsFree(context, s->style);
    if (s->type) jsFree(context, s->type);
    if (s->fallback) jsFree(context, s->fallback);
    if (s->languageDisplay) jsFree(context, s->languageDisplay);
    jsFree(context, s);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

#define dnIsAlpha(c) (((c) >= 'a' && (c) <= 'z') || ((c) >= 'A' && (c) <= 'Z'))
#define dnIsDigit(c) ((c) >= '0' && (c) <= '9')
#define dnIsAlnum(c) (dnIsAlpha(c) || dnIsDigit(c))

static int languageHasExtension(const char *str)
{
    const char *p = str;
    int subtagLength = 0;
    int subtagIndex = 0;
    while (*p) {
        if (*p == '-') {
            if (subtagIndex > 0 && subtagLength == 1)
                return 1;
            subtagIndex++;
            subtagLength = 0;
        } else {
            subtagLength++;
        }
        p++;
    }
    if (subtagIndex > 0 && subtagLength == 1)
        return 1;
    return 0;
}

static int isValidRegion(const char *str)
{
    size_t length = strlen(str);
    size_t i;
    if (length == 2) {
        for (i = 0; i < length; i++) {
            if (!dnIsAlpha(str[i]))
                return 0;
        }
        return 1;
    }
    if (length == 3) {
        for (i = 0; i < length; i++) {
            if (!dnIsDigit(str[i]))
                return 0;
        }
        return 1;
    }
    return 0;
}

static int isValidCalendar(const char *str)
{
    size_t length = strlen(str);
    size_t i;
    int seg_len = 0;
    if (length < 3)
        return 0;
    for (i = 0; i < length; i++) {
        char c = str[i];
        if (c == '-') {
            if (seg_len < 3 || seg_len > 8)
                return 0;
            seg_len = 0;
        } else if (dnIsAlpha(c) || dnIsDigit(c)) {
            seg_len++;
        } else {
            return 0;
        }
    }
    if (seg_len < 3 || seg_len > 8)
        return 0;
    return 1;
}

static int isValidDatetimefield(const char *str)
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
static const char *dnFallbackLanguage(const char *code)
{
    if (!strcmp(code, "zh-Hans-CN"))
        return "Chinese (Simplified, China)";
    if (!strcmp(code, "zh-Hant-TW"))
        return "Chinese (Traditional, Taiwan)";
    return NULL;
}

static const char *dnCalendarAlias(const char *code)
{
    if (!strcmp(code, "gregory"))
        return "gregorian";
    if (!strcmp(code, "ethioaa"))
        return "ethiopic-amete-alem";
    return code;
}

static const DisplayNamesData *dnFindLocaleData(const char *locale)
{
    int i;
    for (i = 0; i < displayNamesCount; i++) {
        if (strstart(locale, displayNamesData[i].locale, NULL))
            return &displayNamesData[i];
    }
    return NULL;
}

static JSValue jsDisplaynamesOf(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSDisplayNamesData *s = (JSDisplayNamesData*)context->GetOpaque2(thisValue, jsDisplaynamesClassId);
    const char *code;
    const char *name = NULL;
    int useShort = 0;
    const DisplayNamesData *dn = NULL;
    if (!s)
        return JS_EXCEPTION;
    code = context->ToCString(argumentValues[0]);
    if (!code)
        return JS_EXCEPTION;
    if (!s->type) {
        context->FreeCString(code);
        return context->ThrowTypeError("DisplayNames type not set");
    }
    if (!strcmp(s->type, "language")) {
        if (!isWellformedLanguageTag(code)) {
            context->FreeCString(code);
            return context->ThrowRangeError("invalid language code");
        } else if (languageHasExtension(code)) {
            context->FreeCString(code);
            return context->ThrowRangeError("invalid language code");
        }
    } else if (!strcmp(s->type, "region")) {
        if (!isValidRegion(code)) {
            context->FreeCString(code);
            return context->ThrowRangeError("invalid region code");
        }
    } else if (!strcmp(s->type, "calendar")) {
        if (!isValidCalendar(code)) {
            context->FreeCString(code);
            return context->ThrowRangeError("invalid calendar code");
        }
    } else if (!strcmp(s->type, "dateTimeField")) {
        if (!isValidDatetimefield(code)) {
            context->FreeCString(code);
            return context->ThrowRangeError("invalid dateTimeField code");
        }
    } else if (!strcmp(s->type, "currency")) {
        size_t length = strlen(code);
        if (length != 3 || !(code[0] >= 'A' && code[0] <= 'Z') ||
            !(code[1] >= 'A' && code[1] <= 'Z') ||
            !(code[2] >= 'A' && code[2] <= 'Z')) {
            context->FreeCString(code);
            return context->ThrowRangeError("invalid currency code");
        }
    }

    dn = dnFindLocaleData(s->locale);
    if (dn) {
        if (!strcmp(s->type, "language")) {
            name = jsIntlFindDisplayName(dn->languages, code);
            if (!name)
                name = dnFallbackLanguage(code);
        } else if (!strcmp(s->type, "region")) {
            if (!strcmp(s->style, "short") || !strcmp(s->style, "narrow"))
                useShort = 1;
            if (useShort)
                name = jsIntlFindDisplayName(dn->regionsShort, code);
            if (!name)
                name = jsIntlFindDisplayName(dn->regions, code);
        } else if (!strcmp(s->type, "script")) {
            name = jsIntlFindDisplayName(dn->scripts, code);
        } else if (!strcmp(s->type, "calendar")) {
            name = jsIntlFindDisplayName(dn->calendars, dnCalendarAlias(code));
        } else if (!strcmp(s->type, "dateTimeField")) {
            name = jsIntlFindDisplayName(dn->dateTimeFields, code);
        } else if (!strcmp(s->type, "currency")) {
            name = jsIntlFindDisplayName(dn->currencies, code);
        }
    }

    if (!name) {
        JSValue v;
        if (!strcmp(s->fallback, "none")) {
            context->FreeCString(code);
            return JS_UNDEFINED;
        }
        /* fallback "code": return the code itself */
        v = context->NewString(CString::FromNul(code, CSTRING_MAX_LEN));
        context->FreeCString(code);
        return v;
    }

    context->FreeCString(code);
    return context->NewString(CString::FromNul(name, CSTRING_MAX_LEN));
}

static JSValue js_displaynames_resolvedOptions(JSContext *context, JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    JSDisplayNamesData *s = (JSDisplayNamesData*)context->GetOpaque2(thisValue, jsDisplaynamesClassId);
    if (!s)
        return JS_EXCEPTION;

    object = context->NewObject();
    if (JS_IsException(object))
        return JS_EXCEPTION;

    context->DefinePropertyValueStr(object, CSTR("locale"),
                               context->NewString(CString::FromNul(s->locale, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("style"),
                               context->NewString(CString::FromNul(s->style, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("type"),
                               context->NewString(CString::FromNul(s->type, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("fallback"),
                               context->NewString(CString::FromNul(s->fallback, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    if (s->type && !strcmp(s->type, "language"))
        context->DefinePropertyValueStr(object, CSTR("languageDisplay"),
                                   context->NewString(CString::FromNul(s->languageDisplay, CSTRING_MAX_LEN)), JS_PROP_C_W_E);

    return object;
}

static JSValue js_displaynames_supportedLocalesOf(JSContext *context, JSValueConst thisValue,
                                                   int argumentCount, JSValueConst *argumentValues)
{
    return js_intl_supportedLocalesOf(context, thisValue, argumentCount, argumentValues);
}

static const JSCFunctionListEntry jsDisplaynamesPrototypeFunctions[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Intl.DisplayNames", JS_PROP_CONFIGURABLE),
    JS_CFUNC_DEF("of", 1, jsDisplaynamesOf),
    JS_CFUNC_DEF("resolvedOptions", 0, js_displaynames_resolvedOptions),
};

static const JSCFunctionListEntry jsDisplaynamesStaticFunctions[] = {
    JS_CFUNC_DEF("supportedLocalesOf", 1, js_displaynames_supportedLocalesOf),
};

int jsAddDisplaynames(JSContext *context, JSValue intlObject)
{
    JS_NewClassID(&jsDisplaynamesClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsDisplaynamesClassId, &jsDisplaynamesClass);

    if (JS_IsException(jsIntlNewConstructor(context, intlObject,
                                                -1,
                                                jsDisplaynamesClassId, CSTR("DisplayNames"),
                                                (JSCFunction *)jsDisplaynamesConstructor, 2,
                                                JS_CFUNC_constructor, 0,
                                                jsDisplaynamesStaticFunctions, countof(jsDisplaynamesStaticFunctions),
                                                jsDisplaynamesPrototypeFunctions, countof(jsDisplaynamesPrototypeFunctions))))
        return -1;

    return 0;
}
