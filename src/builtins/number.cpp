/*
 * QuickJS Javascript Engine
 *
 * Number
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* Number */

JSValue jsNumberConstructor(JSContext *context, JSValueConst new_target,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSValue value, object;
    if (argumentCount == 0) {
        value = context->NewInt32(0);
    } else {
        value = JS_ToNumeric(context, argumentValues[0]);
        if (JS_IsException(value))
            return value;
        switch(value.tag()) {
        case JS_TAG_SHORT_BIG_INT:
            value = context->NewInt64(value.asShortBigInt());
            if (JS_IsException(value))
                return value;
            break;
        case JS_TAG_BIG_INT:
            {
                JSBigInt *p = (JSBigInt *)value.asPointer();
                double d;
                d = jsBigintToFloat64(context, p);
                context->FreeValue(value);
                value = context->NewFloat64(d);
            }
            break;
        default:
            break;
        }
    }
    if (!JS_IsUndefined(new_target)) {
        object = context->CreateFromConstructor(new_target, JS_CLASS_NUMBER);
        if (!JS_IsException(object))
            JS_SetObjectData(context, object, value);
        return object;
    } else {
        return value;
    }
}

#if 0
static JSValue js_number___toInteger(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    return JS_ToIntegerFree(context, context->DupValue(argumentValues[0]));
}

static JSValue js_number___toLength(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    int64_t v;
    if (JS_ToLengthFree(context, &v, context->DupValue(argumentValues[0])))
        return JS_EXCEPTION;
    return context->NewInt64(v);
}
#endif

static JSValue js_number_isNaN(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    if (!JS_IsNumber(argumentValues[0]))
        return JS_FALSE;
    return js_global_isNaN(context, thisValue, argumentCount, argumentValues);
}

static JSValue js_number_isFinite(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    if (!JS_IsNumber(argumentValues[0]))
        return JS_FALSE;
    return js_global_isFinite(context, thisValue, argumentCount, argumentValues);
}

static JSValue js_number_isInteger(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    int returnValue;
    returnValue = JS_NumberIsInteger(context, argumentValues[0]);
    if (returnValue < 0)
        return JS_EXCEPTION;
    else
        return context->NewBool(returnValue);
}

static JSValue js_number_isSafeInteger(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    double d;
    if (!JS_IsNumber(argumentValues[0]))
        return JS_FALSE;
    if (unlikely(context->ToFloat64(&d, argumentValues[0])))
        return JS_EXCEPTION;
    return context->NewBool(isSafeInteger(d));
}

const JSCFunctionListEntry jsNumberFunctions[] = {
    /* global ParseInt and parseFloat should be defined already or delayed */
    JS_ALIAS_BASE_DEF("parseInt", "parseInt", 0 ),
    JS_ALIAS_BASE_DEF("parseFloat", "parseFloat", 0 ),
    JS_CFUNC_DEF("isNaN", 1, js_number_isNaN ),
    JS_CFUNC_DEF("isFinite", 1, js_number_isFinite ),
    JS_CFUNC_DEF("isInteger", 1, js_number_isInteger ),
    JS_CFUNC_DEF("isSafeInteger", 1, js_number_isSafeInteger ),
    JS_PROP_DOUBLE_DEF("MAX_VALUE", 1.7976931348623157e+308, 0 ),
    JS_PROP_DOUBLE_DEF("MIN_VALUE", 5e-324, 0 ),
    JS_PROP_DOUBLE_DEF("NaN", NAN, 0 ),
    JS_PROP_DOUBLE_DEF("NEGATIVE_INFINITY", -INFINITY, 0 ),
    JS_PROP_DOUBLE_DEF("POSITIVE_INFINITY", INFINITY, 0 ),
    JS_PROP_DOUBLE_DEF("EPSILON", 2.220446049250313e-16, 0 ), /* ES6 */
    JS_PROP_DOUBLE_DEF("MAX_SAFE_INTEGER", 9007199254740991.0, 0 ), /* ES6 */
    JS_PROP_DOUBLE_DEF("MIN_SAFE_INTEGER", -9007199254740991.0, 0 ), /* ES6 */
    //JS_CFUNC_DEF("__toInteger", 1, js_number___toInteger ),
    //JS_CFUNC_DEF("__toLength", 1, js_number___toLength ),
};

