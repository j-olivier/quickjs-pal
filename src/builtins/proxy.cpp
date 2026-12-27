/*
 * QuickJS Javascript Engine
 *
 * Reflect, Proxy and Symbol
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* forward declarations */
static void jsProxyFinalizer(JSRuntime *runtime, JSValue value);
static void jsProxyMark(JSRuntime *runtime, JSValueConst value,
                                JS_MarkFunc *markFunction);
JS_FWD_STATIC_CONST JSClassExoticMethods jsProxyExoticMethods;

/* Reflect */

static JSValue jsReflectApply(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    return jsFunctionApply(context, argumentValues[0], maximumInt(0, argumentCount - 1), argumentValues + 1, 2);
}

static JSValue jsReflectConstruct(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst func, arrayArgument, new_target;
    JSValue *tab, returnValue;
    uint32_t length;

    func = argumentValues[0];
    arrayArgument = argumentValues[1];
    if (argumentCount > 2) {
        new_target = argumentValues[2];
        if (!JS_IsConstructor(context, new_target))
            return context->ThrowTypeErrorNotAConstructor(new_target);
    } else {
        new_target = func;
    }
    tab = buildArgumentList(context, &length, arrayArgument);
    if (!tab)
        return JS_EXCEPTION;
    returnValue = context->CallConstructor2(func, new_target, length, (JSValueConst *)tab);
    freeArgumentList(context, tab, length);
    return returnValue;
}

static JSValue js_reflect_deleteProperty(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst object;
    JSAtom atom;
    int returnValue;

    object = argumentValues[0];
    if (object.tag() != JS_TAG_OBJECT)
        return context->ThrowTypeErrorNotAnObject();
    atom = context->ValueToAtom(argumentValues[1]);
    if (unlikely(atom == JS_ATOM_NULL))
        return JS_EXCEPTION;
    returnValue = context->DeleteProperty(object, atom, 0);
    context->FreeAtom(atom);
    if (returnValue < 0)
        return JS_EXCEPTION;
    else
        return context->NewBool(returnValue);
}

static JSValue jsReflectGet(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst object, property, receiver;
    JSAtom atom;
    JSValue returnValue;

    object = argumentValues[0];
    property = argumentValues[1];
    if (object.tag() != JS_TAG_OBJECT)
        return context->ThrowTypeErrorNotAnObject();
    if (argumentCount > 2)
        receiver = argumentValues[2];
    else
        receiver = object;
    atom = context->ValueToAtom(property);
    if (unlikely(atom == JS_ATOM_NULL))
        return JS_EXCEPTION;
    returnValue = context->GetPropertyInternal(object, atom, receiver, FALSE);
    context->FreeAtom(atom);
    return returnValue;
}

static JSValue jsReflectHas(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst object, property;
    JSAtom atom;
    int returnValue;

    object = argumentValues[0];
    property = argumentValues[1];
    if (object.tag() != JS_TAG_OBJECT)
        return context->ThrowTypeErrorNotAnObject();
    atom = context->ValueToAtom(property);
    if (unlikely(atom == JS_ATOM_NULL))
        return JS_EXCEPTION;
    returnValue = context->HasProperty(object, atom);
    context->FreeAtom(atom);
    if (returnValue < 0)
        return JS_EXCEPTION;
    else
        return context->NewBool(returnValue);
}

static JSValue jsReflectSet(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst object, property, value, receiver;
    int returnValue;
    JSAtom atom;

    object = argumentValues[0];
    property = argumentValues[1];
    value = argumentValues[2];
    if (argumentCount > 3)
        receiver = argumentValues[3];
    else
        receiver = object;
    if (object.tag() != JS_TAG_OBJECT)
        return context->ThrowTypeErrorNotAnObject();
    atom = context->ValueToAtom(property);
    if (unlikely(atom == JS_ATOM_NULL))
        return JS_EXCEPTION;
    returnValue = context->SetPropertyInternal(object, atom,
                                 context->DupValue(value), receiver, 0);
    context->FreeAtom(atom);
    if (returnValue < 0)
        return JS_EXCEPTION;
    else
        return context->NewBool(returnValue);
}

static JSValue js_reflect_setPrototypeOf(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    int returnValue;
    returnValue = JS_SetPrototypeInternal(context, argumentValues[0], argumentValues[1], FALSE);
    if (returnValue < 0)
        return JS_EXCEPTION;
    else
        return context->NewBool(returnValue);
}

static JSValue js_reflect_ownKeys(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    if (argumentValues[0].tag() != JS_TAG_OBJECT)
        return context->ThrowTypeErrorNotAnObject();
    return JS_GetOwnPropertyNames2(context, argumentValues[0],
                                   JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK,
                                   JS_ITERATOR_KIND_KEY);
}

