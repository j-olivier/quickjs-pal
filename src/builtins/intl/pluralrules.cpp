/*
 * QuickJS Intl.PluralRules implementation
 */

#include <string.h>
#include <math.h>

#include "internal.h"
#include "util/cutils.h"
#include "intl_private.h"

static JSClassID jsPluralrulesClassId;

enum {
    PR_TYPE_CARDINAL = 0,
    PR_TYPE_ORDINAL,
};
static const CString propertySlotTypeNames[] = {CSTR("cardinal"), CSTR("ordinal")};

enum {
    PR_NOTATION_STANDARD = 0,
    PR_NOTATION_SCIENTIFIC,
    PR_NOTATION_ENGINEERING,
    PR_NOTATION_COMPACT,
};
static const CString propertySlotNotationNames[] = {CSTR("standard"), CSTR("scientific"), CSTR("engineering"), CSTR("compact")};

enum {
    PR_COMPACT_SHORT = 0,
    PR_COMPACT_LONG,
};
static const CString propertySlotCompactdisplayNames[] = {CSTR("short"), CSTR("long")};

enum {
    PR_ROUNDINGMODE_CEIL = 0,
    PR_ROUNDINGMODE_FLOOR,
    PR_ROUNDINGMODE_EXPAND,
    PR_ROUNDINGMODE_TRUNC,
    PR_ROUNDINGMODE_HALFCEIL,
    PR_ROUNDINGMODE_HALFFLOOR,
    PR_ROUNDINGMODE_HALFEXPAND,
    PR_ROUNDINGMODE_HALFTRUNC,
    PR_ROUNDINGMODE_HALFEVEN,
};
static const CString propertySlotRoundingmodeNames[] = {CSTR("ceil"), CSTR("floor"), CSTR("expand"), CSTR("trunc"), CSTR("halfCeil"), CSTR("halfFloor"), CSTR("halfExpand"), CSTR("halfTrunc"), CSTR("halfEven")};

enum {
    PR_ROUNDINGPRIORITY_AUTO = 0,
    PR_ROUNDINGPRIORITY_MOREPRECISION,
    PR_ROUNDINGPRIORITY_LESSPRECISION,
};
static const CString propertySlotRoundingpriorityNames[] = {CSTR("auto"), CSTR("morePrecision"), CSTR("lessPrecision")};

enum {
    PR_TRAILINGZERO_AUTO = 0,
    PR_TRAILINGZERO_STRIPIFINTEGER,
};
static const CString propertySlotTrailingzeroNames[] = {CSTR("auto"), CSTR("stripIfInteger")};

typedef struct {
    char *locale;
    int type;
    int notation;
    int compactDisplay;      /* only meaningful when notation == compact */
    int minimumIntegerDigits;
    int minimumFractionDigits;
    int maximumFractionDigits;
    int minimumSignificantDigits;
    int maximumSignificantDigits;
    int hasSignificantDigits;
    int roundingIncrement;
    int roundingMode;
    int roundingPriority;
    int trailingZeroDisplay;
} JSPluralRulesData;

static void jsPluralrulesFinalizer(JSRuntime *runtime, JSValue value)
{
    JSPluralRulesData *s = (JSPluralRulesData*)JS_GetOpaque(value, jsPluralrulesClassId);
    if (s) {
        runtime->Free(s->locale);
        runtime->Free(s);
    }
}

static JSClassDef jsPluralrulesClass = {
    "PluralRules",
    .finalizer = jsPluralrulesFinalizer,
};

const CString pluralCategoryNames[PLURAL_COUNT] = {
    CSTR("zero"), CSTR("one"), CSTR("two"), CSTR("few"), CSTR("many"), CSTR("other")
};

/* Return plural categories array for locale and type.
   bitmap: bit i set => include PLURAL_* category i.
   For cardinal: returns categories in canonical order. */