static JSValue js_thisNumberValue(JSContext *context, JSValueConst thisValue)
{
    if (JS_IsNumber(thisValue))
        return context->DupValue(thisValue);

    if (thisValue.tag() == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(thisValue);
        if (p->class_id == JS_CLASS_NUMBER) {
            if (JS_IsNumber(p->u.objectData))
                return context->DupValue(p->u.objectData);
        }
    }
    return context->ThrowTypeError("not a number");
}

static JSValue js_number_valueOf(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    return js_thisNumberValue(context, thisValue);
}

int jsGetRadix(JSContext *context, JSValueConst value)
{
    int radix;
    if (context->ToInt32Sat(&radix, value))
        return -1;
    if (radix < 2 || radix > 36) {
        context->ThrowRangeError("radix must be between 2 and 36");
        return -1;
    }
    return radix;
}

static JSValue js_number_toString(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValue value;
    int base, flags;
    double d;

    value = js_thisNumberValue(context, thisValue);
    if (JS_IsException(value))
        return value;
    if (magic && context->localeCallbacks && context->localeCallbacks->number_toLocaleString) {
        JSValue returnValue;
        returnValue = context->localeCallbacks->number_toLocaleString(context, value, argumentCount, argumentValues);
        context->FreeValue(value);
        return returnValue;
    } else if (magic || JS_IsUndefined(argumentValues[0])) {
        base = 10;
    } else {
        base = jsGetRadix(context, argumentValues[0]);
        if (base < 0)
            goto fail;
    }
    if (value.tag() == JS_TAG_INT) {
        char buf1[70];
        int length;
        length = i64toaRadix(buf1, value.as_int(), base);
        return jsNewString8Length(context, buf1, length);
    }
    if (JS_ToFloat64Free(context, &d, value))
        return JS_EXCEPTION;
    flags = JS_DTOA_FORMAT_FREE;
    if (base != 10)
        flags |= JS_DTOA_EXP_DISABLED;
    return jsDtoa2(context, d, base, 0, flags);
 fail:
    context->FreeValue(value);
    return JS_EXCEPTION;
}

static JSValue js_number_toFixed(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSValue value;
    int f, flags;
    double d;

    value = js_thisNumberValue(context, thisValue);
    if (JS_IsException(value))
        return value;
    if (JS_ToFloat64Free(context, &d, value))
        return JS_EXCEPTION;
    if (context->ToInt32Sat(&f, argumentValues[0]))
        return JS_EXCEPTION;
    if (f < 0 || f > 100)
        return context->ThrowRangeError("invalid number of digits");
    if (fabs(d) >= 1e21)
        flags = JS_DTOA_FORMAT_FREE;
    else
        flags = JS_DTOA_FORMAT_FRAC;
    return jsDtoa2(context, d, 10, f, flags);
}

static JSValue js_number_toExponential(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSValue value;
    int f, flags;
    double d;

    value = js_thisNumberValue(context, thisValue);
    if (JS_IsException(value))
        return value;
    if (JS_ToFloat64Free(context, &d, value))
        return JS_EXCEPTION;
    if (context->ToInt32Sat(&f, argumentValues[0]))
        return JS_EXCEPTION;
    if (!isfinite(d)) {
        return JS_ToStringFree(context,  __JS_NewFloat64(context, d));
    }
    if (JS_IsUndefined(argumentValues[0])) {
        flags = JS_DTOA_FORMAT_FREE;
        f = 0;
    } else {
        if (f < 0 || f > 100)
            return context->ThrowRangeError("invalid number of digits");
        f++;
        flags = JS_DTOA_FORMAT_FIXED;
    }
    return jsDtoa2(context, d, 10, f, flags | JS_DTOA_EXP_ENABLED);
}

