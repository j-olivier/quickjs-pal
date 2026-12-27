/*
 * QuickJS Javascript Engine
 *
 * Object class
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* Object class */

JSValue JSContext::ToObject(JSValueConst value)
{
    JSContext *context = this;
    int tag = value.normTag();
    JSValue object;

    switch(tag) {
    default:
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED:
        return context->ThrowTypeError("cannot convert to object");
    case JS_TAG_OBJECT:
    case JS_TAG_EXCEPTION:
        return context->DupValue(value);
    case JS_TAG_SHORT_BIG_INT:
    case JS_TAG_BIG_INT:
        object = context->NewObjectClass(JS_CLASS_BIG_INT);
        goto set_value;
    case JS_TAG_INT:
    case JS_TAG_FLOAT64:
        object = context->NewObjectClass(JS_CLASS_NUMBER);
        goto set_value;
    case JS_TAG_STRING:
    case JS_TAG_STRING_ROPE:
        /* XXX: should call the string constructor */
        {
            JSValue str;
            str = context->ToString(value); /* ensure that we never store a rope */
            if (JS_IsException(str))
                return JS_EXCEPTION;
            object = context->NewObjectClass(JS_CLASS_STRING);
            if (!JS_IsException(object)) {
                context->DefinePropertyValue(object, JS_ATOM_length,
                                       context->NewInt32(JS_VALUE_GET_STRING(str)->length), 0);
                JS_SetObjectData(context, object, context->DupValue(str));
            }
            context->FreeValue(str);
            return object;
        }
    case JS_TAG_BOOL:
        object = context->NewObjectClass(JS_CLASS_BOOLEAN);
        goto set_value;
    case JS_TAG_SYMBOL:
        object = context->NewObjectClass(JS_CLASS_SYMBOL);
    set_value:
        if (!JS_IsException(object))
            JS_SetObjectData(context, object, context->DupValue(value));
        return object;
    }
}

JSValue JS_ToObjectFree(JSContext *context, JSValue value)
{
    JSValue object = context->ToObject(value);
    context->FreeValue(value);
    return object;
}

int jsObjectToDescriptor(JSContext *context, JSPropertyDescriptor *d,
                          JSValueConst descriptor)
{
    JSValue value, getter, setter, property;
    int present, flags;

    if (!JS_IsObject(descriptor)) {
        context->ThrowTypeErrorNotAnObject();
        return -1;
    }
    flags = 0;
    value = JS_UNDEFINED;
    getter = JS_UNDEFINED;
    setter = JS_UNDEFINED;
    present = JS_TryGetProperty(context, descriptor, JS_ATOM_enumerable, &property);
    if (present < 0)
        goto fail;
    if (present) {
        flags |= JS_PROP_HAS_ENUMERABLE;
        if (JS_ToBoolFree(context, property))
            flags |= JS_PROP_ENUMERABLE;
    }
    present = JS_TryGetProperty(context, descriptor, JS_ATOM_configurable, &property);
    if (present < 0)
        goto fail;
    if (present) {
        flags |= JS_PROP_HAS_CONFIGURABLE;
        if (JS_ToBoolFree(context, property))
            flags |= JS_PROP_CONFIGURABLE;
    }
    present = JS_TryGetProperty(context, descriptor, JS_ATOM_value, &value);
    if (present < 0)
        goto fail;
    if (present) {
        flags |= JS_PROP_HAS_VALUE;
    }
    present = JS_TryGetProperty(context, descriptor, JS_ATOM_writable, &property);
    if (present < 0)
        goto fail;
    if (present) {
        flags |= JS_PROP_HAS_WRITABLE;
        if (JS_ToBoolFree(context, property))
            flags |= JS_PROP_WRITABLE;
    }
    present = JS_TryGetProperty(context, descriptor, JS_ATOM_get, &getter);
    if (present < 0)
        goto fail;
    if (present) {
        flags |= JS_PROP_HAS_GET;
        if (!(JS_IsUndefined(getter) || JS_IsFunction(context, getter))) {
            context->ThrowTypeError("invalid getter");
            goto fail;
        }
    }
    present = JS_TryGetProperty(context, descriptor, JS_ATOM_set, &setter);
    if (present < 0)
        goto fail;
    if (present) {
        flags |= JS_PROP_HAS_SET;
        if (!(JS_IsUndefined(setter) || JS_IsFunction(context, setter))) {
            context->ThrowTypeError("invalid setter");
            goto fail;
        }
    }
    if ((flags & (JS_PROP_HAS_SET | JS_PROP_HAS_GET)) &&
        (flags & (JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE))) {
        context->ThrowTypeError("cannot have setter/getter and value or writable");
        goto fail;
    }
    d->flags = flags;
    d->value = value;
    d->getter = getter;
    d->setter = setter;
    return 0;
 fail:
    context->FreeValue(value);
    context->FreeValue(getter);
    context->FreeValue(setter);
    return -1;
}