static JSValue jsPluralrulesGetCategories(JSContext *context, const char *locale, int type)
{
    JSValue array;
    int bitmap;
    int i;
    uint32_t index;

    if (type == PR_TYPE_ORDINAL) {
        bitmap = (1 << PLURAL_ONE) | (1 << PLURAL_TWO) | (1 << PLURAL_FEW) | (1 << PLURAL_OTHER);
    } else if (!strcmp(locale, "ar")) {
        bitmap = (1 << PLURAL_ZERO) | (1 << PLURAL_ONE) | (1 << PLURAL_TWO) |
                 (1 << PLURAL_FEW) | (1 << PLURAL_MANY) | (1 << PLURAL_OTHER);
    } else if (!strcmp(locale, "fa")) {
        bitmap = (1 << PLURAL_ONE) | (1 << PLURAL_OTHER);
    } else if (!strcmp(locale, "fr")) {
        bitmap = (1 << PLURAL_ONE) | (1 << PLURAL_MANY) | (1 << PLURAL_OTHER);
    } else if (!strcmp(locale, "gv")) {
        bitmap = (1 << PLURAL_ONE) | (1 << PLURAL_TWO) | (1 << PLURAL_FEW) |
                 (1 << PLURAL_MANY) | (1 << PLURAL_OTHER);
    } else if (!strcmp(locale, "ko") || !strcmp(locale, "ja") ||
               strstart(locale, "zh", NULL)) {
        bitmap = (1 << PLURAL_OTHER);
    } else if (!strcmp(locale, "sl")) {
        bitmap = (1 << PLURAL_ONE) | (1 << PLURAL_TWO) | (1 << PLURAL_FEW) | (1 << PLURAL_OTHER);
    } else if (strstart(locale, "ru", NULL)) {
        bitmap = (1 << PLURAL_ONE) | (1 << PLURAL_FEW) | (1 << PLURAL_MANY) | (1 << PLURAL_OTHER);
    } else {
        /* Default: en, etc. */
        bitmap = (1 << PLURAL_ONE) | (1 << PLURAL_OTHER);
    }

    array = context->NewArray();
    if (JS_IsException(array))
        return JS_EXCEPTION;

    index = 0;
    for (i = 0; i < PLURAL_COUNT; i++) {
        if (bitmap & (1 << i)) {
            JSValue value = context->NewString(pluralCategoryNames[i]);
            if (JS_IsException(value)) {
                context->FreeValue(array);
                return JS_EXCEPTION;
            }
            if (context->DefinePropertyValueUint32(array, index++, value, JS_PROP_C_W_E) < 0) {
                context->FreeValue(array);
                return JS_EXCEPTION;
            }
        }
    }
    return array;
}