static JSValue js_number_toPrecision(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSValue value;
    int p;
    double d;

    value = js_thisNumberValue(context, thisValue);
    if (JS_IsException(value))
        return value;
    if (JS_ToFloat64Free(context, &d, value))
        return JS_EXCEPTION;
    if (JS_IsUndefined(argumentValues[0]))
        goto to_string;
    if (context->ToInt32Sat(&p, argumentValues[0]))
        return JS_EXCEPTION;
    if (!isfinite(d)) {
    to_string:
        return JS_ToStringFree(context,  __JS_NewFloat64(context, d));
    }
    if (p < 1 || p > 100)
        return context->ThrowRangeError("invalid number of digits");
    return jsDtoa2(context, d, 10, p, JS_DTOA_FORMAT_FIXED);
}

const JSCFunctionListEntry jsNumberPrototypeFunctions[] = {
    JS_CFUNC_DEF("toExponential", 1, js_number_toExponential ),
    JS_CFUNC_DEF("toFixed", 1, js_number_toFixed ),
    JS_CFUNC_DEF("toPrecision", 1, js_number_toPrecision ),
    JS_CFUNC_MAGIC_DEF("toString", 1, js_number_toString, 0 ),
    JS_CFUNC_MAGIC_DEF("toLocaleString", 0, js_number_toString, 1 ),
    JS_CFUNC_DEF("valueOf", 0, js_number_valueOf ),
};

JSValue js_parseInt(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues)
{
    const char *str, *p;
    int radix, flags;
    JSValue returnValue;

    str = context->ToCString(argumentValues[0]);
    if (!str)
        return JS_EXCEPTION;
    if (context->ToInt32(&radix, argumentValues[1])) {
        context->FreeCString(str);
        return JS_EXCEPTION;
    }
    if (radix != 0 && (radix < 2 || radix > 36)) {
        returnValue = JS_NAN;
    } else {
        p = str;
        p += skipSpaces(p);
        flags = ATOD_INT_ONLY | ATOD_ACCEPT_PREFIX_AFTER_SIGN;
        returnValue = jsAtof(context, p, NULL, radix, flags);
    }
    context->FreeCString(str);
    return returnValue;
}

JSValue js_parseFloat(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    const char *str, *p;
    JSValue returnValue;

    str = context->ToCString(argumentValues[0]);
    if (!str)
        return JS_EXCEPTION;
    p = str;
    p += skipSpaces(p);
    returnValue = jsAtof(context, p, NULL, 10, 0);
    context->FreeCString(str);
    return returnValue;
}

/* Boolean */
JSValue jsBooleanConstructor(JSContext *context, JSValueConst new_target,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSValue value, object;
    value = context->NewBool(context->ToBool(argumentValues[0]));
    if (!JS_IsUndefined(new_target)) {
        object = context->CreateFromConstructor(new_target, JS_CLASS_BOOLEAN);
        if (!JS_IsException(object))
            JS_SetObjectData(context, object, value);
        return object;
    } else {
        return value;
    }
}

static JSValue js_thisBooleanValue(JSContext *context, JSValueConst thisValue)
{
    if (thisValue.tag() == JS_TAG_BOOL)
        return context->DupValue(thisValue);

    if (thisValue.tag() == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(thisValue);
        if (p->class_id == JS_CLASS_BOOLEAN) {
            if (p->u.objectData.tag() == JS_TAG_BOOL)
                return p->u.objectData;
        }
    }
    return context->ThrowTypeError("not a boolean");
}

static JSValue js_boolean_toString(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSValue value = js_thisBooleanValue(context, thisValue);
    if (JS_IsException(value))
        return value;
    return context->AtomToString(value.asBool() ?
                       JS_ATOM_true : JS_ATOM_false);
}

static JSValue js_boolean_valueOf(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    return js_thisBooleanValue(context, thisValue);
}

const JSCFunctionListEntry jsBooleanPrototypeFunctions[] = {
    JS_CFUNC_DEF("toString", 0, js_boolean_toString ),
    JS_CFUNC_DEF("valueOf", 0, js_boolean_valueOf ),
};