static __exception int JS_DefinePropertyDesc(JSContext *context, JSValueConst object,
                                             JSAtom property, JSValueConst descriptor,
                                             int flags)
{
    JSPropertyDescriptor d;
    int returnValue;

    if (jsObjectToDescriptor(context, &d, descriptor) < 0)
        return -1;

    returnValue = context->DefineProperty(object, property,
                            d.value, d.getter, d.setter, d.flags | flags);
    jsFreeDescriptor(context, &d);
    return returnValue;
}

static __exception int JS_ObjectDefineProperties(JSContext *context,
                                                 JSValueConst object,
                                                 JSValueConst properties)
{
    JSValue props, *descs = NULL;
    JSObject *p;
    JSPropertyEnum *atoms;
    uint32_t length, i;
    int returnValue = -1;

    if (!JS_IsObject(object)) {
        context->ThrowTypeErrorNotAnObject();
        return -1;
    }
    props = context->ToObject(properties);
    if (JS_IsException(props))
        return -1;
    p = JS_VALUE_GET_OBJ(props);
    if (JS_GetOwnPropertyNamesInternal(context, &atoms, &length, p, JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK) < 0)
        goto exception;
    descs = (JSValue *)context->MallocArray(length, sizeof(descs[0]));
    if (!descs)
        goto exception;
    for(i = 0; i < length; i++)
        descs[i] = JS_UNDEFINED;
    for(i = 0; i < length; i++) {
        JSPropertyDescriptor propertyDescriptor;
        int result;
        /* must do the getOwnProperty here to respect the spec */
        result = JS_GetOwnPropertyInternal(context, &propertyDescriptor, p, atoms[i].atom);
        if (result < 0)
            goto exception;
        if (result) {
            atoms[i].isEnumerable = (propertyDescriptor.flags & JS_PROP_ENUMERABLE) != 0;
            jsFreeDescriptor(context, &propertyDescriptor);
            if (atoms[i].isEnumerable) {
                JSValue descriptor;
                descriptor = context->GetProperty(props, atoms[i].atom);
                if (JS_IsException(descriptor))
                    goto exception;
                descs[i] = descriptor;
            }
        } else {
            atoms[i].isEnumerable = FALSE;
        }
    }
    for(i = 0; i < length; i++) {
        if (atoms[i].isEnumerable) {
            if (JS_DefinePropertyDesc(context, object, atoms[i].atom, descs[i], JS_PROP_THROW) < 0)
                goto exception;
        }
    }
    returnValue = 0;

exception:
    if (descs) {
        for(i = 0; i < length; i++)
            context->FreeValue(descs[i]);
        context->Free(descs);
    }
    context->FreePropertyEnum(atoms, length);
    context->FreeValue(props);
    return returnValue;
}

JSValue jsObjectConstructor(JSContext *context, JSValueConst new_target,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSValue returnValue;
    if (!JS_IsUndefined(new_target) &&
        JS_VALUE_GET_OBJ(new_target) !=
        JS_VALUE_GET_OBJ(JS_GetActiveFunction(context))) {
        returnValue = context->CreateFromConstructor(new_target, JS_CLASS_OBJECT);
    } else {
        int tag = argumentValues[0].normTag();
        switch(tag) {
        case JS_TAG_NULL:
        case JS_TAG_UNDEFINED:
            returnValue = context->NewObject();
            break;
        default:
            returnValue = context->ToObject(argumentValues[0]);
            break;
        }
    }
    return returnValue;
}

static JSValue jsObjectCreate(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst prototype, props;
    JSValue object;

    prototype = argumentValues[0];
    if (!JS_IsObject(prototype) && !JS_IsNull(prototype))
        return context->ThrowTypeError("not a prototype");
    object = context->NewObjectProto(prototype);
    if (JS_IsException(object))
        return JS_EXCEPTION;
    props = argumentValues[1];
    if (!JS_IsUndefined(props)) {
        if (JS_ObjectDefineProperties(context, object, props)) {
            context->FreeValue(object);
            return JS_EXCEPTION;
        }
    }
    return object;
}

JSValue js_object_getPrototypeOf(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValueConst value;

    value = argumentValues[0];
    if (value.tag() != JS_TAG_OBJECT) {
        /* ES6 feature non compatible with ES5.1: primitive types are
           accepted */
        if (magic || value.tag() == JS_TAG_NULL ||
            value.tag() == JS_TAG_UNDEFINED)
            return context->ThrowTypeErrorNotAnObject();
    }
    return context->GetPrototype(value);
}

static JSValue js_object_setPrototypeOf(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst object;
    object = argumentValues[0];
    if (JS_SetPrototypeInternal(context, object, argumentValues[1], TRUE) < 0)
        return JS_EXCEPTION;
    return context->DupValue(object);
}