static JSValue jsPluralrulesConstructor(JSContext *context,
                                           JSValueConst new_target,
                                           int argumentCount, JSValueConst *argumentValues)
{
    JSPluralRulesData *s;
    JSValue object = JS_UNDEFINED;
    JSValue options = JS_UNDEFINED;
    int v;
    int returnValue;

    s = (JSPluralRulesData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;

    s->locale = context->Strdup(CSTR("en-US"));
    s->type = PR_TYPE_CARDINAL;
    s->notation = PR_NOTATION_STANDARD;
    s->minimumIntegerDigits = 1;
    s->minimumFractionDigits = 0;
    s->maximumFractionDigits = 3;
    s->roundingIncrement = 1;
    s->roundingMode = PR_ROUNDINGMODE_HALFEVEN;
    s->roundingPriority = PR_ROUNDINGPRIORITY_AUTO;
    s->trailingZeroDisplay = PR_TRAILINGZERO_AUTO;

    {
        char *loc = jsIntlExtractLocale(context, argumentCount, argumentValues);
        if (!loc)
            goto fail;
        jsFree(context, s->locale);
        s->locale = loc;
    }

    /* Handle options */
    if (argumentCount > 1 && !JS_IsUndefined(argumentValues[1])) {
        options = context->ToObject(argumentValues[1]);
        if (JS_IsException(options))
            goto fail;
    } else {
        options = context->NewObjectProto(JS_NULL);
        if (JS_IsException(options))
            goto fail;
    }

    /* Read localeMatcher (from ResolveOptions) */
    {
        int index = jsIntlGetStringOption(context, options, CSTR("localeMatcher"),
                                             intl_localeMatcher_names,
                                             countof(intl_localeMatcher_names),
                                             INTL_LOCALEMATCHER_BESTFIT);
        if (index < 0)
            goto fail;
    }

    /* Read type */
    {
        int index = jsIntlGetStringOption(context, options, CSTR("type"),
                                             propertySlotTypeNames,
                                             countof(propertySlotTypeNames),
                                             PR_TYPE_CARDINAL);
        if (index < 0)
            goto fail;
        s->type = index;
    }

    /* Read notation */
    {
        int index = jsIntlGetStringOption(context, options, CSTR("notation"),
                                             propertySlotNotationNames,
                                             countof(propertySlotNotationNames),
                                             PR_NOTATION_STANDARD);
        if (index < 0)
            goto fail;
        s->notation = index;
    }

    /* Read compactDisplay */
    {
        int index = jsIntlGetStringOption(context, options, CSTR("compactDisplay"),
                                             propertySlotCompactdisplayNames,
                                             countof(propertySlotCompactdisplayNames),
                                             PR_COMPACT_SHORT);
        if (index < 0)
            goto fail;
        if (s->notation == PR_NOTATION_COMPACT)
            s->compactDisplay = index;
    }

    /* SetNumberFormatDigitOptions */
    returnValue = jsIntlGetNumberOption(context, options, CSTR("minimumIntegerDigits"), &v, 1, 21);
    if (returnValue < 0) goto fail;
    if (returnValue > 0) s->minimumIntegerDigits = v;

    returnValue = jsIntlGetNumberOption(context, options, CSTR("minimumFractionDigits"), &v, 0, 100);
    if (returnValue < 0) goto fail;
    if (returnValue > 0) s->minimumFractionDigits = v;

    returnValue = jsIntlGetNumberOption(context, options, CSTR("maximumFractionDigits"), &v, 0, 100);
    if (returnValue < 0) goto fail;
    if (returnValue > 0) s->maximumFractionDigits = v;

    {
        int hasMnsd = 0, hasMxsd = 0;
        int mnsd = 0, mxsd = 0;

        returnValue = jsIntlGetNumberOption(context, options, CSTR("minimumSignificantDigits"), &mnsd, 1, 21);
        if (returnValue < 0) goto fail;
        hasMnsd = returnValue;

        returnValue = jsIntlGetNumberOption(context, options, CSTR("maximumSignificantDigits"), &mxsd, 1, 21);
        if (returnValue < 0) goto fail;
        hasMxsd = returnValue;

        if (hasMnsd && hasMxsd) {
            s->minimumSignificantDigits = mnsd;
            s->maximumSignificantDigits = mxsd;
            s->hasSignificantDigits = 1;
        }
    }

    returnValue = jsIntlGetNumberOption(context, options, CSTR("roundingIncrement"), &v, 1, 5000);
    if (returnValue < 0) goto fail;
    if (returnValue > 0) s->roundingIncrement = v;

    {
        int index = jsIntlGetStringOption(context, options, CSTR("roundingMode"),
                                             propertySlotRoundingmodeNames,
                                             countof(propertySlotRoundingmodeNames),
                                             PR_ROUNDINGMODE_HALFEVEN);
        if (index < 0)
            goto fail;
        s->roundingMode = index;
    }

    {
        int index = jsIntlGetStringOption(context, options, CSTR("roundingPriority"),
                                             propertySlotRoundingpriorityNames,
                                             countof(propertySlotRoundingpriorityNames),
                                             PR_ROUNDINGPRIORITY_AUTO);
        if (index < 0)
            goto fail;
        s->roundingPriority = index;
    }

    {
        int index = jsIntlGetStringOption(context, options, CSTR("trailingZeroDisplay"),
                                             propertySlotTrailingzeroNames,
                                             countof(propertySlotTrailingzeroNames),
                                             PR_TRAILINGZERO_AUTO);
        if (index < 0)
            goto fail;
        s->trailingZeroDisplay = index;
    }

    context->FreeValue(options);
    options = JS_UNDEFINED;

    object = context->CreateFromConstructor(new_target, jsPluralrulesClassId);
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

static int isPowerOf10(double n)
{
    if (n <= 0 || floor(n) != n)
        return 0;
    while (n > 1) {
        if (fmod(n, 10.0) != 0)
            return 0;
        n /= 10.0;
    }
    return n == 1.0;
}

static JSValue jsPluralrulesSelect(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSPluralRulesData *s = (JSPluralRulesData*)context->GetOpaque2(thisValue, jsPluralrulesClassId);
    double n, absN;
    int returnValue;
    if (!s)
        return JS_EXCEPTION;
    if (JS_IsUndefined(argumentValues[0]))
        return context->ThrowTypeError("select requires a value");
    returnValue = context->ToFloat64(&n, argumentValues[0]);
    if (returnValue < 0)
        return JS_EXCEPTION;
    if (isnan(n) || isinf(n))
        return context->NewString(CSTR("other"));

    absN = fabs(n);

    if (!strcmp(s->locale, "ko") || !strcmp(s->locale, "ja") ||
        strstart(s->locale, "zh", NULL)) {
        return context->NewString(pluralCategoryNames[PLURAL_OTHER]);
    }

    if (strstart(s->locale, "fr", NULL)) {
        if (absN < 2.0)
            return context->NewString(pluralCategoryNames[PLURAL_ONE]);
        if (s->notation == PR_NOTATION_COMPACT && absN >= 1000000.0)
            return context->NewString(pluralCategoryNames[PLURAL_MANY]);
        if (isPowerOf10(absN))
            return context->NewString(pluralCategoryNames[PLURAL_MANY]);
        return context->NewString(pluralCategoryNames[PLURAL_OTHER]);
    }

    if (strstart(s->locale, "ru", NULL)) {
        int iv = (int)absN;
        int mod10 = iv % 10;
        int mod100 = iv % 100;
        if (mod10 == 1 && mod100 != 11)
            return context->NewString(pluralCategoryNames[PLURAL_ONE]);
        if (mod10 >= 2 && mod10 <= 4 && (mod100 < 10 || mod100 >= 20))
            return context->NewString(pluralCategoryNames[PLURAL_FEW]);
        return context->NewString(pluralCategoryNames[PLURAL_MANY]);
    }

    /* Default English-like rule */
    if (absN == 1.0)
        return context->NewString(pluralCategoryNames[PLURAL_ONE]);
    return context->NewString(pluralCategoryNames[PLURAL_OTHER]);
}

static JSValue js_pluralrules_selectRange(JSContext *context, JSValueConst thisValue,
                                           int argumentCount, JSValueConst *argumentValues)
{
    JSPluralRulesData *s = (JSPluralRulesData*)context->GetOpaque2(thisValue, jsPluralrulesClassId);
    double start, end;
    int returnValue;
    if (!s)
        return JS_EXCEPTION;
    if (JS_IsUndefined(argumentValues[0]) || JS_IsUndefined(argumentValues[1]))
        return context->ThrowTypeError("selectRange requires two arguments");
    returnValue = context->ToFloat64(&start, argumentValues[0]);
    if (returnValue < 0)
        return JS_EXCEPTION;
    returnValue = context->ToFloat64(&end, argumentValues[1]);
    if (returnValue < 0)
        return JS_EXCEPTION;
    if (isnan(start) || isnan(end))
        return context->ThrowRangeError("selectRange argument is NaN");
    return context->NewString(CSTR("other"));
}

static int jsAddPropertyString(JSContext *context, JSValue object, CString name, CString value)
{
    JSValue v = context->NewString(value);
    if (JS_IsException(v))
        return -1;
    return context->DefinePropertyValueStr(object, name, v, JS_PROP_C_W_E);
}

static int jsAddPropertyInt32(JSContext *context, JSValue object, CString name, int32_t value)
{
    return context->DefinePropertyValueStr(object, name, context->NewInt32(value), JS_PROP_C_W_E);
}

static JSValue js_pluralrules_resolvedOptions(JSContext *context, JSValueConst thisValue,
                                               int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    JSPluralRulesData *s = (JSPluralRulesData*)context->GetOpaque2(thisValue, jsPluralrulesClassId);
    if (!s)
        return JS_EXCEPTION;

    object = context->NewObject();
    if (JS_IsException(object))
        return JS_EXCEPTION;

    if (jsAddPropertyString(context, object, CSTR("locale"), CString::FromNul(s->locale, CSTRING_MAX_LEN)) < 0 ||
        jsAddPropertyString(context, object, CSTR("type"), propertySlotTypeNames[s->type]) < 0 ||
        jsAddPropertyString(context, object, CSTR("notation"), propertySlotNotationNames[s->notation]) < 0)
        goto fail;
    if (s->notation == PR_NOTATION_COMPACT) {
        if (jsAddPropertyString(context, object, CSTR("compactDisplay"), propertySlotCompactdisplayNames[s->compactDisplay]) < 0)
            goto fail;
    }
    if (jsAddPropertyInt32(context, object, CSTR("minimumIntegerDigits"), s->minimumIntegerDigits) < 0 ||
        jsAddPropertyInt32(context, object, CSTR("minimumFractionDigits"), s->minimumFractionDigits) < 0 ||
        jsAddPropertyInt32(context, object, CSTR("maximumFractionDigits"), s->maximumFractionDigits) < 0)
        goto fail;
    if (s->hasSignificantDigits) {
        if (jsAddPropertyInt32(context, object, CSTR("minimumSignificantDigits"), s->minimumSignificantDigits) < 0 ||
            jsAddPropertyInt32(context, object, CSTR("maximumSignificantDigits"), s->maximumSignificantDigits) < 0)
            goto fail;
    }
    {
        JSValue cats = jsPluralrulesGetCategories(context, s->locale, s->type);
        if (JS_IsException(cats)) {
            context->FreeValue(object);
            return JS_EXCEPTION;
        }
        if (context->DefinePropertyValueStr(object, CSTR("pluralCategories"), cats, JS_PROP_C_W_E) < 0)
            goto fail;
    }
    if (jsAddPropertyInt32(context, object, CSTR("roundingIncrement"), s->roundingIncrement) < 0 ||
        jsAddPropertyString(context, object, CSTR("roundingMode"), propertySlotRoundingmodeNames[s->roundingMode]) < 0 ||
        jsAddPropertyString(context, object, CSTR("roundingPriority"), propertySlotRoundingpriorityNames[s->roundingPriority]) < 0 ||
        jsAddPropertyString(context, object, CSTR("trailingZeroDisplay"), propertySlotTrailingzeroNames[s->trailingZeroDisplay]) < 0)
        goto fail;

    return object;
fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue js_pluralrules_supportedLocalesOf(JSContext *context, JSValueConst thisValue,
                                                    int argumentCount, JSValueConst *argumentValues)
{
    return js_intl_supportedLocalesOf(context, thisValue, argumentCount, argumentValues);
}

static const JSCFunctionListEntry jsPluralrulesPrototypeFunctions[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Intl.PluralRules", JS_PROP_CONFIGURABLE),
    JS_CFUNC_DEF("select", 1, jsPluralrulesSelect),
    JS_CFUNC_DEF("selectRange", 2, js_pluralrules_selectRange),
    JS_CFUNC_DEF("resolvedOptions", 0, js_pluralrules_resolvedOptions),
};

static const JSCFunctionListEntry jsPluralrulesStaticFunctions[] = {
    JS_CFUNC_DEF("supportedLocalesOf", 1, js_pluralrules_supportedLocalesOf),
};

int jsAddPluralrules(JSContext *context, JSValue intlObject)
{
    JS_NewClassID(&jsPluralrulesClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsPluralrulesClassId, &jsPluralrulesClass);

    if (JS_IsException(jsIntlNewConstructor(context, intlObject,
                                                -1,
                                                jsPluralrulesClassId, CSTR("PluralRules"),
                                                (JSCFunction *)jsPluralrulesConstructor, 0,
                                                JS_CFUNC_constructor, 0,
                                                jsPluralrulesStaticFunctions, countof(jsPluralrulesStaticFunctions),
                                                jsPluralrulesPrototypeFunctions, countof(jsPluralrulesPrototypeFunctions))))
        return -1;

    return 0;
}