static const JSCFunctionListEntry jsReflectFunctions[] = {
    JS_CFUNC_DEF("apply", 3, jsReflectApply ),
    JS_CFUNC_DEF("construct", 2, jsReflectConstruct ),
    JS_CFUNC_MAGIC_DEF("defineProperty", 3, js_object_defineProperty, 1 ),
    JS_CFUNC_DEF("deleteProperty", 2, js_reflect_deleteProperty ),
    JS_CFUNC_DEF("get", 2, jsReflectGet ),
    JS_CFUNC_MAGIC_DEF("getOwnPropertyDescriptor", 2, js_object_getOwnPropertyDescriptor, 1 ),
    JS_CFUNC_MAGIC_DEF("getPrototypeOf", 1, js_object_getPrototypeOf, 1 ),
    JS_CFUNC_DEF("has", 2, jsReflectHas ),
    JS_CFUNC_MAGIC_DEF("isExtensible", 1, js_object_isExtensible, 1 ),
    JS_CFUNC_DEF("ownKeys", 1, js_reflect_ownKeys ),
    JS_CFUNC_MAGIC_DEF("preventExtensions", 1, js_object_preventExtensions, 1 ),
    JS_CFUNC_DEF("set", 3, jsReflectSet ),
    JS_CFUNC_DEF("setPrototypeOf", 2, js_reflect_setPrototypeOf ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Reflect", JS_PROP_CONFIGURABLE ),
};

const JSCFunctionListEntry jsReflectObject[] = {
    JS_OBJECT_DEF("Reflect", jsReflectFunctions, countof(jsReflectFunctions), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE ),
};

/* Proxy */

static void jsProxyFinalizer(JSRuntime *runtime, JSValue value)
{
    JSProxyData *s = (JSProxyData *)JS_GetOpaque(value, JS_CLASS_PROXY);
    if (s) {
        runtime->FreeValue(s->target);
        runtime->FreeValue(s->handler);
        runtime->Free(s);
    }
}

static void jsProxyMark(JSRuntime *runtime, JSValueConst value,
                          JS_MarkFunc *markFunction)
{
    JSProxyData *s = (JSProxyData *)JS_GetOpaque(value, JS_CLASS_PROXY);
    if (s) {
        runtime->MarkValue(s->target, markFunction);
        runtime->MarkValue(s->handler, markFunction);
    }
}

JSValue JSContext::ThrowTypeErrorRevokedProxy()
{
    JSContext *context = this;
    return context->ThrowTypeError("revoked proxy");
}

static JSProxyData *getProxyMethod(JSContext *context, JSValue *pmethod,
                                     JSValueConst object, JSAtom name)
{
    JSProxyData *s = (JSProxyData *)JS_GetOpaque(object, JS_CLASS_PROXY);
    JSValue method;

    /* safer to test recursion in all proxy methods */
    if (context->runtime->CheckStackOverflow(0)) {
        context->ThrowStackOverflow();
        return NULL;
    }

    /* 's' should never be NULL */
    if (s->isRevoked) {
        context->ThrowTypeErrorRevokedProxy();
        return NULL;
    }
    method = context->GetProperty(s->handler, name);
    if (JS_IsException(method))
        return NULL;
    if (JS_IsNull(method))
        method = JS_UNDEFINED;
    *pmethod = method;
    return s;
}

static JSValue jsProxyGetPrototype(JSContext *context, JSValueConst object)
{
    JSProxyData *s;
    JSValue method, returnValue, proto1;
    int result;

    s = getProxyMethod(context, &method, object, JS_ATOM_getPrototypeOf);
    if (!s)
        return JS_EXCEPTION;
    if (JS_IsUndefined(method))
        return context->GetPrototype(s->target);
    returnValue = JS_CallFree(context, method, s->handler, 1, (JSValueConst *)&s->target);
    if (JS_IsException(returnValue))
        return returnValue;
    if (returnValue.tag() != JS_TAG_NULL &&
        returnValue.tag() != JS_TAG_OBJECT) {
        goto fail;
    }
    result = context->IsExtensible(s->target);
    if (result < 0) {
        context->FreeValue(returnValue);
        return JS_EXCEPTION;
    }
    if (!result) {
        /* check invariant */
        proto1 = context->GetPrototype(s->target);
        if (JS_IsException(proto1)) {
            context->FreeValue(returnValue);
            return JS_EXCEPTION;
        }
        if (!jsSameValue(context, proto1, returnValue)) {
            context->FreeValue(proto1);
        fail:
            context->FreeValue(returnValue);
            return context->ThrowTypeError("proxy: inconsistent prototype");
        }
        context->FreeValue(proto1);
    }
    return returnValue;
}

static int jsProxySetPrototype(JSContext *context, JSValueConst object,
                                  JSValueConst prototypeValue)
{
    JSProxyData *s;
    JSValue method, returnValue, proto1;
    JSValueConst arguments[2];
    BOOL result;
    int res2;

    s = getProxyMethod(context, &method, object, JS_ATOM_setPrototypeOf);
    if (!s)
        return -1;
    if (JS_IsUndefined(method))
        return JS_SetPrototypeInternal(context, s->target, prototypeValue, FALSE);
    arguments[0] = s->target;
    arguments[1] = prototypeValue;
    returnValue = JS_CallFree(context, method, s->handler, 2, arguments);
    if (JS_IsException(returnValue))
        return -1;
    result = JS_ToBoolFree(context, returnValue);
    if (!result)
        return FALSE;
    res2 = context->IsExtensible(s->target);
    if (res2 < 0)
        return -1;
    if (!res2) {
        proto1 = context->GetPrototype(s->target);
        if (JS_IsException(proto1))
            return -1;
        if (!jsSameValue(context, prototypeValue, proto1)) {
            context->FreeValue(proto1);
            context->ThrowTypeError("proxy: inconsistent prototype");
            return -1;
        }
        context->FreeValue(proto1);
    }
    return TRUE;
}

static int jsProxyIsExtensible(JSContext *context, JSValueConst object)
{
    JSProxyData *s;
    JSValue method, returnValue;
    BOOL result;
    int res2;

    s = getProxyMethod(context, &method, object, JS_ATOM_isExtensible);
    if (!s)
        return -1;
    if (JS_IsUndefined(method))
        return context->IsExtensible(s->target);
    returnValue = JS_CallFree(context, method, s->handler, 1, (JSValueConst *)&s->target);
    if (JS_IsException(returnValue))
        return -1;
    result = JS_ToBoolFree(context, returnValue);
    res2 = context->IsExtensible(s->target);
    if (res2 < 0)
        return res2;
    if (result != res2) {
        context->ThrowTypeError("proxy: inconsistent isExtensible");
        return -1;
    }
    return result;
}

static int jsProxyPreventExtensions(JSContext *context, JSValueConst object)
{
    JSProxyData *s;
    JSValue method, returnValue;
    BOOL result;
    int res2;

    s = getProxyMethod(context, &method, object, JS_ATOM_preventExtensions);
    if (!s)
        return -1;
    if (JS_IsUndefined(method))
        return context->PreventExtensions(s->target);
    returnValue = JS_CallFree(context, method, s->handler, 1, (JSValueConst *)&s->target);
    if (JS_IsException(returnValue))
        return -1;
    result = JS_ToBoolFree(context, returnValue);
    if (result) {
        res2 = context->IsExtensible(s->target);
        if (res2 < 0)
            return res2;
        if (res2) {
            context->ThrowTypeError("proxy: inconsistent preventExtensions");
            return -1;
        }
    }
    return result;
}

static int jsProxyHas(JSContext *context, JSValueConst object, JSAtom atom)
{
    JSProxyData *s;
    JSValue method, ret1, atomValue;
    int returnValue, result;
    JSObject *p;
    JSValueConst arguments[2];
    BOOL res2;

    s = getProxyMethod(context, &method, object, JS_ATOM_has);
    if (!s)
        return -1;
    if (JS_IsUndefined(method))
        return context->HasProperty(s->target, atom);
    atomValue = context->AtomToValue(atom);
    if (JS_IsException(atomValue)) {
        context->FreeValue(method);
        return -1;
    }
    arguments[0] = s->target;
    arguments[1] = atomValue;
    ret1 = JS_CallFree(context, method, s->handler, 2, arguments);
    context->FreeValue(atomValue);
    if (JS_IsException(ret1))
        return -1;
    returnValue = JS_ToBoolFree(context, ret1);
    if (!returnValue) {
        JSPropertyDescriptor descriptor;
        p = JS_VALUE_GET_OBJ(s->target);
        result = JS_GetOwnPropertyInternal(context, &descriptor, p, atom);
        if (result < 0)
            return -1;
        if (result) {
            res2 = !(descriptor.flags & JS_PROP_CONFIGURABLE);
            jsFreeDescriptor(context, &descriptor);
            if (res2)
                goto inconsistent;
            result = context->IsExtensible(s->target);
            if (result < 0)
                return -1;
            if (!result) {
            inconsistent:
                context->ThrowTypeError("proxy: inconsistent has");
                return -1;
            }
        }
    }
    return returnValue;
}

static JSValue jsProxyGet(JSContext *context, JSValueConst object, JSAtom atom,
                            JSValueConst receiver)
{
    JSProxyData *s;
    JSValue method, returnValue, atomValue;
    int result;
    JSValueConst arguments[3];
    JSPropertyDescriptor descriptor;

    s = getProxyMethod(context, &method, object, JS_ATOM_get);
    if (!s)
        return JS_EXCEPTION;
    /* Note: recursion is possible thru the prototype of s->target */
    if (JS_IsUndefined(method))
        return context->GetPropertyInternal(s->target, atom, receiver, FALSE);
    atomValue = context->AtomToValue(atom);
    if (JS_IsException(atomValue)) {
        context->FreeValue(method);
        return JS_EXCEPTION;
    }
    arguments[0] = s->target;
    arguments[1] = atomValue;
    arguments[2] = receiver;
    returnValue = JS_CallFree(context, method, s->handler, 3, arguments);
    context->FreeValue(atomValue);
    if (JS_IsException(returnValue))
        return JS_EXCEPTION;
    result = JS_GetOwnPropertyInternal(context, &descriptor, JS_VALUE_GET_OBJ(s->target), atom);
    if (result < 0) {
        context->FreeValue(returnValue);
        return JS_EXCEPTION;
    }
    if (result) {
        if ((descriptor.flags & (JS_PROP_GETSET | JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE)) == 0) {
            if (!jsSameValue(context, descriptor.value, returnValue)) {
                goto fail;
            }
        } else if ((descriptor.flags & (JS_PROP_GETSET | JS_PROP_CONFIGURABLE)) == JS_PROP_GETSET) {
            if (JS_IsUndefined(descriptor.getter) && !JS_IsUndefined(returnValue)) {
            fail:
                jsFreeDescriptor(context, &descriptor);
                context->FreeValue(returnValue);
                return context->ThrowTypeError("proxy: inconsistent get");
            }
        }
        jsFreeDescriptor(context, &descriptor);
    }
    return returnValue;
}

static int jsProxySet(JSContext *context, JSValueConst object, JSAtom atom,
                        JSValueConst value, JSValueConst receiver, int flags)
{
    JSProxyData *s;
    JSValue method, ret1, atomValue;
    int returnValue, result;
    JSValueConst arguments[4];

    s = getProxyMethod(context, &method, object, JS_ATOM_set);
    if (!s)
        return -1;
    if (JS_IsUndefined(method)) {
        return context->SetPropertyInternal(s->target, atom,
                                      context->DupValue(value), receiver,
                                      flags);
    }
    atomValue = context->AtomToValue(atom);
    if (JS_IsException(atomValue)) {
        context->FreeValue(method);
        return -1;
    }
    arguments[0] = s->target;
    arguments[1] = atomValue;
    arguments[2] = value;
    arguments[3] = receiver;
    ret1 = JS_CallFree(context, method, s->handler, 4, arguments);
    context->FreeValue(atomValue);
    if (JS_IsException(ret1))
        return -1;
    returnValue = JS_ToBoolFree(context, ret1);
    if (returnValue) {
        JSPropertyDescriptor descriptor;
        result = JS_GetOwnPropertyInternal(context, &descriptor, JS_VALUE_GET_OBJ(s->target), atom);
        if (result < 0)
            return -1;
        if (result) {
            if ((descriptor.flags & (JS_PROP_GETSET | JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE)) == 0) {
                if (!jsSameValue(context, descriptor.value, value)) {
                    goto fail;
                }
            } else if ((descriptor.flags & (JS_PROP_GETSET | JS_PROP_CONFIGURABLE)) == JS_PROP_GETSET && JS_IsUndefined(descriptor.setter)) {
                fail:
                    jsFreeDescriptor(context, &descriptor);
                    context->ThrowTypeError("proxy: inconsistent set");
                    return -1;
            }
            jsFreeDescriptor(context, &descriptor);
        }
    } else {
        if ((flags & JS_PROP_THROW) ||
            ((flags & JS_PROP_THROW_STRICT) && isStrictMode(context))) {
            context->ThrowTypeError("proxy: cannot set property");
            return -1;
        }
    }
    return returnValue;
}

static JSValue jsCreateDescriptor(JSContext *context, JSValueConst value,
                              JSValueConst getter, JSValueConst setter,
                              int flags)
{
    JSValue returnValue;
    returnValue = context->NewObject();
    if (JS_IsException(returnValue))
        return returnValue;
    if (flags & JS_PROP_HAS_GET) {
        if (JS_DefinePropertyValueC(context, returnValue, JS_ATOM_get, getter,
                                    JS_PROP_C_W_E) < 0)
            goto fail;
    }
    if (flags & JS_PROP_HAS_SET) {
        if (JS_DefinePropertyValueC(context, returnValue, JS_ATOM_set, setter,
                                    JS_PROP_C_W_E) < 0)
            goto fail;
    }
    if (flags & JS_PROP_HAS_VALUE) {
        if (JS_DefinePropertyValueC(context, returnValue, JS_ATOM_value, value,
                                    JS_PROP_C_W_E) < 0)
            goto fail;
    }
    if (flags & JS_PROP_HAS_WRITABLE) {
        if (context->DefinePropertyValue(returnValue, JS_ATOM_writable,
                                   context->NewBool(flags & JS_PROP_WRITABLE),
                                   JS_PROP_C_W_E) < 0)
            goto fail;
    }
    if (flags & JS_PROP_HAS_ENUMERABLE) {
        if (context->DefinePropertyValue(returnValue, JS_ATOM_enumerable,
                                   context->NewBool(flags & JS_PROP_ENUMERABLE),
                                   JS_PROP_C_W_E) < 0)
            goto fail;
    }
    if (flags & JS_PROP_HAS_CONFIGURABLE) {
        if (context->DefinePropertyValue(returnValue, JS_ATOM_configurable,
                                   context->NewBool(flags & JS_PROP_CONFIGURABLE),
                                   JS_PROP_C_W_E) < 0)
            goto fail;
    }
    return returnValue;
 fail:
    context->FreeValue(returnValue);
    return JS_EXCEPTION;
}

/* return FALSE if not OK */
static BOOL checkDefinePropertyDescriptor(JSContext *context, const JSPropertyDescriptor *descriptor,
                                   JSValueConst value, JSValueConst getter, JSValueConst setter,
                                   int flags)
{
    if (!checkDefinePropertyFlags(descriptor->flags, flags))
        return FALSE;
    
    /* do the missing check from check_define_prop_flags() */
    if (!(descriptor->flags & JS_PROP_CONFIGURABLE)) {
        if ((descriptor->flags & JS_PROP_TMASK) == JS_PROP_GETSET) {
            if ((flags & JS_PROP_HAS_GET) &&
                !jsSameValue(context, getter, descriptor->getter)) {
                return FALSE;
            }
            if ((flags & JS_PROP_HAS_SET) &&
                !jsSameValue(context, setter, descriptor->setter)) {
                return FALSE;
            }
        } else if (!(descriptor->flags & JS_PROP_WRITABLE)) {
            if ((flags & JS_PROP_HAS_VALUE) &&
                !jsSameValue(context, value, descriptor->value)) {
                return FALSE;
            }
        }
    }
    return TRUE;
}

static int jsProxyGetOwnProperty(JSContext *context, JSPropertyDescriptor *pdesc,
                                     JSValueConst object, JSAtom property)
{
    JSProxyData *s;
    JSValue method, trapResultObject, propertyValue;
    int result, targetDescriptorReturnValue, returnValue;
    JSObject *p;
    JSValueConst arguments[2];
    JSPropertyDescriptor resultDescriptor, targetDescriptor;

    s = getProxyMethod(context, &method, object, JS_ATOM_getOwnPropertyDescriptor);
    if (!s)
        return -1;
    p = JS_VALUE_GET_OBJ(s->target);
    if (JS_IsUndefined(method)) {
        return JS_GetOwnPropertyInternal(context, pdesc, p, property);
    }
    propertyValue = context->AtomToValue(property);
    if (JS_IsException(propertyValue)) {
        context->FreeValue(method);
        return -1;
    }
    arguments[0] = s->target;
    arguments[1] = propertyValue;
    trapResultObject = JS_CallFree(context, method, s->handler, 2, arguments);
    context->FreeValue(propertyValue);
    if (JS_IsException(trapResultObject))
        return -1;
    if (!JS_IsObject(trapResultObject) && !JS_IsUndefined(trapResultObject)) {
        context->FreeValue(trapResultObject);
        goto fail;
    }
    targetDescriptorReturnValue = JS_GetOwnPropertyInternal(context, &targetDescriptor, p, property);
    if (targetDescriptorReturnValue < 0) {
        context->FreeValue(trapResultObject);
        return -1;
    }
    if (JS_IsUndefined(trapResultObject)) {
        if (targetDescriptorReturnValue) {
            BOOL temporary;
            temporary = !(targetDescriptor.flags & JS_PROP_CONFIGURABLE);
            jsFreeDescriptor(context, &targetDescriptor);
            if (temporary)
                goto fail;
            result = context->IsExtensible(s->target);
            if (result < 0)
                return -1;
            if (!result)
                goto fail;
        }
        returnValue = FALSE;
    } else {
        int flags1, extensibleTarget;
        extensibleTarget = context->IsExtensible(s->target);
        if (extensibleTarget < 0) {
            context->FreeValue(trapResultObject);
            if (targetDescriptorReturnValue)
                jsFreeDescriptor(context, &targetDescriptor);
            return -1;
        }
        result = jsObjectToDescriptor(context, &resultDescriptor, trapResultObject);
        context->FreeValue(trapResultObject);
        if (result < 0) {
            if (targetDescriptorReturnValue)
                jsFreeDescriptor(context, &targetDescriptor);
            return -1;
        }

        /* convert the result_desc.flags to property flags */
        if (resultDescriptor.flags & (JS_PROP_HAS_GET | JS_PROP_HAS_SET)) {
            resultDescriptor.flags |= JS_PROP_GETSET;
        } else {
            resultDescriptor.flags |= JS_PROP_NORMAL;
        }
        resultDescriptor.flags &= (JS_PROP_C_W_E | JS_PROP_TMASK);
        
        if (targetDescriptorReturnValue) {
            /* convert result_desc.flags to defineProperty flags */
            flags1 = resultDescriptor.flags | JS_PROP_HAS_CONFIGURABLE | JS_PROP_HAS_ENUMERABLE;
            if (resultDescriptor.flags & JS_PROP_GETSET)
                flags1 |= JS_PROP_HAS_GET | JS_PROP_HAS_SET;
            else
                flags1 |= JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE;
            if (!checkDefinePropertyDescriptor(context, &targetDescriptor, resultDescriptor.value,
                                        resultDescriptor.getter, resultDescriptor.setter, flags1)) {
                goto fail1;
            }
        } else {
            if (!extensibleTarget)
                goto fail1;
        }
        if (!(resultDescriptor.flags & JS_PROP_CONFIGURABLE)) {
            if (!targetDescriptorReturnValue || (targetDescriptor.flags & JS_PROP_CONFIGURABLE))
                goto fail1;
            if ((resultDescriptor.flags &
                 (JS_PROP_GETSET | JS_PROP_WRITABLE)) == 0 &&
                targetDescriptorReturnValue &&
                (targetDescriptor.flags & JS_PROP_WRITABLE) != 0) {
                /* proxy-missing-checks */
            fail1:
                jsFreeDescriptor(context, &resultDescriptor);
                if (targetDescriptorReturnValue)
                    jsFreeDescriptor(context, &targetDescriptor);
            fail:
                context->ThrowTypeError("proxy: inconsistent getOwnPropertyDescriptor");
                return -1;
            }
        }
        if (targetDescriptorReturnValue)
            jsFreeDescriptor(context, &targetDescriptor);
        returnValue = TRUE;
        if (pdesc) {
            *pdesc = resultDescriptor;
        } else {
            jsFreeDescriptor(context, &resultDescriptor);
        }
    }
    return returnValue;
}

static int jsProxyDefineOwnProperty(JSContext *context, JSValueConst object,
                                        JSAtom property, JSValueConst value,
                                        JSValueConst getter, JSValueConst setter,
                                        int flags)
{
    JSProxyData *s;
    JSValue method, ret1, propertyValue, descriptorValue;
    int result, returnValue, extensibleTarget;
    JSObject *p;
    JSValueConst arguments[3];
    JSPropertyDescriptor descriptor;
    BOOL settingNotConfigurable;

    s = getProxyMethod(context, &method, object, JS_ATOM_defineProperty);
    if (!s)
        return -1;
    if (JS_IsUndefined(method)) {
        return context->DefineProperty(s->target, property, value, getter, setter, flags);
    }
    propertyValue = context->AtomToValue(property);
    if (JS_IsException(propertyValue)) {
        context->FreeValue(method);
        return -1;
    }
    descriptorValue = jsCreateDescriptor(context, value, getter, setter, flags);
    if (JS_IsException(descriptorValue)) {
        context->FreeValue(propertyValue);
        context->FreeValue(method);
        return -1;
    }
    arguments[0] = s->target;
    arguments[1] = propertyValue;
    arguments[2] = descriptorValue;
    ret1 = JS_CallFree(context, method, s->handler, 3, arguments);
    context->FreeValue(propertyValue);
    context->FreeValue(descriptorValue);
    if (JS_IsException(ret1))
        return -1;
    returnValue = JS_ToBoolFree(context, ret1);
    if (!returnValue) {
        if (flags & JS_PROP_THROW) {
            context->ThrowTypeError("proxy: defineProperty exception");
            return -1;
        } else {
            return 0;
        }
    }
    p = JS_VALUE_GET_OBJ(s->target);
    result = JS_GetOwnPropertyInternal(context, &descriptor, p, property);
    if (result < 0)
        return -1;
    extensibleTarget = context->IsExtensible(s->target);
    if (extensibleTarget < 0) {
        if (result)
            jsFreeDescriptor(context, &descriptor);
        return -1;
    }
    settingNotConfigurable = ((flags & (JS_PROP_HAS_CONFIGURABLE |
                                          JS_PROP_CONFIGURABLE)) ==
                                JS_PROP_HAS_CONFIGURABLE);
    if (!result) {
        if (!extensibleTarget || settingNotConfigurable)
            goto fail;
    } else {
        if (!checkDefinePropertyDescriptor(context, &descriptor, value, getter, setter, flags))
            goto fail1;

        /* additional checks */
        if ((descriptor.flags & JS_PROP_CONFIGURABLE) && settingNotConfigurable)
            goto fail1;

        if ((descriptor.flags & JS_PROP_TMASK) != JS_PROP_GETSET &&
            (descriptor.flags & (JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE)) == JS_PROP_WRITABLE &&
            (flags & (JS_PROP_HAS_WRITABLE | JS_PROP_WRITABLE)) == JS_PROP_HAS_WRITABLE) {
        fail1:
            jsFreeDescriptor(context, &descriptor);
        fail:
            context->ThrowTypeError("proxy: inconsistent defineProperty");
            return -1;
        }
        jsFreeDescriptor(context, &descriptor);
    }
    return 1;
}

static int jsProxyDeleteProperty(JSContext *context, JSValueConst object,
                                    JSAtom atom)
{
    JSProxyData *s;
    JSValue method, returnValue, atomValue;
    int result, res2, isExtensible;
    JSValueConst arguments[2];

    s = getProxyMethod(context, &method, object, JS_ATOM_deleteProperty);
    if (!s)
        return -1;
    if (JS_IsUndefined(method)) {
        return context->DeleteProperty(s->target, atom, 0);
    }
    atomValue = context->AtomToValue(atom);;
    if (JS_IsException(atomValue)) {
        context->FreeValue(method);
        return -1;
    }
    arguments[0] = s->target;
    arguments[1] = atomValue;
    returnValue = JS_CallFree(context, method, s->handler, 2, arguments);
    context->FreeValue(atomValue);
    if (JS_IsException(returnValue))
        return -1;
    result = JS_ToBoolFree(context, returnValue);
    if (result) {
        JSPropertyDescriptor descriptor;
        res2 = JS_GetOwnPropertyInternal(context, &descriptor, JS_VALUE_GET_OBJ(s->target), atom);
        if (res2 < 0)
            return -1;
        if (res2) {
            if (!(descriptor.flags & JS_PROP_CONFIGURABLE))
                goto fail;
            isExtensible = context->IsExtensible(s->target);
            if (isExtensible < 0)
                goto fail1;
            if (!isExtensible) {
                /* proxy-missing-checks */
            fail:
                context->ThrowTypeError("proxy: inconsistent deleteProperty");
            fail1:
                jsFreeDescriptor(context, &descriptor);
                return -1;
            }
            jsFreeDescriptor(context, &descriptor);
        }
    }
    return result;
}

/* return the index of the property or -1 if not found */
static int findPropertyKey(const JSPropertyEnum *tab, int n, JSAtom atom)
{
    int i;
    for(i = 0; i < n; i++) {
        if (tab[i].atom == atom)
            return i;
    }
    return -1;
}

static int jsProxyGetOwnPropertyNames(JSContext *context,
                                           JSPropertyEnum **ptab,
                                           uint32_t *plen,
                                           JSValueConst object)
{
    JSProxyData *s;
    JSValue method, propertyArray, value;
    int64_t len64;
    uint32_t length, i, len2;
    JSPropertyEnum *tab, *tab2;
    JSAtom atom;
    JSPropertyDescriptor descriptor;
    int result, isExtensible, index;

    s = getProxyMethod(context, &method, object, JS_ATOM_ownKeys);
    if (!s)
        return -1;
    if (JS_IsUndefined(method)) {
        return JS_GetOwnPropertyNamesInternal(context, ptab, plen,
                                      JS_VALUE_GET_OBJ(s->target),
                                      JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK);
    }
    propertyArray = JS_CallFree(context, method, s->handler, 1, (JSValueConst *)&s->target);
    if (JS_IsException(propertyArray))
        return -1;
    /* CreateListFromArrayLike() requires an object */
    if (!JS_IsObject(propertyArray)) {
        context->FreeValue(propertyArray);
        context->ThrowTypeError("proxy: ownKeys must return an object");
        return -1;
    }
    tab = NULL;
    length = 0;
    tab2 = NULL;
    len2 = 0;
    if (jsGetLength64(context, &len64, propertyArray))
        goto fail;
    if (len64 > INT32_MAX) {
        context->ThrowOutOfMemory();
        goto fail;
    }
    length = len64;
    if (length > 0) {
        tab = (JSPropertyEnum *)context->MalloczArray(length, sizeof(tab[0]));
        if (!tab)
            goto fail;
    }
    for(i = 0; i < length; i++) {
        value = context->GetPropertyUint32(propertyArray, i);
        if (JS_IsException(value))
            goto fail;
        if (!JS_IsString(value) && !JS_IsSymbol(value)) {
            context->FreeValue(value);
            context->ThrowTypeError("proxy: properties must be strings or symbols");
            goto fail;
        }
        atom = context->ValueToAtom(value);
        context->FreeValue(value);
        if (atom == JS_ATOM_NULL)
            goto fail;
        tab[i].atom = atom;
        tab[i].isEnumerable = FALSE; /* XXX: redundant? */
    }

    /* check duplicate properties (XXX: inefficient, could store the
     * properties an a temporary object to use the hash) */
    for(i = 1; i < length; i++) {
        if (findPropertyKey(tab, i, tab[i].atom) >= 0) {
            context->ThrowTypeError("proxy: duplicate property");
            goto fail;
        }
    }

    isExtensible = context->IsExtensible(s->target);
    if (isExtensible < 0)
        goto fail;

    /* check if there are non configurable properties */
    if (s->isRevoked) {
        context->ThrowTypeErrorRevokedProxy();
        goto fail;
    }
    if (JS_GetOwnPropertyNamesInternal(context, &tab2, &len2, JS_VALUE_GET_OBJ(s->target),
                               JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK))
        goto fail;
    for(i = 0; i < len2; i++) {
        if (s->isRevoked) {
            context->ThrowTypeErrorRevokedProxy();
            goto fail;
        }
        result = JS_GetOwnPropertyInternal(context, &descriptor, JS_VALUE_GET_OBJ(s->target),
                                tab2[i].atom);
        if (result < 0)
            goto fail;
        if (result) {  /* safety, property should be found */
            jsFreeDescriptor(context, &descriptor);
            if (!(descriptor.flags & JS_PROP_CONFIGURABLE) || !isExtensible) {
                index = findPropertyKey(tab, length, tab2[i].atom);
                if (index < 0) {
                    context->ThrowTypeError("proxy: target property must be present in proxy ownKeys");
                    goto fail;
                }
                /* mark the property as found */
                if (!isExtensible)
                    tab[index].isEnumerable = TRUE;
            }
        }
    }
    if (!isExtensible) {
        /* check that all property in 'tab' were checked */
        for(i = 0; i < length; i++) {
            if (!tab[i].isEnumerable) {
                context->ThrowTypeError("proxy: property not present in target were returned by non extensible proxy");
                goto fail;
            }
        }
    }

    context->FreePropertyEnum(tab2, len2);
    context->FreeValue(propertyArray);
    *ptab = tab;
    *plen = length;
    return 0;
 fail:
    context->FreePropertyEnum(tab2, len2);
    context->FreePropertyEnum(tab, length);
    context->FreeValue(propertyArray);
    return -1;
}

static JSValue jsProxyCallConstructor(JSContext *context, JSValueConst functionObject,
                                         JSValueConst new_target,
                                         int argumentCount, JSValueConst *argumentValues)
{
    JSProxyData *s;
    JSValue method, argumentArray, returnValue;
    JSValueConst arguments[3];

    s = getProxyMethod(context, &method, functionObject, JS_ATOM_construct);
    if (!s)
        return JS_EXCEPTION;
    if (!JS_IsConstructor(context, s->target))
        return context->ThrowTypeErrorNotAConstructor(s->target);
    if (JS_IsUndefined(method))
        return context->CallConstructor2(s->target, new_target, argumentCount, argumentValues);
    argumentArray = jsCreateArray(context, argumentCount, argumentValues);
    if (JS_IsException(argumentArray)) {
        returnValue = JS_EXCEPTION;
        goto fail;
    }
    arguments[0] = s->target;
    arguments[1] = argumentArray;
    arguments[2] = new_target;
    returnValue = context->Call(method, s->handler, 3, arguments);
    if (!JS_IsException(returnValue) && returnValue.tag() != JS_TAG_OBJECT) {
        context->FreeValue(returnValue);
        returnValue = context->ThrowTypeErrorNotAnObject();
    }
 fail:
    context->FreeValue(method);
    context->FreeValue(argumentArray);
    return returnValue;
}

static JSValue jsProxyCall(JSContext *context, JSValueConst functionObject,
                             JSValueConst this_obj,
                             int argumentCount, JSValueConst *argumentValues, int flags)
{
    JSProxyData *s;
    JSValue method, argumentArray, returnValue;
    JSValueConst arguments[3];

    if (flags & JS_CALL_FLAG_CONSTRUCTOR)
        return jsProxyCallConstructor(context, functionObject, this_obj, argumentCount, argumentValues);

    s = getProxyMethod(context, &method, functionObject, JS_ATOM_apply);
    if (!s)
        return JS_EXCEPTION;
    if (!s->isFunction) {
        context->FreeValue(method);
        return context->ThrowTypeError("not a function");
    }
    if (JS_IsUndefined(method))
        return context->Call(s->target, this_obj, argumentCount, argumentValues);
    argumentArray = jsCreateArray(context, argumentCount, argumentValues);
    if (JS_IsException(argumentArray)) {
        returnValue = JS_EXCEPTION;
        goto fail;
    }
    arguments[0] = s->target;
    arguments[1] = this_obj;
    arguments[2] = argumentArray;
    returnValue = context->Call(method, s->handler, 3, arguments);
 fail:
    context->FreeValue(method);
    context->FreeValue(argumentArray);
    return returnValue;
}

/* `js_resolve_proxy`: resolve the proxy chain
   `*pval` is updated with to ultimate proxy target
   `throw_exception` controls whether exceptions are thown or not
   - return -1 in case of error
   - otherwise return 0
 */
int jsResolveProxy(JSContext *context, JSValueConst *pval, BOOL throwException) {
    int depth = 0;
    JSObject *p;
    JSProxyData *s;

    while ((*pval).tag() == JS_TAG_OBJECT) {
        p = JS_VALUE_GET_OBJ(*pval);
        if (p->class_id != JS_CLASS_PROXY)
            break;
        if (depth++ > 1000) {
            if (throwException)
                context->ThrowStackOverflow();
            return -1;
        }
        s = (JSProxyData *)p->u.opaque;
        if (s->isRevoked) {
            if (throwException)
                context->ThrowTypeErrorRevokedProxy();
            return -1;
        }
        *pval = s->target;
    }
    return 0;
}

JS_FWD_STATIC_CONST JSClassExoticMethods jsProxyExoticMethods = {
    .getOwnProperty = jsProxyGetOwnProperty,
    .getOwnPropertyNames = jsProxyGetOwnPropertyNames,
    .deleteProperty = jsProxyDeleteProperty,
    .defineOwnProperty = jsProxyDefineOwnProperty,
    .hasProperty = jsProxyHas,
    .get_property = jsProxyGet,
    .set_property = jsProxySet,
    .getPrototype = jsProxyGetPrototype,
    .setPrototype = jsProxySetPrototype,
    .isExtensible = jsProxyIsExtensible,
    .preventExtensions = jsProxyPreventExtensions,
};

static JSValue jsProxyConstructor(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst target, handler;
    JSValue object;
    JSProxyData *s;

    target = argumentValues[0];
    handler = argumentValues[1];
    if (target.tag() != JS_TAG_OBJECT ||
        handler.tag() != JS_TAG_OBJECT)
        return context->ThrowTypeErrorNotAnObject();

    object = context->NewObjectProtoClass(JS_NULL, JS_CLASS_PROXY);
    if (JS_IsException(object))
        return object;
    s = (JSProxyData *)context->Malloc(sizeof(JSProxyData));
    if (!s) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    s->target = context->DupValue(target);
    s->handler = context->DupValue(handler);
    s->isFunction = JS_IsFunction(context, target);
    s->isRevoked = FALSE;
    JS_SetOpaque(object, s);
    context->SetConstructorBit(object, JS_IsConstructor(context, target));
    return object;
}

static JSValue jsProxyRevoke(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues, int magic,
                               JSValue *functionData)
{
    JSProxyData *s = (JSProxyData *)JS_GetOpaque(functionData[0], JS_CLASS_PROXY);
    if (s) {
        /* We do not free the handler and target in case they are
           referenced as constants in the C call stack */
        s->isRevoked = TRUE;
        context->FreeValue(functionData[0]);
        functionData[0] = JS_NULL;
    }
    return JS_UNDEFINED;
}

static JSValue jsProxyRevokeConstructor(JSContext *context,
                                           JSValueConst proxyObject)
{
    return context->NewCFunctionData(jsProxyRevoke, 0, 0, 1, &proxyObject);
}

static JSValue jsProxyRevocable(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSValue proxyObject, revokeObject = JS_UNDEFINED, object = JS_UNDEFINED;

    proxyObject = jsProxyConstructor(context, JS_UNDEFINED, argumentCount, argumentValues);
    if (JS_IsException(proxyObject))
        goto fail;
    revokeObject = jsProxyRevokeConstructor(context, proxyObject);
    if (JS_IsException(revokeObject))
        goto fail;
    object = context->NewObject();
    if (JS_IsException(object))
        goto fail;
    // XXX: exceptions?
    if (JS_DefinePropertyValueC(context, object, JS_ATOM_proxy, proxyObject, JS_PROP_C_W_E) < 0 ||
        JS_DefinePropertyValueC(context, object, JS_ATOM_revoke, revokeObject, JS_PROP_C_W_E) < 0) {
        goto fail;
    }
    context->FreeValue(proxyObject);
    context->FreeValue(revokeObject);
    return object;
 fail:
    context->FreeValue(proxyObject);
    context->FreeValue(revokeObject);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static const JSCFunctionListEntry jsProxyFunctions[] = {
    JS_CFUNC_DEF("revocable", 2, jsProxyRevocable ),
};

static const JSClassShortDef jsProxyClassDefinition[] = {
    { JS_ATOM_Object, jsProxyFinalizer, jsProxyMark }, /* JS_CLASS_PROXY */
};

int JSContext::AddIntrinsicProxy()
{
    JSContext *context = this;
    JSRuntime *runtime = context->runtime;
    JSValue obj1;

    if (!runtime->IsRegisteredClass(JS_CLASS_PROXY)) {
        if (initializeClassRange(runtime, jsProxyClassDefinition, JS_CLASS_PROXY,
                             countof(jsProxyClassDefinition)))
            return -1;
        runtime->classArray[JS_CLASS_PROXY].exotic = &jsProxyExoticMethods;
        runtime->classArray[JS_CLASS_PROXY].call = jsProxyCall;
    }

    /* additional fields: name, length */
    obj1 = JS_NewCFunction3(context, jsProxyConstructor, CSTR("Proxy"), 2,
                            JS_CFUNC_constructor, 0,
                            context->functionPrototype, countof(jsProxyFunctions) + 2);
    if (JS_IsException(obj1))
        return -1;
    context->SetConstructorBit(obj1, TRUE);
    if (context->SetPropertyFunctionList(obj1, jsProxyFunctions,
                                   countof(jsProxyFunctions)))
        goto fail;
    if (context->DefinePropertyValueStr(context->globalObject, CSTR("Proxy"),
                                  obj1, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
        goto fail;
    return 0;
 fail:
    context->FreeValue(obj1);
    return -1;
}

/* Symbol */

JSValue jsSymbolConstructor(JSContext *context, JSValueConst new_target,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSValue str;
    JSString *p;

    if (!JS_IsUndefined(new_target))
        return context->ThrowTypeErrorNotAConstructor(new_target);
    if (argumentCount == 0 || JS_IsUndefined(argumentValues[0])) {
        p = NULL;
    } else {
        str = context->ToString(argumentValues[0]);
        if (JS_IsException(str))
            return JS_EXCEPTION;
        p = JS_VALUE_GET_STRING(str);
    }
    return JS_NewSymbolInternal(context, p, JS_ATOM_TYPE_SYMBOL);
}

static JSValue js_thisSymbolValue(JSContext *context, JSValueConst thisValue)
{
    if (thisValue.tag() == JS_TAG_SYMBOL)
        return context->DupValue(thisValue);

    if (thisValue.tag() == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(thisValue);
        if (p->class_id == JS_CLASS_SYMBOL) {
            if (p->u.objectData.tag() == JS_TAG_SYMBOL)
                return context->DupValue(p->u.objectData);
        }
    }
    return context->ThrowTypeError("not a symbol");
}

static JSValue js_symbol_toString(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    JSValue value, returnValue;
    value = js_thisSymbolValue(context, thisValue);
    if (JS_IsException(value))
        return value;
    /* XXX: use JS_ToStringInternal() with a flags */
    returnValue = jsStringConstructor(context, JS_UNDEFINED, 1, (JSValueConst *)&value);
    context->FreeValue(value);
    return returnValue;
}

static JSValue js_symbol_valueOf(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    return js_thisSymbolValue(context, thisValue);
}

static JSValue jsSymbolGetDescription(JSContext *context, JSValueConst thisValue)
{
    JSValue value, returnValue;
    JSAtomStruct *p;

    value = js_thisSymbolValue(context, thisValue);
    if (JS_IsException(value))
        return value;
    p = (JSAtomStruct *)value.asPointer();
    if (p->length == 0 && p->isWideChar != 0) {
        returnValue = JS_UNDEFINED;
    } else {
        returnValue = context->AtomToString(context->runtime->GetAtomIndex(p));
    }
    context->FreeValue(value);
    return returnValue;
}

const JSCFunctionListEntry jsSymbolPrototypeFunctions[] = {
    JS_CFUNC_DEF("toString", 0, js_symbol_toString ),
    JS_CFUNC_DEF("valueOf", 0, js_symbol_valueOf ),
    // XXX: should have writable: false
    JS_CFUNC_DEF("[Symbol.toPrimitive]", 1, js_symbol_valueOf ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Symbol", JS_PROP_CONFIGURABLE ),
    JS_CGETSET_DEF("description", jsSymbolGetDescription, NULL ),
};

static JSValue jsSymbolFor(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    JSValue str;

    str = context->ToString(argumentValues[0]);
    if (JS_IsException(str))
        return JS_EXCEPTION;
    return JS_NewSymbolInternal(context, JS_VALUE_GET_STRING(str), JS_ATOM_TYPE_GLOBAL_SYMBOL);
}

static JSValue js_symbol_keyFor(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSAtomStruct *p;

    if (!JS_IsSymbol(argumentValues[0]))
        return context->ThrowTypeError("not a symbol");
    p = (JSAtomStruct *)argumentValues[0].asPointer();
    if (p->atomType != JS_ATOM_TYPE_GLOBAL_SYMBOL)
        return JS_UNDEFINED;
    return context->DupValue(JS_MKPTR(JS_TAG_STRING, p));
}

const JSCFunctionListEntry jsSymbolFunctions[] = {
    JS_CFUNC_DEF("for", 1, jsSymbolFor ),
    JS_CFUNC_DEF("keyFor", 1, js_symbol_keyFor ),
    JS_PROP_ATOM_DEF("toPrimitive", JS_ATOM_Symbol_toPrimitive, 0),
    JS_PROP_ATOM_DEF("iterator", JS_ATOM_Symbol_iterator, 0),
    JS_PROP_ATOM_DEF("match", JS_ATOM_Symbol_match, 0),
    JS_PROP_ATOM_DEF("matchAll", JS_ATOM_Symbol_matchAll, 0),
    JS_PROP_ATOM_DEF("replace", JS_ATOM_Symbol_replace, 0),
    JS_PROP_ATOM_DEF("search", JS_ATOM_Symbol_search, 0),
    JS_PROP_ATOM_DEF("split", JS_ATOM_Symbol_split, 0),
    JS_PROP_ATOM_DEF("toStringTag", JS_ATOM_Symbol_toStringTag, 0),
    JS_PROP_ATOM_DEF("isConcatSpreadable", JS_ATOM_Symbol_isConcatSpreadable, 0),
    JS_PROP_ATOM_DEF("hasInstance", JS_ATOM_Symbol_hasInstance, 0),
    JS_PROP_ATOM_DEF("species", JS_ATOM_Symbol_species, 0),
    JS_PROP_ATOM_DEF("unscopables", JS_ATOM_Symbol_unscopables, 0),
    JS_PROP_ATOM_DEF("asyncIterator", JS_ATOM_Symbol_asyncIterator, 0),
    JS_PROP_ATOM_DEF("dispose", JS_ATOM_Symbol_dispose, 0),
    JS_PROP_ATOM_DEF("asyncDispose", JS_ATOM_Symbol_asyncDispose, 0),
};