/* magic = 1 if called as Reflect.defineProperty */
JSValue js_object_defineProperty(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValueConst object, property, descriptor;
    int returnValue, flags;
    JSAtom atom;

    object = argumentValues[0];
    property = argumentValues[1];
    descriptor = argumentValues[2];

    if (object.tag() != JS_TAG_OBJECT)
        return context->ThrowTypeErrorNotAnObject();
    atom = context->ValueToAtom(property);
    if (unlikely(atom == JS_ATOM_NULL))
        return JS_EXCEPTION;
    flags = 0;
    if (!magic)
        flags |= JS_PROP_THROW;
    returnValue = JS_DefinePropertyDesc(context, object, atom, descriptor, flags);
    context->FreeAtom(atom);
    if (returnValue < 0) {
        return JS_EXCEPTION;
    } else if (magic) {
        return context->NewBool(returnValue);
    } else {
        return context->DupValue(object);
    }
}

static JSValue js_object_defineProperties(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues)
{
    // defineProperties(obj, properties)
    JSValueConst object = argumentValues[0];

    if (JS_ObjectDefineProperties(context, object, argumentValues[1]))
        return JS_EXCEPTION;
    else
        return context->DupValue(object);
}

/* magic = 1 if called as __defineSetter__ */
static JSValue js_object___defineGetter__(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValue object;
    JSValueConst property, value, get, set;
    int returnValue, flags;
    JSAtom atom;

    property = argumentValues[0];
    value = argumentValues[1];

    object = context->ToObject(thisValue);
    if (JS_IsException(object))
        return JS_EXCEPTION;

    if (checkFunction(context, value)) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    atom = context->ValueToAtom(property);
    if (unlikely(atom == JS_ATOM_NULL)) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    flags = JS_PROP_THROW |
        JS_PROP_HAS_ENUMERABLE | JS_PROP_ENUMERABLE |
        JS_PROP_HAS_CONFIGURABLE | JS_PROP_CONFIGURABLE;
    if (magic) {
        get = JS_UNDEFINED;
        set = value;
        flags |= JS_PROP_HAS_SET;
    } else {
        get = value;
        set = JS_UNDEFINED;
        flags |= JS_PROP_HAS_GET;
    }
    returnValue = context->DefineProperty(object, atom, JS_UNDEFINED, get, set, flags);
    context->FreeValue(object);
    context->FreeAtom(atom);
    if (returnValue < 0) {
        return JS_EXCEPTION;
    } else {
        return JS_UNDEFINED;
    }
}

JSValue js_object_getOwnPropertyDescriptor(JSContext *context, JSValueConst thisValue,
                                                  int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValueConst property;
    JSAtom atom;
    JSValue returnValue, object;
    JSPropertyDescriptor descriptor;
    int result, flags;

    if (magic) {
        /* Reflect.getOwnPropertyDescriptor case */
        if (argumentValues[0].tag() != JS_TAG_OBJECT)
            return context->ThrowTypeErrorNotAnObject();
        object = context->DupValue(argumentValues[0]);
    } else {
        object = context->ToObject(argumentValues[0]);
        if (JS_IsException(object))
            return object;
    }
    property = argumentValues[1];
    atom = context->ValueToAtom(property);
    if (unlikely(atom == JS_ATOM_NULL))
        goto exception;
    returnValue = JS_UNDEFINED;
    if (object.tag() == JS_TAG_OBJECT) {
        result = JS_GetOwnPropertyInternal(context, &descriptor, JS_VALUE_GET_OBJ(object), atom);
        if (result < 0)
            goto exception;
        if (result) {
            returnValue = context->NewObject();
            if (JS_IsException(returnValue))
                goto exception1;
            flags = JS_PROP_C_W_E | JS_PROP_THROW;
            if (descriptor.flags & JS_PROP_GETSET) {
                if (JS_DefinePropertyValueC(context, returnValue, JS_ATOM_get, descriptor.getter, flags) < 0
                ||  JS_DefinePropertyValueC(context, returnValue, JS_ATOM_set, descriptor.setter, flags) < 0)
                    goto exception1;
            } else {
                if (JS_DefinePropertyValueC(context, returnValue, JS_ATOM_value, descriptor.value, flags) < 0
                ||  context->DefinePropertyValue(returnValue, JS_ATOM_writable,
                                           context->NewBool(descriptor.flags & JS_PROP_WRITABLE), flags) < 0)
                    goto exception1;
            }
            if (context->DefinePropertyValue(returnValue, JS_ATOM_enumerable,
                                       context->NewBool(descriptor.flags & JS_PROP_ENUMERABLE), flags) < 0
            ||  context->DefinePropertyValue(returnValue, JS_ATOM_configurable,
                                       context->NewBool(descriptor.flags & JS_PROP_CONFIGURABLE), flags) < 0)
                goto exception1;
            jsFreeDescriptor(context, &descriptor);
        }
    }
    context->FreeAtom(atom);
    context->FreeValue(object);
    return returnValue;

exception1:
    jsFreeDescriptor(context, &descriptor);
    context->FreeValue(returnValue);
exception:
    context->FreeAtom(atom);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue js_object_getOwnPropertyDescriptors(JSContext *context, JSValueConst thisValue,
                                                   int argumentCount, JSValueConst *argumentValues)
{
    //getOwnPropertyDescriptors(obj)
    JSValue object, r;
    JSObject *p;
    JSPropertyEnum *props;
    uint32_t length, i;

    r = JS_UNDEFINED;
    object = context->ToObject(argumentValues[0]);
    if (JS_IsException(object))
        return JS_EXCEPTION;

    p = JS_VALUE_GET_OBJ(object);
    if (JS_GetOwnPropertyNamesInternal(context, &props, &length, p,
                               JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK))
        goto exception;
    r = context->NewObject();
    if (JS_IsException(r))
        goto exception;
    for(i = 0; i < length; i++) {
        JSValue atomValue, descriptor;
        JSValueConst arguments[2];

        atomValue = context->AtomToValue(props[i].atom);
        if (JS_IsException(atomValue))
            goto exception;
        arguments[0] = object;
        arguments[1] = atomValue;
        descriptor = js_object_getOwnPropertyDescriptor(context, JS_UNDEFINED, 2, arguments, 0);
        context->FreeValue(atomValue);
        if (JS_IsException(descriptor))
            goto exception;
        if (!JS_IsUndefined(descriptor)) {
            if (context->DefinePropertyValue(r, props[i].atom, descriptor,
                                       JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                goto exception;
        }
    }
    context->FreePropertyEnum(props, length);
    context->FreeValue(object);
    return r;

exception:
    context->FreePropertyEnum(props, length);
    context->FreeValue(object);
    context->FreeValue(r);
    return JS_EXCEPTION;
}

JSValue JS_GetOwnPropertyNames2(JSContext *context, JSValueConst obj1,
                                       int flags, int kind)
{
    JSValue object, r, value, key, entryValue;
    JSObject *p;
    JSPropertyEnum *atoms;
    uint32_t length, i, j;

    r = JS_UNDEFINED;
    value = JS_UNDEFINED;
    object = context->ToObject(obj1);
    if (JS_IsException(object))
        return JS_EXCEPTION;
    p = JS_VALUE_GET_OBJ(object);
    if (JS_GetOwnPropertyNamesInternal(context, &atoms, &length, p, flags & ~JS_GPN_ENUM_ONLY))
        goto exception;
    r = context->NewArray();
    if (JS_IsException(r))
        goto exception;
    for(j = i = 0; i < length; i++) {
        JSAtom atom = atoms[i].atom;
        if (flags & JS_GPN_ENUM_ONLY) {
            JSPropertyDescriptor descriptor;
            int result;

            /* Check if property is still enumerable */
            result = JS_GetOwnPropertyInternal(context, &descriptor, p, atom);
            if (result < 0)
                goto exception;
            if (!result)
                continue;
            jsFreeDescriptor(context, &descriptor);
            if (!(descriptor.flags & JS_PROP_ENUMERABLE))
                continue;
        }
        switch(kind) {
        default:
        case JS_ITERATOR_KIND_KEY:
            value = context->AtomToValue(atom);
            if (JS_IsException(value))
                goto exception;
            break;
        case JS_ITERATOR_KIND_VALUE:
            value = context->GetProperty(object, atom);
            if (JS_IsException(value))
                goto exception;
            break;
        case JS_ITERATOR_KIND_KEY_AND_VALUE:
            value = context->NewArray();
            if (JS_IsException(value))
                goto exception;
            key = context->AtomToValue(atom);
            if (JS_IsException(key))
                goto exception1;
            if (JS_CreateDataPropertyUint32(context, value, 0, key, JS_PROP_THROW) < 0)
                goto exception1;
            entryValue = context->GetProperty(object, atom);
            if (JS_IsException(entryValue))
                goto exception1;
            if (JS_CreateDataPropertyUint32(context, value, 1, entryValue, JS_PROP_THROW) < 0)
                goto exception1;
            break;
        }
        if (JS_CreateDataPropertyUint32(context, r, j++, value, 0) < 0)
            goto exception;
    }
    goto done;

exception1:
    context->FreeValue(value);
exception:
    context->FreeValue(r);
    r = JS_EXCEPTION;
done:
    context->FreePropertyEnum(atoms, length);
    context->FreeValue(object);
    return r;
}

static JSValue js_object_getOwnPropertyNames(JSContext *context, JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues)
{
    return JS_GetOwnPropertyNames2(context, argumentValues[0],
                                   JS_GPN_STRING_MASK, JS_ITERATOR_KIND_KEY);
}

static JSValue js_object_getOwnPropertySymbols(JSContext *context, JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues)
{
    return JS_GetOwnPropertyNames2(context, argumentValues[0],
                                   JS_GPN_SYMBOL_MASK, JS_ITERATOR_KIND_KEY);
}

JSValue jsObjectKeys(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues, int kind)
{
    return JS_GetOwnPropertyNames2(context, argumentValues[0],
                                   JS_GPN_ENUM_ONLY | JS_GPN_STRING_MASK, kind);
}

JSValue js_object_isExtensible(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues, int reflect)
{
    JSValueConst object;
    int returnValue;

    object = argumentValues[0];
    if (object.tag() != JS_TAG_OBJECT) {
        if (reflect)
            return context->ThrowTypeErrorNotAnObject();
        else
            return JS_FALSE;
    }
    returnValue = context->IsExtensible(object);
    if (returnValue < 0)
        return JS_EXCEPTION;
    else
        return context->NewBool(returnValue);
}

JSValue js_object_preventExtensions(JSContext *context, JSValueConst thisValue,
                                           int argumentCount, JSValueConst *argumentValues, int reflect)
{
    JSValueConst object;
    int returnValue;

    object = argumentValues[0];
    if (object.tag() != JS_TAG_OBJECT) {
        if (reflect)
            return context->ThrowTypeErrorNotAnObject();
        else
            return context->DupValue(object);
    }
    returnValue = context->PreventExtensions(object);
    if (returnValue < 0)
        return JS_EXCEPTION;
    if (reflect) {
        return context->NewBool(returnValue);
    } else {
        if (!returnValue)
            return context->ThrowTypeError("proxy preventExtensions handler returned false");
        return context->DupValue(object);
    }
}

static JSValue js_object_hasOwnProperty(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    JSAtom atom;
    JSObject *p;
    BOOL returnValue;

    atom = context->ValueToAtom(argumentValues[0]); /* must be done first */
    if (unlikely(atom == JS_ATOM_NULL))
        return JS_EXCEPTION;
    object = context->ToObject(thisValue);
    if (JS_IsException(object)) {
        context->FreeAtom(atom);
        return object;
    }
    p = JS_VALUE_GET_OBJ(object);
    returnValue = JS_GetOwnPropertyInternal(context, NULL, p, atom);
    context->FreeAtom(atom);
    context->FreeValue(object);
    if (returnValue < 0)
        return JS_EXCEPTION;
    else
        return context->NewBool(returnValue);
}

static JSValue js_object_hasOwn(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    JSAtom atom;
    JSObject *p;
    BOOL returnValue;

    object = context->ToObject(argumentValues[0]);
    if (JS_IsException(object))
        return object;
    atom = context->ValueToAtom(argumentValues[1]);
    if (unlikely(atom == JS_ATOM_NULL)) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    p = JS_VALUE_GET_OBJ(object);
    returnValue = JS_GetOwnPropertyInternal(context, NULL, p, atom);
    context->FreeAtom(atom);
    context->FreeValue(object);
    if (returnValue < 0)
        return JS_EXCEPTION;
    else
        return context->NewBool(returnValue);
}

static JSValue js_object_valueOf(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    return context->ToObject(thisValue);
}

JSValue js_object_toString(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    JSValue object, tag;
    int is_array;
    JSAtom atom;
    JSObject *p;

    if (JS_IsNull(thisValue)) {
        tag = jsNewString8(context, CSTR("Null"));
    } else if (JS_IsUndefined(thisValue)) {
        tag = jsNewString8(context, CSTR("Undefined"));
    } else {
        object = context->ToObject(thisValue);
        if (JS_IsException(object))
            return object;
        is_array = context->IsArray(object);
        if (is_array < 0) {
            context->FreeValue(object);
            return JS_EXCEPTION;
        }
        if (is_array) {
            atom = JS_ATOM_Array;
        } else if (JS_IsFunction(context, object)) {
            atom = JS_ATOM_Function;
        } else {
            p = JS_VALUE_GET_OBJ(object);
            switch(p->class_id) {
            case JS_CLASS_STRING:
            case JS_CLASS_ARGUMENTS:
            case JS_CLASS_MAPPED_ARGUMENTS:
            case JS_CLASS_ERROR:
            case JS_CLASS_BOOLEAN:
            case JS_CLASS_NUMBER:
            case JS_CLASS_DATE:
            case JS_CLASS_REGEXP:
                atom = context->runtime->classArray[p->class_id].class_name;
                break;
            default:
                atom = JS_ATOM_Object;
                break;
            }
        }
        tag = context->GetProperty(object, JS_ATOM_Symbol_toStringTag);
        context->FreeValue(object);
        if (JS_IsException(tag))
            return JS_EXCEPTION;
        if (!JS_IsString(tag)) {
            context->FreeValue(tag);
            tag = context->AtomToString(atom);
        }
    }
    return JS_ConcatString3(context, CSTR("[object "), tag, CSTR("]"));
}

static JSValue js_object_toLocaleString(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    return context->Invoke(thisValue, JS_ATOM_toString, 0, NULL);
}

static JSValue jsObjectAssign(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    // Object.assign(obj, source1)
    JSValue object;
    int i;

    object = context->ToObject(argumentValues[0]);
    if (JS_IsException(object))
        goto exception;
    for (i = 1; i < argumentCount; i++) {
        if (JS_CopyDataProperties(context, object, argumentValues[i], JS_UNDEFINED, TRUE))
                goto exception;
    }
    return object;
exception:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue jsObjectSeal(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues, int freezeFlag)
{
    JSValueConst object = argumentValues[0];
    JSObject *p;
    JSPropertyEnum *props;
    uint32_t length, i;
    int flags, descriptorFlags, result;

    if (!JS_IsObject(object))
        return context->DupValue(object);

    result = context->PreventExtensions(object);
    if (result < 0)
        return JS_EXCEPTION;
    if (!result) {
        return context->ThrowTypeError("proxy preventExtensions handler returned false");
    }

    p = JS_VALUE_GET_OBJ(object);
    flags = JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK;
    if (JS_GetOwnPropertyNamesInternal(context, &props, &length, p, flags))
        return JS_EXCEPTION;

    for(i = 0; i < length; i++) {
        JSPropertyDescriptor descriptor;
        JSAtom property = props[i].atom;

        descriptorFlags = JS_PROP_THROW | JS_PROP_HAS_CONFIGURABLE;
        if (freezeFlag) {
            result = JS_GetOwnPropertyInternal(context, &descriptor, p, property);
            if (result < 0)
                goto exception;
            if (result) {
                if (descriptor.flags & JS_PROP_WRITABLE)
                    descriptorFlags |= JS_PROP_HAS_WRITABLE;
                jsFreeDescriptor(context, &descriptor);
            }
        }
        if (context->DefineProperty(object, property, JS_UNDEFINED,
                              JS_UNDEFINED, JS_UNDEFINED, descriptorFlags) < 0)
            goto exception;
    }
    context->FreePropertyEnum(props, length);
    return context->DupValue(object);

 exception:
    context->FreePropertyEnum(props, length);
    return JS_EXCEPTION;
}

static JSValue js_object_isSealed(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues, int isFrozen)
{
    JSValueConst object = argumentValues[0];
    JSObject *p;
    JSPropertyEnum *props;
    uint32_t length, i;
    int flags, result;
    JSValue returnValue;
    
    if (!JS_IsObject(object))
        return JS_TRUE;

    result = context->IsExtensible(object);
    if (result < 0)
        return JS_EXCEPTION;
    if (result)
        return JS_FALSE;

    p = JS_VALUE_GET_OBJ(object);
    flags = JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK;
    if (JS_GetOwnPropertyNamesInternal(context, &props, &length, p, flags))
        return JS_EXCEPTION;

    for(i = 0; i < length; i++) {
        JSPropertyDescriptor descriptor;
        JSAtom property = props[i].atom;

        result = JS_GetOwnPropertyInternal(context, &descriptor, p, property);
        if (result < 0) {
            returnValue = JS_EXCEPTION;
            goto done;
        }
        if (result) {
            jsFreeDescriptor(context, &descriptor);
            if ((descriptor.flags & JS_PROP_CONFIGURABLE)
            ||  (isFrozen && (descriptor.flags & JS_PROP_WRITABLE))) {
                returnValue = JS_FALSE;
                goto done;
            }
        }
    }
    returnValue = JS_TRUE;
done:
    context->FreePropertyEnum(props, length);
    return returnValue;
}

static JSValue js_object_fromEntries(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSValue object, iterator, nextMethod = JS_UNDEFINED;
    JSValueConst iterable;
    BOOL done;

    /*  RequireObjectCoercible() not necessary because it is tested in
        JS_GetIterator() by JS_GetProperty() */
    iterable = argumentValues[0];

    object = context->NewObject();
    if (JS_IsException(object))
        return object;

    iterator = context->GetIterator(iterable, FALSE);
    if (JS_IsException(iterator))
        goto fail;
    nextMethod = context->GetProperty(iterator, JS_ATOM_next);
    if (JS_IsException(nextMethod))
        goto fail;

    for(;;) {
        JSValue key, value, item;
        item = context->IteratorNext(iterator, nextMethod, &done);
        if (JS_IsException(item))
            goto fail;
        if (done)
            break;

        key = JS_UNDEFINED;
        value = JS_UNDEFINED;
        if (!JS_IsObject(item)) {
            context->ThrowTypeErrorNotAnObject();
            goto fail1;
        }
        key = context->GetPropertyUint32(item, 0);
        if (JS_IsException(key))
            goto fail1;
        value = context->GetPropertyUint32(item, 1);
        if (JS_IsException(value)) {
            context->FreeValue(key);
            goto fail1;
        }
        if (JS_DefinePropertyValueValue(context, object, key, value,
                                        JS_PROP_C_W_E | JS_PROP_THROW) < 0) {
        fail1:
            context->FreeValue(item);
            goto fail;
        }
        context->FreeValue(item);
    }
    context->FreeValue(nextMethod);
    context->FreeValue(iterator);
    return object;
 fail:
    if (JS_IsObject(iterator)) {
        /* close the iterator object, preserving pending exception */
        context->IteratorClose(iterator, TRUE);
    }
    context->FreeValue(nextMethod);
    context->FreeValue(iterator);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue jsObjectIs(JSContext *context, JSValueConst thisValue,
                            int argumentCount, JSValueConst *argumentValues)
{
    return context->NewBool(jsSameValue(context, argumentValues[0], argumentValues[1]));
}

JSValue JS_SpeciesConstructor(JSContext *context, JSValueConst object,
                                     JSValueConst defaultConstructor)
{
    JSValue constructor, species;

    if (!JS_IsObject(object))
        return context->ThrowTypeErrorNotAnObject();
    constructor = context->GetProperty(object, JS_ATOM_constructor);
    if (JS_IsException(constructor))
        return constructor;
    if (JS_IsUndefined(constructor))
        return context->DupValue(defaultConstructor);
    if (!JS_IsObject(constructor)) {
        context->FreeValue(constructor);
        return context->ThrowTypeErrorNotAnObject();
    }
    species = context->GetProperty(constructor, JS_ATOM_Symbol_species);
    context->FreeValue(constructor);
    if (JS_IsException(species))
        return species;
    if (JS_IsUndefined(species) || JS_IsNull(species))
        return context->DupValue(defaultConstructor);
    if (!JS_IsConstructor(context, species)) {
        context->ThrowTypeErrorNotAConstructor(species);
        context->FreeValue(species);
        return JS_EXCEPTION;
    }
    return species;
}

static JSValue jsObjectGetPrototype__(JSContext *context, JSValueConst thisValue)
{
    JSValue value, returnValue;

    value = context->ToObject(thisValue);
    if (JS_IsException(value))
        return value;
    returnValue = context->GetPrototype(value);
    context->FreeValue(value);
    return returnValue;
}

static JSValue jsObjectSetPrototype__(JSContext *context, JSValueConst thisValue,
                                       JSValueConst prototype)
{
    if (JS_IsUndefined(thisValue) || JS_IsNull(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    if (!JS_IsObject(prototype) && !JS_IsNull(prototype))
        return JS_UNDEFINED;
    if (JS_SetPrototypeInternal(context, thisValue, prototype, TRUE) < 0)
        return JS_EXCEPTION;
    else
        return JS_UNDEFINED;
}

static JSValue js_object_isPrototypeOf(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSValue object, v1;
    JSValueConst v;
    int result;

    v = argumentValues[0];
    if (!JS_IsObject(v))
        return JS_FALSE;
    object = context->ToObject(thisValue);
    if (JS_IsException(object))
        return JS_EXCEPTION;
    v1 = context->DupValue(v);
    for(;;) {
        v1 = JS_GetPrototypeFree(context, v1);
        if (JS_IsException(v1))
            goto exception;
        if (JS_IsNull(v1)) {
            result = FALSE;
            break;
        }
        if (JS_VALUE_GET_OBJ(object) == JS_VALUE_GET_OBJ(v1)) {
            result = TRUE;
            break;
        }
        /* avoid infinite loop (possible with proxies) */
        if (jsPollInterrupts(context))
            goto exception;
    }
    context->FreeValue(v1);
    context->FreeValue(object);
    return context->NewBool(result);

exception:
    context->FreeValue(v1);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue js_object_propertyIsEnumerable(JSContext *context, JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues)
{
    JSValue object = JS_UNDEFINED, result = JS_EXCEPTION;
    JSAtom property;
    JSPropertyDescriptor descriptor;
    int hasProperty;

    property = context->ValueToAtom(argumentValues[0]);
    if (unlikely(property == JS_ATOM_NULL))
        goto exception;
    object = context->ToObject(thisValue);
    if (JS_IsException(object))
        goto exception;

    hasProperty = JS_GetOwnPropertyInternal(context, &descriptor, JS_VALUE_GET_OBJ(object), property);
    if (hasProperty < 0)
        goto exception;
    if (hasProperty) {
        result = context->NewBool(descriptor.flags & JS_PROP_ENUMERABLE);
        jsFreeDescriptor(context, &descriptor);
    } else {
        result = JS_FALSE;
    }

exception:
    context->FreeAtom(property);
    context->FreeValue(object);
    return result;
}

static JSValue js_object___lookupGetter__(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues, int setter)
{
    JSValue object, result = JS_EXCEPTION;
    JSAtom property = JS_ATOM_NULL;
    JSPropertyDescriptor descriptor;
    int hasProperty;

    object = context->ToObject(thisValue);
    if (JS_IsException(object))
        goto exception;
    property = context->ValueToAtom(argumentValues[0]);
    if (unlikely(property == JS_ATOM_NULL))
        goto exception;

    for (;;) {
        hasProperty = JS_GetOwnPropertyInternal(context, &descriptor, JS_VALUE_GET_OBJ(object), property);
        if (hasProperty < 0)
            goto exception;
        if (hasProperty) {
            if (descriptor.flags & JS_PROP_GETSET)
                result = context->DupValue(setter ? descriptor.setter : descriptor.getter);
            else
                result = JS_UNDEFINED;
            jsFreeDescriptor(context, &descriptor);
            break;
        }
        object = JS_GetPrototypeFree(context, object);
        if (JS_IsException(object))
            goto exception;
        if (JS_IsNull(object)) {
            result = JS_UNDEFINED;
            break;
        }
        /* avoid infinite loop (possible with proxies) */
        if (jsPollInterrupts(context))
            goto exception;
    }

exception:
    context->FreeAtom(property);
    context->FreeValue(object);
    return result;
}

const JSCFunctionListEntry jsObjectFunctions[] = {
    JS_CFUNC_DEF("create", 2, jsObjectCreate ),
    JS_CFUNC_MAGIC_DEF("getPrototypeOf", 1, js_object_getPrototypeOf, 0 ),
    JS_CFUNC_DEF("setPrototypeOf", 2, js_object_setPrototypeOf ),
    JS_CFUNC_MAGIC_DEF("defineProperty", 3, js_object_defineProperty, 0 ),
    JS_CFUNC_DEF("defineProperties", 2, js_object_defineProperties ),
    JS_CFUNC_DEF("getOwnPropertyNames", 1, js_object_getOwnPropertyNames ),
    JS_CFUNC_DEF("getOwnPropertySymbols", 1, js_object_getOwnPropertySymbols ),
    JS_CFUNC_MAGIC_DEF("groupBy", 2, js_object_groupBy, 0 ),
    JS_CFUNC_MAGIC_DEF("keys", 1, jsObjectKeys, JS_ITERATOR_KIND_KEY ),
    JS_CFUNC_MAGIC_DEF("values", 1, jsObjectKeys, JS_ITERATOR_KIND_VALUE ),
    JS_CFUNC_MAGIC_DEF("entries", 1, jsObjectKeys, JS_ITERATOR_KIND_KEY_AND_VALUE ),
    JS_CFUNC_MAGIC_DEF("isExtensible", 1, js_object_isExtensible, 0 ),
    JS_CFUNC_MAGIC_DEF("preventExtensions", 1, js_object_preventExtensions, 0 ),
    JS_CFUNC_MAGIC_DEF("getOwnPropertyDescriptor", 2, js_object_getOwnPropertyDescriptor, 0 ),
    JS_CFUNC_DEF("getOwnPropertyDescriptors", 1, js_object_getOwnPropertyDescriptors ),
    JS_CFUNC_DEF("is", 2, jsObjectIs ),
    JS_CFUNC_DEF("assign", 2, jsObjectAssign ),
    JS_CFUNC_MAGIC_DEF("seal", 1, jsObjectSeal, 0 ),
    JS_CFUNC_MAGIC_DEF("freeze", 1, jsObjectSeal, 1 ),
    JS_CFUNC_MAGIC_DEF("isSealed", 1, js_object_isSealed, 0 ),
    JS_CFUNC_MAGIC_DEF("isFrozen", 1, js_object_isSealed, 1 ),
    JS_CFUNC_DEF("fromEntries", 1, js_object_fromEntries ),
    JS_CFUNC_DEF("hasOwn", 2, js_object_hasOwn ),
};

const JSCFunctionListEntry jsObjectPrototypeFunctions[] = {
    JS_CFUNC_DEF("toString", 0, js_object_toString ),
    JS_CFUNC_DEF("toLocaleString", 0, js_object_toLocaleString ),
    JS_CFUNC_DEF("valueOf", 0, js_object_valueOf ),
    JS_CFUNC_DEF("hasOwnProperty", 1, js_object_hasOwnProperty ),
    JS_CFUNC_DEF("isPrototypeOf", 1, js_object_isPrototypeOf ),
    JS_CFUNC_DEF("propertyIsEnumerable", 1, js_object_propertyIsEnumerable ),
    JS_CGETSET_DEF("__proto__", jsObjectGetPrototype__, jsObjectSetPrototype__ ),
    JS_CFUNC_MAGIC_DEF("__defineGetter__", 2, js_object___defineGetter__, 0 ),
    JS_CFUNC_MAGIC_DEF("__defineSetter__", 2, js_object___defineGetter__, 1 ),
    JS_CFUNC_MAGIC_DEF("__lookupGetter__", 1, js_object___lookupGetter__, 0 ),
    JS_CFUNC_MAGIC_DEF("__lookupSetter__", 1, js_object___lookupGetter__, 1 ),
};
