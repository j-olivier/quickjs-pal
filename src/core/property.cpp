/*
 * QuickJS Javascript Engine
 *
 * prototypes and properties
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

void JS_SetImmutablePrototype(JSContext *context, JSValueConst object)
{
    JSObject *p;
    if (object.tag() != JS_TAG_OBJECT)
        return;
    p = JS_VALUE_GET_OBJ(object);
    p->hasImmutablePrototype = TRUE;
}

/* Return -1 (exception) or TRUE/FALSE. 'throw_flag' = FALSE indicates
   that it is called from Reflect.setPrototypeOf(). */
int JS_SetPrototypeInternal(JSContext *context, JSValueConst object,
                                   JSValueConst prototypeValue,
                                   BOOL throwFlag)
{
    JSObject *prototype, *p, *p1;
    JSShape *shape;

    if (throwFlag) {
        if (object.tag() == JS_TAG_NULL ||
            object.tag() == JS_TAG_UNDEFINED)
            goto notObject;
    } else {
        if (object.tag() != JS_TAG_OBJECT)
            goto notObject;
    }
    p = JS_VALUE_GET_OBJ(object);
    if (prototypeValue.tag() != JS_TAG_OBJECT) {
        if (prototypeValue.tag() != JS_TAG_NULL) {
        notObject:
            context->ThrowTypeErrorNotAnObject();
            return -1;
        }
        prototype = NULL;
    } else {
        prototype = JS_VALUE_GET_OBJ(prototypeValue);
    }

    if (throwFlag && object.tag() != JS_TAG_OBJECT)
        return TRUE;

    if (unlikely(p->isExotic)) {
        const JSClassExoticMethods *em = context->runtime->classArray[p->class_id].exotic;
        int returnValue;
        if (em && em->setPrototype) {
            returnValue = em->setPrototype(context, object, prototypeValue);
            if (returnValue == 0 && throwFlag) {
                context->ThrowTypeError("proxy: bad prototype");
                return -1;
            } else {
                return returnValue;
            }
        }
    }

    shape = p->shape;
    if (shape->prototype == prototype)
        return TRUE;
    if (unlikely(p->hasImmutablePrototype)) {
        if (throwFlag) {
            context->ThrowTypeError("prototype is immutable");
            return -1;
        } else {
            return FALSE;
        }
    }
    if (unlikely(!p->extensible)) {
        if (throwFlag) {
            context->ThrowTypeError("object is not extensible");
            return -1;
        } else {
            return FALSE;
        }
    }
    if (prototype) {
        /* check if there is a cycle */
        p1 = prototype;
        do {
            if (p1 == p) {
                if (throwFlag) {
                    context->ThrowTypeError("circular prototype chain");
                    return -1;
                } else {
                    return FALSE;
                }
            }
            /* Note: for Proxy objects, proto is NULL */
            p1 = p1->shape->prototype;
        } while (p1 != NULL);
        context->DupValue(prototypeValue);
    }

    if (jsShapePrepareUpdate(context, p, NULL)) {
        if (prototype)
            context->FreeValue(JS_MKPTR(JS_TAG_OBJECT, prototype));
        return -1;
    }
    shape = p->shape;
    if (shape->prototype)
        context->FreeValue(JS_MKPTR(JS_TAG_OBJECT, shape->prototype));
    shape->prototype = prototype;
    p->isStdArrayPrototype = FALSE; 
    return TRUE;
}

/* return -1 (exception) or TRUE/FALSE */
int JSContext::SetPrototype(JSValueConst object, JSValueConst prototypeValue)
{
    JSContext *context = this;
    return JS_SetPrototypeInternal(context, object, prototypeValue, TRUE);
}

/* Only works for primitive types, otherwise return JS_NULL. */
static JSValueConst JS_GetPrototypePrimitive(JSContext *context, JSValueConst value)
{
    switch(value.normTag()) {
    case JS_TAG_SHORT_BIG_INT:
    case JS_TAG_BIG_INT:
        value = context->classPrototype[JS_CLASS_BIG_INT];
        break;
    case JS_TAG_INT:
    case JS_TAG_FLOAT64:
        value = context->classPrototype[JS_CLASS_NUMBER];
        break;
    case JS_TAG_BOOL:
        value = context->classPrototype[JS_CLASS_BOOLEAN];
        break;
    case JS_TAG_STRING:
    case JS_TAG_STRING_ROPE:
        value = context->classPrototype[JS_CLASS_STRING];
        break;
    case JS_TAG_SYMBOL:
        value = context->classPrototype[JS_CLASS_SYMBOL];
        break;
    case JS_TAG_OBJECT:
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED:
    default:
        value = JS_NULL;
        break;
    }
    return value;
}

/* Return an Object, JS_NULL or JS_EXCEPTION in case of exotic object. */
JSValue JSContext::GetPrototype(JSValueConst object)
{
    JSContext *context = this;
    JSValue value;
    if (object.tag() == JS_TAG_OBJECT) {
        JSObject *p;
        p = JS_VALUE_GET_OBJ(object);
        if (unlikely(p->isExotic)) {
            const JSClassExoticMethods *em = context->runtime->classArray[p->class_id].exotic;
            if (em && em->getPrototype) {
                return em->getPrototype(context, object);
            }
        }
        p = p->shape->prototype;
        if (!p)
            value = JS_NULL;
        else
            value = context->DupValue(JS_MKPTR(JS_TAG_OBJECT, p));
    } else {
        value = context->DupValue(JS_GetPrototypePrimitive(context, object));
    }
    return value;
}

JSValue JS_GetPrototypeFree(JSContext *context, JSValue object)
{
    JSValue obj1;
    obj1 = context->GetPrototype(object);
    context->FreeValue(object);
    return obj1;
}

/* return TRUE, FALSE or (-1) in case of exception */
int JSContext::OrdinaryIsInstanceOf(JSValueConst value, JSValueConst object)
{
    JSContext *context = this;
    JSValue objectPrototype;
    JSObject *prototype;
    const JSObject *p, *proto1;
    BOOL returnValue;

    if (!JS_IsFunction(context, object))
        return FALSE;
    p = JS_VALUE_GET_OBJ(object);
    if (p->class_id == JS_CLASS_BOUND_FUNCTION) {
        JSBoundFunction *s = p->u.boundFunction;
        if (context->runtime->CheckStackOverflow(0)) {
            context->ThrowStackOverflow();
            return -1;
        }
        return context->IsInstanceOf(value, s->functionObject);
    }

    /* Only explicitly boxed values are instances of constructors */
    if (value.tag() != JS_TAG_OBJECT)
        return FALSE;
    objectPrototype = context->GetProperty(object, JS_ATOM_prototype);
    if (objectPrototype.tag() != JS_TAG_OBJECT) {
        if (!JS_IsException(objectPrototype))
            context->ThrowTypeError("operand 'prototype' property is not an object");
        returnValue = -1;
        goto done;
    }
    prototype = JS_VALUE_GET_OBJ(objectPrototype);
    p = JS_VALUE_GET_OBJ(value);
    for(;;) {
        proto1 = p->shape->prototype;
        if (!proto1) {
            /* slow case if exotic object in the prototype chain */
            if (unlikely(p->isExotic && !p->fastArray)) {
                JSValue obj1;
                obj1 = context->DupValue(JS_MKPTR(JS_TAG_OBJECT, (JSObject *)p));
                for(;;) {
                    obj1 = JS_GetPrototypeFree(context, obj1);
                    if (JS_IsException(obj1)) {
                        returnValue = -1;
                        break;
                    }
                    if (JS_IsNull(obj1)) {
                        returnValue = FALSE;
                        break;
                    }
                    if (prototype == JS_VALUE_GET_OBJ(obj1)) {
                        context->FreeValue(obj1);
                        returnValue = TRUE;
                        break;
                    }
                    /* must check for timeout to avoid infinite loop */
                    if (jsPollInterrupts(context)) {
                        context->FreeValue(obj1);
                        returnValue = -1;
                        break;
                    }
                }
            } else {
                returnValue = FALSE;
            }
            break;
        }
        p = proto1;
        if (prototype == p) {
            returnValue = TRUE;
            break;
        }
    }
done:
    context->FreeValue(objectPrototype);
    return returnValue;
}

/* return TRUE, FALSE or (-1) in case of exception */
int JSContext::IsInstanceOf(JSValueConst value, JSValueConst object)
{
    JSContext *context = this;
    JSValue method;

    if (!JS_IsObject(object))
        goto fail;
    method = context->GetProperty(object, JS_ATOM_Symbol_hasInstance);
    if (JS_IsException(method))
        return -1;
    if (JS_IsObject(method) && JS_VALUE_GET_OBJ(method)->class_id == JS_CLASS_C_FUNCTION &&
        JS_VALUE_GET_OBJ(method)->u.cfunc.cFunction.generic == js_function_hasInstance) {
        /* the intrinsic Function.prototype[@@hasInstance]: skip the call */
        context->FreeValue(method);
        goto legacy;
    }
    if (!JS_IsNull(method) && !JS_IsUndefined(method)) {
        JSValue returnValue;
        returnValue = JS_CallFree(context, method, object, 1, &value);
        return JS_ToBoolFree(context, returnValue);
    }

    /* legacy case */
 legacy:
    if (!JS_IsFunction(context, object)) {
    fail:
        context->ThrowTypeError("invalid 'instanceof' right operand");
        return -1;
    }
    return context->OrdinaryIsInstanceOf(value, object);
}

/* return the value associated to the autoinit property or an exception */
typedef JSValue JSAutoInitFunc(JSContext *context, JSObject *p, JSAtom atom, void *opaque);

static JSAutoInitFunc *jsAutoinitFunctionTable[] = {
    jsInstantiatePrototype, /* JSAutoInitIDEnum::JS_AUTOINIT_ID_PROTOTYPE */
    jsModuleNanosecondsAutoinit, /* JSAutoInitIDEnum::JS_AUTOINIT_ID_MODULE_NS */
    JS_InstantiateFunctionListItem2, /* JSAutoInitIDEnum::JS_AUTOINIT_ID_PROP */
};

/* warning: 'prs' is reallocated after it */
static int JS_AutoInitProperty(JSContext *context, JSObject *p, JSAtom property,
                               JSProperty *propertySlot, JSShapeProperty *shapeProperty)
{
    JSValue value;
    JSContext *realm;
    JSAutoInitFunc *func;
    JSAutoInitIDEnum id;
    
    if (jsShapePrepareUpdate(context, p, &shapeProperty))
        return -1;

    realm = jsAutoinitGetRealm(propertySlot);
    id = jsAutoinitGetId(propertySlot);
    func = jsAutoinitFunctionTable[(int)id];
    /* 'func' shall not modify the object properties 'pr' */
    value = func(realm, p, property, propertySlot->u.initialize->opaque);
    if (JS_IsException(value))
        return -1;
    if (id == JSAutoInitIDEnum::JS_AUTOINIT_ID_MODULE_NS &&
        value.tag() == JS_TAG_STRING) {
        /* WARNING: a varref is returned as a string  ! */
        context->runtime->AutoinitFree(propertySlot);
        shapeProperty->flags &= ~JS_PROP_TMASK;
        shapeProperty->flags |= JS_PROP_VARREF;
        propertySlot->u.variableReference = (JSVarRef *)value.asPointer();
        jsRegisterCode(propertySlot->u.variableReference)->ref_count++;
    } else if (p->class_id == JS_CLASS_GLOBAL_OBJECT) {
        JSVarRef *variableReference;
        /* in the global object we use references */
        variableReference = jsCreateVariableReference(context, FALSE);
        if (!variableReference) {
            context->FreeValue(value);
            return -1;
        }
        context->runtime->AutoinitFree(propertySlot);
        shapeProperty->flags &= ~JS_PROP_TMASK;
        shapeProperty->flags |= JS_PROP_VARREF;
        propertySlot->u.variableReference = variableReference;
        variableReference->value = value; 
        variableReference->is_const = !(shapeProperty->flags & JS_PROP_WRITABLE);
    } else {
        context->runtime->AutoinitFree(propertySlot);
        shapeProperty->flags &= ~JS_PROP_TMASK;
        propertySlot->u.value = JS_UNDEFINED;
        propertySlot->u.value = value;
    }
    return 0;
}

JSValue JSContext::GetPropertyInternal(JSValueConst object, JSAtom property, JSValueConst this_obj, BOOL throwReferenceError)
{
    JSContext *context = this;
    JSObject *p;
    JSProperty *propertySlot;
    JSShapeProperty *shapeProperty;
    uint32_t tag;

    tag = object.tag();
    if (unlikely(tag != JS_TAG_OBJECT)) {
        switch((int)(tag)) {
        case JS_TAG_NULL:
            return context->ThrowTypeErrorAtom("cannot read property '%s' of null", property);
        case JS_TAG_UNDEFINED:
            return context->ThrowTypeErrorAtom("cannot read property '%s' of undefined", property);
        case JS_TAG_EXCEPTION:
            return JS_EXCEPTION;
        case JS_TAG_STRING:
            {
                JSString *p1 = JS_VALUE_GET_STRING(object);
                if (__JS_AtomIsTaggedInt(property)) {
                    uint32_t index;
                    index = __JS_AtomToUInt32(property);
                    if (index < p1->length) {
                        return jsNewStringChar(context, stringGet(p1, index));
                    }
                } else if (property == JS_ATOM_length) {
                    return context->NewInt32(p1->length);
                }
            }
            break;
        case JS_TAG_STRING_ROPE:
            {
                JSStringRope *p1 = JS_VALUE_GET_STRING_ROPE(object);
                if (__JS_AtomIsTaggedInt(property)) {
                    uint32_t index;
                    index = __JS_AtomToUInt32(property);
                    if (index < p1->length) {
                        return jsNewStringChar(context, stringRopeGet(object, index));
                    }
                } else if (property == JS_ATOM_length) {
                    return context->NewInt32(p1->length);
                }
            }
            break;
        default:
            break;
        }
        /* cannot raise an exception */
        p = JS_VALUE_GET_OBJ(JS_GetPrototypePrimitive(context, object));
        if (!p)
            return JS_UNDEFINED;
    } else {
        p = JS_VALUE_GET_OBJ(object);
    }

    for(;;) {
        shapeProperty = findOwnProperty(&propertySlot, p, property);
        if (shapeProperty) {
            /* found */
            if (unlikely(shapeProperty->flags & JS_PROP_TMASK)) {
                if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_GETSET) {
                    if (unlikely(!propertySlot->u.getset->getter)) {
                        return JS_UNDEFINED;
                    } else {
                        JSValue func = JS_MKPTR(JS_TAG_OBJECT, propertySlot->u.getset->getter);
                        /* Note: the field could be removed in the getter */
                        func = context->DupValue(func);
                        return JS_CallFree(context, func, this_obj, 0, NULL);
                    }
                } else if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF) {
                    JSValue value = *propertySlot->u.variableReference->pvalue;
                    if (unlikely(JS_IsUninitialized(value)))
                        return context->ThrowReferenceErrorUninitialized(shapeProperty->atom);
                    return context->DupValue(value);
                } else if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT) {
                    /* Instantiate property and retry */
                    if (JS_AutoInitProperty(context, p, property, propertySlot, shapeProperty))
                        return JS_EXCEPTION;
                    continue;
                }
            } else {
                return context->DupValue(propertySlot->u.value);
            }
        }
        if (unlikely(p->isExotic)) {
            /* exotic behaviors */
            if (p->fastArray) {
                if (__JS_AtomIsTaggedInt(property)) {
                    uint32_t index = __JS_AtomToUInt32(property);
                    if (index < p->u.array.count) {
                        /* we avoid duplicating the code */
                        return context->GetPropertyUint32(JS_MKPTR(JS_TAG_OBJECT, p), index);
                    } else if (p->class_id >= JS_CLASS_UINT8C_ARRAY &&
                               p->class_id <= JS_CLASS_FLOAT64_ARRAY) {
                        return JS_UNDEFINED;
                    }
                } else if (p->class_id >= JS_CLASS_UINT8C_ARRAY &&
                           p->class_id <= JS_CLASS_FLOAT64_ARRAY) {
                    int returnValue;
                    returnValue = JS_AtomIsNumericIndex(context, property);
                    if (returnValue != 0) {
                        if (returnValue < 0)
                            return JS_EXCEPTION;
                        return JS_UNDEFINED;
                    }
                }
            } else {
                const JSClassExoticMethods *em = context->runtime->classArray[p->class_id].exotic;
                if (em) {
                    if (em->get_property) {
                        JSValue obj1, retval;
                        /* XXX: should pass throw_ref_error */
                        /* Note: if 'p' is a prototype, it can be
                           freed in the called function */
                        obj1 = context->DupValue(JS_MKPTR(JS_TAG_OBJECT, p));
                        retval = em->get_property(context, obj1, property, this_obj);
                        context->FreeValue(obj1);
                        return retval;
                    }
                    if (em->getOwnProperty) {
                        JSPropertyDescriptor descriptor;
                        int returnValue;
                        JSValue obj1;

                        /* Note: if 'p' is a prototype, it can be
                           freed in the called function */
                        obj1 = context->DupValue(JS_MKPTR(JS_TAG_OBJECT, p));
                        returnValue = em->getOwnProperty(context, &descriptor, obj1, property);
                        context->FreeValue(obj1);
                        if (returnValue < 0)
                            return JS_EXCEPTION;
                        if (returnValue) {
                            if (descriptor.flags & JS_PROP_GETSET) {
                                context->FreeValue(descriptor.setter);
                                return JS_CallFree(context, descriptor.getter, this_obj, 0, NULL);
                            } else {
                                return descriptor.value;
                            }
                        }
                    }
                }
            }
        }
        p = p->shape->prototype;
        if (!p)
            break;
    }
    if (unlikely(throwReferenceError)) {
        return context->ThrowReferenceErrorNotDefined(property);
    } else {
        return JS_UNDEFINED;
    }
}

JSValue JSContext::ThrowTypeErrorPrivateNotFound(JSAtom atom)
{
    JSContext *context = this;
    return context->ThrowTypeErrorAtom("private class field '%s' does not exist",
                                 atom);
}

/* Per the nonextensible-applies-to-private proposal, private fields cannot
   be added to non-extensible objects. Note that a Proxy's JSObject stays
   extensible (its trap reflects the target), so private fields can still be
   stamped onto Proxies. */
static int JS_DefinePrivateField(JSContext *context, JSValueConst object,
                                 JSValueConst name, JSValue value)
{
    JSObject *p;
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;
    JSAtom property;

    if (unlikely(object.tag() != JS_TAG_OBJECT)) {
        context->ThrowTypeErrorNotAnObject();
        goto fail;
    }
    /* safety check */
    if (unlikely(name.tag() != JS_TAG_SYMBOL)) {
        context->ThrowTypeErrorNotASymbol();
        goto fail;
    }
    property = jsSymbolToAtom(context, name);
    p = JS_VALUE_GET_OBJ(object);
    if (unlikely(!p->extensible)) {
        context->ThrowTypeError("object is not extensible");
        goto fail;
    }
    shapeProperty = findOwnProperty(&propertySlot, p, property);
    if (shapeProperty) {
        context->ThrowTypeErrorAtom("private class field '%s' already exists",
                              property);
        goto fail;
    }
    propertySlot = addProperty(context, p, property, JS_PROP_C_W_E);
    if (unlikely(!propertySlot)) {
    fail:
        context->FreeValue(value);
        return -1;
    }
    propertySlot->u.value = value;
    return 0;
}

static JSValue JS_GetPrivateField(JSContext *context, JSValueConst object,
                                  JSValueConst name)
{
    JSObject *p;
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;
    JSAtom property;

    if (unlikely(object.tag() != JS_TAG_OBJECT))
        return context->ThrowTypeErrorNotAnObject();
    /* safety check */
    if (unlikely(name.tag() != JS_TAG_SYMBOL))
        return context->ThrowTypeErrorNotASymbol();
    property = jsSymbolToAtom(context, name);
    p = JS_VALUE_GET_OBJ(object);
    shapeProperty = findOwnProperty(&propertySlot, p, property);
    if (!shapeProperty) {
        context->ThrowTypeErrorPrivateNotFound(property);
        return JS_EXCEPTION;
    }
    return context->DupValue(propertySlot->u.value);
}

static int JS_SetPrivateField(JSContext *context, JSValueConst object,
                              JSValueConst name, JSValue value)
{
    JSObject *p;
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;
    JSAtom property;

    if (unlikely(object.tag() != JS_TAG_OBJECT)) {
        context->ThrowTypeErrorNotAnObject();
        goto fail;
    }
    /* safety check */
    if (unlikely(name.tag() != JS_TAG_SYMBOL)) {
        context->ThrowTypeErrorNotASymbol();
        goto fail;
    }
    property = jsSymbolToAtom(context, name);
    p = JS_VALUE_GET_OBJ(object);
    shapeProperty = findOwnProperty(&propertySlot, p, property);
    if (!shapeProperty) {
        context->ThrowTypeErrorPrivateNotFound(property);
    fail:
        context->FreeValue(value);
        return -1;
    }
    set_value(context, &propertySlot->u.value, value);
    return 0;
}

/* add a private brand field to 'home_obj' if not already present and
   if obj is != null add a private brand to it */
static int JS_AddBrand(JSContext *context, JSValueConst object, JSValueConst homeObject)
{
    JSObject *p, *p1;
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;
    JSValue brand;
    JSAtom brandAtom;

    if (unlikely(homeObject.tag() != JS_TAG_OBJECT)) {
        context->ThrowTypeErrorNotAnObject();
        return -1;
    }
    p = JS_VALUE_GET_OBJ(homeObject);
    shapeProperty = findOwnProperty(&propertySlot, p, JS_ATOM_Private_brand);
    if (!shapeProperty) {
        /* if the brand is not present, add it */
        brand = JS_NewSymbolFromAtom(context, JS_ATOM_brand, JS_ATOM_TYPE_PRIVATE);
        if (JS_IsException(brand))
            return -1;
        propertySlot = addProperty(context, p, JS_ATOM_Private_brand, JS_PROP_C_W_E);
        if (!propertySlot) {
            context->FreeValue(brand);
            return -1;
        }
        propertySlot->u.value = context->DupValue(brand);
    } else {
        brand = context->DupValue(propertySlot->u.value);
    }
    brandAtom = jsSymbolToAtom(context, brand);

    if (JS_IsObject(object)) {
        p1 = JS_VALUE_GET_OBJ(object);
        if (unlikely(!p1->extensible)) {
            context->FreeAtom(brandAtom);
            context->ThrowTypeError("object is not extensible");
            return -1;
        }
        shapeProperty = findOwnProperty(&propertySlot, p1, brandAtom);
        if (unlikely(shapeProperty)) {
            context->FreeAtom(brandAtom);
            context->ThrowTypeError("private method is already present");
            return -1;
        }
        propertySlot = addProperty(context, p1, brandAtom, JS_PROP_C_W_E);
        context->FreeAtom(brandAtom);
        if (!propertySlot)
            return -1;
        propertySlot->u.value = JS_UNDEFINED;
    } else {
        context->FreeAtom(brandAtom);
    }
    return 0;
}

/* return a boolean telling if the brand of the home object of 'func'
   is present on 'obj' or -1 in case of exception */
static int JS_CheckBrand(JSContext *context, JSValueConst object, JSValueConst func)
{
    JSObject *p, *p1, *homeObject;
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;
    JSValueConst brand;

    /* get the home object of 'func' */
    if (unlikely(func.tag() != JS_TAG_OBJECT))
        goto notObject;
    p1 = JS_VALUE_GET_OBJ(func);
    if (!jsClassHasBytecode(p1->class_id))
        goto notObject;
    homeObject = p1->u.func.home_object;
    if (!homeObject)
        goto notObject;
    shapeProperty = findOwnProperty(&propertySlot, homeObject, JS_ATOM_Private_brand);
    if (!shapeProperty) {
        context->ThrowTypeError("expecting <brand> private field");
        return -1;
    }
    brand = propertySlot->u.value;
    /* safety check */
    if (unlikely(brand.tag() != JS_TAG_SYMBOL))
        goto notObject;

    /* get the brand array of 'obj' */
    if (unlikely(object.tag() != JS_TAG_OBJECT)) {
    notObject:
        context->ThrowTypeErrorNotAnObject();
        return -1;
    }
    p = JS_VALUE_GET_OBJ(object);
    shapeProperty = findOwnProperty(&propertySlot, p, jsSymbolToAtom(context, brand));
    return (shapeProperty != NULL);
}

uint32_t jsStringObjectGetLength(JSContext *context,
                                         JSValueConst object)
{
    JSObject *p;
    uint32_t length = 0;

    /* This is a class exotic method: obj class_id is JS_CLASS_STRING */
    p = JS_VALUE_GET_OBJ(object);
    if (p->u.objectData.tag() == JS_TAG_STRING) {
        JSString *p1 = JS_VALUE_GET_STRING(p->u.objectData);
        length = p1->length;
    }
    return length;
}

static int numberKeysCompare(const void *p1, const void *p2, void *opaque)
{
    JSContext *context = (JSContext *)opaque;
    JSAtom atom1 = ((const JSPropertyEnum *)p1)->atom;
    JSAtom atom2 = ((const JSPropertyEnum *)p2)->atom;
    uint32_t v1, v2;
    BOOL atom1IsInteger, atom2IsInteger;

    atom1IsInteger = JS_AtomIsArrayIndex(context, &v1, atom1);
    atom2IsInteger = JS_AtomIsArrayIndex(context, &v2, atom2);
    assert(atom1IsInteger && atom2IsInteger);
    if (v1 < v2)
        return -1;
    else if (v1 == v2)
        return 0;
    else
        return 1;
}

void JSContext::FreePropertyEnum(JSPropertyEnum *tab, uint32_t length)
{
    JSContext *context = this;
    uint32_t i;
    if (tab) {
        for(i = 0; i < length; i++)
            context->FreeAtom(tab[i].atom);
        context->Free(tab);
    }
}

/* return < 0 in case if exception, 0 if OK. ptab and its atoms must
   be freed by the user. */
int __exception JS_GetOwnPropertyNamesInternal(JSContext *context,
                                                      JSPropertyEnum **ptab,
                                                      uint32_t *plen,
                                                      JSObject *p, int flags)
{
    int i, j;
    JSShape *shape;
    JSShapeProperty *shapeProperty;
    JSPropertyEnum *tableAtom, *tableExotic;
    JSAtom atom;
    uint32_t numberKeysCount, stringKeysCount, symbolKeysCount, atomCount;
    uint32_t numberIndex, stringIndex, symbolIndex, exoticCount, exoticKeysCount;
    BOOL isEnumerable, numberSorted;
    uint32_t numberKey;
    JSAtomKindEnum kind;

    /* clear pointer for consistency in case of failure */
    *ptab = NULL;
    *plen = 0;

    /* compute the number of returned properties */
    numberKeysCount = 0;
    stringKeysCount = 0;
    symbolKeysCount = 0;
    exoticKeysCount = 0;
    exoticCount = 0;
    tableExotic = NULL;
    shape = p->shape;
    for(i = 0, shapeProperty = getShapeProperty(shape); i < shape->prop_count; i++, shapeProperty++) {
        atom = shapeProperty->atom;
        if (atom != JS_ATOM_NULL) {
            isEnumerable = ((shapeProperty->flags & JS_PROP_ENUMERABLE) != 0);
            kind = JS_AtomGetKind(context, atom);
            if ((!(flags & JS_GPN_ENUM_ONLY) || isEnumerable) &&
                ((flags >> (int)kind) & 1) != 0) {
                /* need to raise an exception in case of the module
                   name space (implicit GetOwnProperty) */
                if (unlikely((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF) &&
                    (flags & (JS_GPN_SET_ENUM | JS_GPN_ENUM_ONLY))) {
                    JSVarRef *variableReference = p->property[i].u.variableReference;
                    if (unlikely(JS_IsUninitialized(*variableReference->pvalue))) {
                        context->ThrowReferenceErrorUninitialized(shapeProperty->atom);
                        return -1;
                    }
                }
                if (JS_AtomIsArrayIndex(context, &numberKey, atom)) {
                    numberKeysCount++;
                } else if (kind == JSAtomKindEnum::JS_ATOM_KIND_STRING) {
                    stringKeysCount++;
                } else {
                    symbolKeysCount++;
                }
            }
        }
    }

    if (p->isExotic) {
        if (p->fastArray) {
            if (flags & JS_GPN_STRING_MASK) {
                numberKeysCount += p->u.array.count;
            }
        } else if (p->class_id == JS_CLASS_STRING) {
            if (flags & JS_GPN_STRING_MASK) {
                numberKeysCount += jsStringObjectGetLength(context, JS_MKPTR(JS_TAG_OBJECT, p));
            }
        } else {
            const JSClassExoticMethods *em = context->runtime->classArray[p->class_id].exotic;
            if (em && em->getOwnPropertyNames) {
                if (em->getOwnPropertyNames(context, &tableExotic, &exoticCount,
                                               JS_MKPTR(JS_TAG_OBJECT, p)))
                    return -1;
                for(i = 0; i < exoticCount; i++) {
                    atom = tableExotic[i].atom;
                    kind = JS_AtomGetKind(context, atom);
                    if (((flags >> (int)kind) & 1) != 0) {
                        isEnumerable = FALSE;
                        if (flags & (JS_GPN_SET_ENUM | JS_GPN_ENUM_ONLY)) {
                            JSPropertyDescriptor descriptor;
                            int result;
                            /* set the "is_enumerable" field if necessary */
                            result = JS_GetOwnPropertyInternal(context, &descriptor, p, atom);
                            if (result < 0) {
                                context->FreePropertyEnum(tableExotic, exoticCount);
                                return -1;
                            }
                            if (result) {
                                isEnumerable =
                                    ((descriptor.flags & JS_PROP_ENUMERABLE) != 0);
                                jsFreeDescriptor(context, &descriptor);
                            }
                            tableExotic[i].isEnumerable = isEnumerable;
                        }
                        if (!(flags & JS_GPN_ENUM_ONLY) || isEnumerable) {
                            exoticKeysCount++;
                        }
                    }
                }
            }
        }
    }

    /* fill them */

    atomCount = numberKeysCount + stringKeysCount;
    if (atomCount < stringKeysCount)
        goto addOverflow;
    atomCount += symbolKeysCount;
    if (atomCount < symbolKeysCount)
        goto addOverflow;
    atomCount += exoticKeysCount;
    if (atomCount < exoticKeysCount || atomCount > INT32_MAX) {
    addOverflow:
        context->ThrowOutOfMemory();
        context->FreePropertyEnum(tableExotic, exoticCount);
        return -1;
    }
    /* avoid allocating 0 bytes */
    tableAtom = (JSPropertyEnum *)context->MallocArray(maximumInt(atomCount, 1), sizeof(tableAtom[0]));
    if (!tableAtom) {
        context->FreePropertyEnum(tableExotic, exoticCount);
        return -1;
    }

    numberIndex = 0;
    stringIndex = numberKeysCount;
    symbolIndex = stringIndex + stringKeysCount;

    numberSorted = TRUE;
    shape = p->shape;
    for(i = 0, shapeProperty = getShapeProperty(shape); i < shape->prop_count; i++, shapeProperty++) {
        atom = shapeProperty->atom;
        if (atom != JS_ATOM_NULL) {
            isEnumerable = ((shapeProperty->flags & JS_PROP_ENUMERABLE) != 0);
            kind = JS_AtomGetKind(context, atom);
            if ((!(flags & JS_GPN_ENUM_ONLY) || isEnumerable) &&
                ((flags >> (int)kind) & 1) != 0) {
                if (JS_AtomIsArrayIndex(context, &numberKey, atom)) {
                    j = numberIndex++;
                    numberSorted = FALSE;
                } else if (kind == JSAtomKindEnum::JS_ATOM_KIND_STRING) {
                    j = stringIndex++;
                } else {
                    j = symbolIndex++;
                }
                tableAtom[j].atom = context->DupAtom(atom);
                tableAtom[j].isEnumerable = isEnumerable;
            }
        }
    }

    if (p->isExotic) {
        int length;
        if (p->fastArray) {
            if (flags & JS_GPN_STRING_MASK) {
                length = p->u.array.count;
                goto addArrayKeys;
            }
        } else if (p->class_id == JS_CLASS_STRING) {
            if (flags & JS_GPN_STRING_MASK) {
                length = jsStringObjectGetLength(context, JS_MKPTR(JS_TAG_OBJECT, p));
            addArrayKeys:
                for(i = 0; i < length; i++) {
                    tableAtom[numberIndex].atom = __JS_AtomFromUInt32(i);
                    if (tableAtom[numberIndex].atom == JS_ATOM_NULL) {
                        context->FreePropertyEnum(tableAtom, numberIndex);
                        return -1;
                    }
                    tableAtom[numberIndex].isEnumerable = TRUE;
                    numberIndex++;
                }
            }
        } else {
            /* Note: exotic keys are not reordered and comes after the object own properties. */
            for(i = 0; i < exoticCount; i++) {
                atom = tableExotic[i].atom;
                isEnumerable = tableExotic[i].isEnumerable;
                kind = JS_AtomGetKind(context, atom);
                if ((!(flags & JS_GPN_ENUM_ONLY) || isEnumerable) &&
                    ((flags >> (int)kind) & 1) != 0) {
                    tableAtom[symbolIndex].atom = atom;
                    tableAtom[symbolIndex].isEnumerable = isEnumerable;
                    symbolIndex++;
                } else {
                    context->FreeAtom(atom);
                }
            }
            context->Free(tableExotic);
        }
    }

    assert(numberIndex == numberKeysCount);
    assert(stringIndex == numberKeysCount + stringKeysCount);
    assert(symbolIndex == atomCount);

    if (numberKeysCount != 0 && !numberSorted) {
        rqsort(tableAtom, numberKeysCount, sizeof(tableAtom[0]), numberKeysCompare,
               context);
    }
    *ptab = tableAtom;
    *plen = atomCount;
    return 0;
}

int JSContext::GetOwnPropertyNames(JSPropertyEnum **ptab, uint32_t *plen, JSValueConst object, int flags)
{
    JSContext *context = this;
    if (object.tag() != JS_TAG_OBJECT) {
        context->ThrowTypeErrorNotAnObject();
        return -1;
    }
    return JS_GetOwnPropertyNamesInternal(context, ptab, plen,
                                          JS_VALUE_GET_OBJ(object), flags);
}

/* Return -1 if exception,
   FALSE if the property does not exist, TRUE if it exists. If TRUE is
   returned, the property descriptor 'desc' is filled. */
int JS_GetOwnPropertyInternal(JSContext *context, JSPropertyDescriptor *descriptor,
                                     JSObject *p, JSAtom property)
{
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;

retry:
    shapeProperty = findOwnProperty(&propertySlot, p, property);
    if (shapeProperty) {
        if (descriptor) {
            descriptor->flags = shapeProperty->flags & JS_PROP_C_W_E;
            descriptor->getter = JS_UNDEFINED;
            descriptor->setter = JS_UNDEFINED;
            descriptor->value = JS_UNDEFINED;
            if (unlikely(shapeProperty->flags & JS_PROP_TMASK)) {
                if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_GETSET) {
                    descriptor->flags |= JS_PROP_GETSET;
                    if (propertySlot->u.getset->getter)
                        descriptor->getter = context->DupValue(JS_MKPTR(JS_TAG_OBJECT, propertySlot->u.getset->getter));
                    if (propertySlot->u.getset->setter)
                        descriptor->setter = context->DupValue(JS_MKPTR(JS_TAG_OBJECT, propertySlot->u.getset->setter));
                } else if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF) {
                    JSValue value = *propertySlot->u.variableReference->pvalue;
                    if (unlikely(JS_IsUninitialized(value))) {
                        context->ThrowReferenceErrorUninitialized(shapeProperty->atom);
                        return -1;
                    }
                    descriptor->value = context->DupValue(value);
                } else if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT) {
                    /* Instantiate property and retry */
                    if (JS_AutoInitProperty(context, p, property, propertySlot, shapeProperty))
                        return -1;
                    goto retry;
                }
            } else {
                descriptor->value = context->DupValue(propertySlot->u.value);
            }
        } else {
            /* for consistency, send the exception even if desc is NULL */
            if (unlikely((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF)) {
                if (unlikely(JS_IsUninitialized(*propertySlot->u.variableReference->pvalue))) {
                    context->ThrowReferenceErrorUninitialized(shapeProperty->atom);
                    return -1;
                }
            } else if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT) {
                /* nothing to do: delay instantiation until actual value and/or attributes are read */
            }
        }
        return TRUE;
    }
    if (p->isExotic) {
        if (p->fastArray) {
            /* specific case for fast arrays */
            if (__JS_AtomIsTaggedInt(property)) {
                uint32_t index;
                index = __JS_AtomToUInt32(property);
                if (index < p->u.array.count) {
                    if (descriptor) {
                        if ((p->class_id >= JS_CLASS_UINT8C_ARRAY &&
                             p->class_id <= JS_CLASS_FLOAT64_ARRAY) &&
                            p->u.typedArray->immutable) {
                            /* immutable buffer */
                            descriptor->flags = JS_PROP_ENUMERABLE;
                        } else {
                            descriptor->flags = JS_PROP_WRITABLE | JS_PROP_ENUMERABLE |
                                JS_PROP_CONFIGURABLE;
                        }
                        descriptor->getter = JS_UNDEFINED;
                        descriptor->setter = JS_UNDEFINED;
                        descriptor->value = context->GetPropertyUint32(JS_MKPTR(JS_TAG_OBJECT, p), index);
                    }
                    return TRUE;
                }
            }
        } else {
            const JSClassExoticMethods *em = context->runtime->classArray[p->class_id].exotic;
            if (em && em->getOwnProperty) {
                return em->getOwnProperty(context, descriptor,
                                            JS_MKPTR(JS_TAG_OBJECT, p), property);
            }
        }
    }
    return FALSE;
}

int JSContext::GetOwnProperty(JSPropertyDescriptor *descriptor, JSValueConst object, JSAtom property)
{
    JSContext *context = this;
    if (object.tag() != JS_TAG_OBJECT) {
        context->ThrowTypeErrorNotAnObject();
        return -1;
    }
    return JS_GetOwnPropertyInternal(context, descriptor, JS_VALUE_GET_OBJ(object), property);
}

/* return -1 if exception (exotic object only) or TRUE/FALSE */
int JSContext::IsExtensible(JSValueConst object)
{
    JSContext *context = this;
    JSObject *p;

    if (unlikely(object.tag() != JS_TAG_OBJECT))
        return FALSE;
    p = JS_VALUE_GET_OBJ(object);
    if (unlikely(p->isExotic)) {
        const JSClassExoticMethods *em = context->runtime->classArray[p->class_id].exotic;
        if (em && em->isExtensible) {
            return em->isExtensible(context, object);
        }
    }
    return p->extensible;
}

/* return -1 if exception (exotic object only) or TRUE/FALSE */
int JSContext::PreventExtensions(JSValueConst object)
{
    JSContext *context = this;
    JSObject *p;

    if (unlikely(object.tag() != JS_TAG_OBJECT))
        return FALSE;
    p = JS_VALUE_GET_OBJ(object);
    if (unlikely(p->isExotic)) {
        if (p->class_id >= JS_CLASS_UINT8C_ARRAY &&
            p->class_id <= JS_CLASS_FLOAT64_ARRAY) {
            JSTypedArray *ta;
            JSArrayBuffer *abuf;
            /* resizable type arrays return FALSE */
            ta = p->u.typedArray;
            abuf = ta->buffer->u.arrayBuffer;
            if (ta->trackRab ||
                (arrayBufferIsResizable(abuf) && !abuf->shared))
                return FALSE;
        } else {
            const JSClassExoticMethods *em = context->runtime->classArray[p->class_id].exotic;
            if (em && em->preventExtensions) {
                return em->preventExtensions(context, object);
            }
        }
    }
    p->extensible = FALSE;
    return TRUE;
}

/* return -1 if exception otherwise TRUE or FALSE */
int JSContext::HasProperty(JSValueConst object, JSAtom property)
{
    JSContext *context = this;
    JSObject *p;
    int returnValue;
    JSValue obj1;

    if (unlikely(object.tag() != JS_TAG_OBJECT))
        return FALSE;
    p = JS_VALUE_GET_OBJ(object);
    for(;;) {
        if (p->isExotic) {
            const JSClassExoticMethods *em = context->runtime->classArray[p->class_id].exotic;
            if (em && em->hasProperty) {
                /* has_property can free the prototype */
                obj1 = context->DupValue(JS_MKPTR(JS_TAG_OBJECT, p));
                returnValue = em->hasProperty(context, obj1, property);
                context->FreeValue(obj1);
                return returnValue;
            }
        }
        /* JS_GetOwnPropertyInternal can free the prototype */
        context->DupValue(JS_MKPTR(JS_TAG_OBJECT, p));
        returnValue = JS_GetOwnPropertyInternal(context, NULL, p, property);
        context->FreeValue(JS_MKPTR(JS_TAG_OBJECT, p));
        if (returnValue != 0)
            return returnValue;
        if (p->class_id >= JS_CLASS_UINT8C_ARRAY &&
            p->class_id <= JS_CLASS_FLOAT64_ARRAY) {
            returnValue = JS_AtomIsNumericIndex(context, property);
            if (returnValue != 0) {
                if (returnValue < 0)
                    return -1;
                return FALSE;
            }
        }
        p = p->shape->prototype;
        if (!p)
            break;
    }
    return FALSE;
}

/* val must be a symbol. Warning: the atom is not allocated. */
static JSAtom jsSymbolToAtom(JSContext *context, JSValueConst value)
{
    JSAtomStruct *p = (JSAtomStruct *)value.asPointer();
    return context->runtime->GetAtomIndex(p);
}

/* return JS_ATOM_NULL in case of exception */
JSAtom JSContext::ValueToAtom(JSValueConst value)
{
    JSContext *context = this;
    JSAtom atom;
    uint32_t tag;
    tag = value.tag();
    if (tag == JS_TAG_INT &&
        (uint32_t)value.as_int() <= JS_ATOM_MAX_INT) {
        /* fast path for integer values */
        atom = __JS_AtomFromUInt32(value.as_int());
    } else if (tag == JS_TAG_SYMBOL) {
        atom = context->DupAtom(jsSymbolToAtom(context, value));
    } else {
        JSValue str;
        str = context->ToPropertyKey(value);
        if (JS_IsException(str))
            return JS_ATOM_NULL;
        if (str.tag() == JS_TAG_SYMBOL) {
            atom = context->DupAtom(jsSymbolToAtom(context, str));
            context->FreeValue(str);
        } else {
            atom = JS_NewAtomStr(context, JS_VALUE_GET_STRING(str));
        }
    }
    return atom;
}

JSValue JS_GetPropertyValue(JSContext *context, JSValueConst this_obj,
                                   JSValue property)
{
    JSAtom atom;
    JSValue returnValue;

    if (likely(this_obj.tag() == JS_TAG_OBJECT &&
               property.tag() == JS_TAG_INT)) {
        JSObject *p;
        uint32_t index;
        /* fast path for array access */
        p = JS_VALUE_GET_OBJ(this_obj);
        index = property.as_int();
        switch(p->class_id) {
        case JS_CLASS_ARRAY:
        case JS_CLASS_ARGUMENTS:
            if (unlikely(index >= p->u.array.count)) goto slowPath;
            return context->DupValue(p->u.array.u.values[index]);
        case JS_CLASS_MAPPED_ARGUMENTS:
            if (unlikely(index >= p->u.array.count)) goto slowPath;
            return context->DupValue(*p->u.array.u.variableReferences[index]->pvalue);
        case JS_CLASS_INT8_ARRAY:
            if (unlikely(index >= p->u.array.count)) goto slowPath;
            return context->NewInt32(p->u.array.u.int8Pointer[index]);
        case JS_CLASS_UINT8C_ARRAY:
        case JS_CLASS_UINT8_ARRAY:
            if (unlikely(index >= p->u.array.count)) goto slowPath;
            return context->NewInt32(p->u.array.u.uint8Pointer[index]);
        case JS_CLASS_INT16_ARRAY:
            if (unlikely(index >= p->u.array.count)) goto slowPath;
            return context->NewInt32(p->u.array.u.int16Pointer[index]);
        case JS_CLASS_UINT16_ARRAY:
            if (unlikely(index >= p->u.array.count)) goto slowPath;
            return context->NewInt32(p->u.array.u.uint16Pointer[index]);
        case JS_CLASS_INT32_ARRAY:
            if (unlikely(index >= p->u.array.count)) goto slowPath;
            return context->NewInt32(p->u.array.u.int32Pointer[index]);
        case JS_CLASS_UINT32_ARRAY:
            if (unlikely(index >= p->u.array.count)) goto slowPath;
            return context->NewUint32(p->u.array.u.uint32Pointer[index]);
        case JS_CLASS_BIG_INT64_ARRAY:
            if (unlikely(index >= p->u.array.count)) goto slowPath;
            return context->NewBigInt64(p->u.array.u.int64Pointer[index]);
        case JS_CLASS_BIG_UINT64_ARRAY:
            if (unlikely(index >= p->u.array.count)) goto slowPath;
            return context->NewBigUint64(p->u.array.u.uint64Pointer[index]);
        case JS_CLASS_FLOAT16_ARRAY:
            if (unlikely(index >= p->u.array.count)) goto slowPath;
            return __JS_NewFloat64(context, fromfp16(p->u.array.u.fp16Pointer[index]));
        case JS_CLASS_FLOAT32_ARRAY:
            if (unlikely(index >= p->u.array.count)) goto slowPath;
            return __JS_NewFloat64(context, p->u.array.u.floatPointer[index]);
        case JS_CLASS_FLOAT64_ARRAY:
            if (unlikely(index >= p->u.array.count)) goto slowPath;
            return __JS_NewFloat64(context, p->u.array.u.doublePointer[index]);
        default:
            goto slowPath;
        }
    } else {
    slowPath:
        /* ToObject() must be done before ToPropertyKey() */
        if (JS_IsNull(this_obj) || JS_IsUndefined(this_obj)) {
            /* avoid side effects, so only print the property name for common cases */
            if (JS_IsNumber(property) || JS_IsString(property)) {
                atom = context->ValueToAtom(property);
                context->FreeValue(property);
                if (unlikely(atom == JS_ATOM_NULL))
                    return JS_EXCEPTION;
                if (JS_IsNull(this_obj)) {
                    context->ThrowTypeErrorAtom("cannot read property '%s' of null", atom);
                } else {
                    context->ThrowTypeErrorAtom("cannot read property '%s' of undefined", atom);
                }
                context->FreeAtom(atom);
                return JS_EXCEPTION;
            } else {
                context->FreeValue(property);
                return context->ThrowTypeError("cannot read property of %s", JS_IsNull(this_obj) ? "null" : "undefined");
            }
        }
        atom = context->ValueToAtom(property);
        context->FreeValue(property);
        if (unlikely(atom == JS_ATOM_NULL))
            return JS_EXCEPTION;
        returnValue = context->GetProperty(this_obj, atom);
        context->FreeAtom(atom);
        return returnValue;
    }
}

JSValue JSContext::GetPropertyUint32(JSValueConst this_obj, uint32_t index)
{
    JSContext *context = this;
    return JS_GetPropertyValue(context, this_obj, context->NewUint32(index));
}

/* Check if an object has a property. Return value:
   (-1, JS_EXCEPTION) for exception,
   (TRUE, prop) if property exists, stored into *pval,
   (FALSE, JS_UNDEFINED) if proprty does not exist.
 */
int JS_TryGetProperty(JSContext *context, JSValueConst object, JSAtom property, JSValue *pval)
{
    int present = context->HasProperty(object, property);
    if (present < 0) {
        *pval = JS_EXCEPTION;
        return -1;
    }
    if (!present) {
        *pval = JS_UNDEFINED;
        return 0;
    }
    *pval = context->GetProperty(object, property);
    if (JS_IsException(*pval))
        return -1;
    else
        return 1;
}

/* Check if an object has a generalized numeric property. Return value:
   -1 for exception,
   TRUE if property exists, stored into *pval,
   FALSE if proprty does not exist.
 */
int JS_TryGetPropertyInt64(JSContext *context, JSValueConst object, int64_t index, JSValue *pval)
{
    JSAtom property;
    int present;

    if (likely((uint64_t)index <= JS_ATOM_MAX_INT)) {
        JSValue value = JS_UNDEFINED;
        /* fast path */
        present = context->HasProperty(object, __JS_AtomFromUInt32(index));
        if (present > 0) {
            value = JS_GetPropertyValue(context, object, context->NewInt32(index));
            if (unlikely(JS_IsException(value)))
                present = -1;
        }
        *pval = value;
    } else {
        property = JS_NewAtomInt64(context, index);
        if (unlikely(property == JS_ATOM_NULL)) {
            present = -1;
            *pval = JS_EXCEPTION;
        } else {
            present = JS_TryGetProperty(context, object, property, pval);
            context->FreeAtom(property);
        }
    }
    return present;
}

JSValue JS_GetPropertyInt64(JSContext *context, JSValueConst object, int64_t index)
{
    JSAtom property;
    JSValue value;

    if ((uint64_t)index <= INT32_MAX) {
        /* fast path for fast arrays */
        return JS_GetPropertyValue(context, object, context->NewInt32(index));
    }
    property = JS_NewAtomInt64(context, index);
    if (property == JS_ATOM_NULL)
        return JS_EXCEPTION;

    value = context->GetProperty(object, property);
    context->FreeAtom(property);
    return value;
}

JSValue JSContext::GetPropertyStr(JSValueConst this_obj, CString property)
{
    JSContext *context = this;
    JSAtom atom;
    JSValue returnValue;
    atom = context->NewAtom(property);
    if (atom == JS_ATOM_NULL)
        return JS_EXCEPTION;
    returnValue = context->GetProperty(this_obj, atom);
    context->FreeAtom(atom);
    return returnValue;
}

/* Note: the property value is not initialized. Return NULL if memory
   error. */
static JSProperty *addProperty(JSContext *context,
                                JSObject *p, JSAtom property, int propertyFlags)
{
    JSShape *shape, *newShape;

    if (unlikely(__JS_AtomIsTaggedInt(property))) {
        /* update is_std_array_prototype */
        if (unlikely(p->isStdArrayPrototype)) {
            p->isStdArrayPrototype = FALSE;
        } else if (unlikely(p->hasImmutablePrototype)) {
            struct listHead *el;
            
            /* modifying Object.prototype : reset the corresponding is_std_array_prototype */
            listForEach(el, &context->runtime->contextList) {
                JSContext *ctx1 = listEntry(el, JSContext, link);
                if (JS_IsObject(ctx1->classPrototype[JS_CLASS_OBJECT]) && 
                    JS_VALUE_GET_OBJ(ctx1->classPrototype[JS_CLASS_OBJECT]) == p) {
                    if (JS_IsObject(ctx1->classPrototype[JS_CLASS_ARRAY])) {
                        JSObject *p1 = JS_VALUE_GET_OBJ(ctx1->classPrototype[JS_CLASS_ARRAY]);
                        p1->isStdArrayPrototype = FALSE;
                    }
                    break;
                }
            }
        }
    }
    shape = p->shape;
    if (shape->isHashed) {
        /* try to find an existing shape */
        newShape = findHashedShapeProperty(context->runtime, shape, property, propertyFlags);
        if (newShape) {
            /* matching shape found: use it */
            /*  the property array may need to be resized */
            if (newShape->propertySize != shape->propertySize) {
                JSProperty *newProperty;
                newProperty = (JSProperty *)context->Realloc(p->property, jsArraySize(newShape->propertySize, sizeof(p->property[0])));
                if (!newProperty)
                    return NULL;
                p->property = newProperty;
            }
            p->shape = jsDuplicateShape(newShape);
            context->runtime->FreeShape(shape);
            return &p->property[newShape->prop_count - 1];
        } else if (jsRegisterCode(shape)->ref_count != 1) {
            /* if the shape is shared, clone it */
            newShape = jsCloneShape(context, shape);
            if (!newShape)
                return NULL;
            /* hash the cloned shape */
            newShape->isHashed = TRUE;
            context->runtime->ShapeHashLink(newShape);
            context->runtime->FreeShape(p->shape);
            p->shape = newShape;
        }
    }
    assert(jsRegisterCode(p->shape)->ref_count == 1);
    if (addShapeProperty(context, &p->shape, p, property, propertyFlags))
        return NULL;
    return &p->property[p->shape->prop_count - 1];
}

/* can be called on JS_CLASS_ARRAY, JS_CLASS_ARGUMENTS or
   JS_CLASS_MAPPED_ARGUMENTS objects. return < 0 if memory alloc
   error. */
static noInline __exception int convertFastArrayToArray(JSContext *context,
                                                             JSObject *p)
{
    JSProperty *propertySlot;
    JSShape *shape;
    uint32_t i, length, newCount;

    if (jsShapePrepareUpdate(context, p, NULL))
        return -1;
    length = p->u.array.count;
    /* resize the properties once to simplify the error handling */
    shape = p->shape;
    newCount = shape->prop_count + length;
    if (newCount > shape->propertySize) {
        if (resizeProperties(context, &p->shape, p, newCount))
            return -1;
    }

    if (p->class_id == JS_CLASS_MAPPED_ARGUMENTS) {
        JSVarRef **tab = p->u.array.u.variableReferences;
        for(i = 0; i < length; i++) {
            /* add_property cannot fail here but
               __JS_AtomFromUInt32(i) fails for i > INT32_MAX */
            propertySlot = addProperty(context, p, __JS_AtomFromUInt32(i), JS_PROP_C_W_E | JS_PROP_VARREF);
            propertySlot->u.variableReference = *tab++;
        }
    } else {
        JSValue *tab = p->u.array.u.values;
        for(i = 0; i < length; i++) {
            /* add_property cannot fail here but
               __JS_AtomFromUInt32(i) fails for i > INT32_MAX */
            propertySlot = addProperty(context, p, __JS_AtomFromUInt32(i), JS_PROP_C_W_E);
            propertySlot->u.value = *tab++;
        }
    }
    context->Free(p->u.array.u.values);
    p->u.array.count = 0;
    p->u.array.u.values = NULL; /* fail safe */
    p->u.array.u1.size = 0;
    p->fastArray = 0;
    p->isStdArrayPrototype = FALSE;
    return 0;
}

static int removeGlobalObjectProperty(JSContext *context, JSObject *p,
                                         JSShapeProperty *shapeProperty, JSProperty *propertySlot)
{
    JSVarRef *variableReference;
    JSObject *p1;
    JSProperty *pr1;
    
    variableReference = propertySlot->u.variableReference;
    if (jsRegisterCode(variableReference)->ref_count == 1)
        return 0;
    p1 = JS_VALUE_GET_OBJ(p->u.globalObject.uninitializedVariables);
    pr1 = addProperty(context, p1, shapeProperty->atom, JS_PROP_C_W_E | JS_PROP_VARREF);
    if (!pr1)
        return -1;
    pr1->u.variableReference = variableReference;
    jsRegisterCode(variableReference)->ref_count++;
    context->FreeValue(variableReference->value);
    variableReference->isLexical = FALSE;
    variableReference->is_const = FALSE;
    variableReference->value = JS_UNINITIALIZED;
    return 0;
}

int deleteProperty(JSContext *context, JSObject *p, JSAtom atom)
{
    JSShape *shape;
    JSShapeProperty *propertySlot, *lpr, *property;
    JSProperty *pr1;
    uint32_t lprIndex;
    intptr_t h, h1;

 redo:
    shape = p->shape;
    h1 = atom & shape->propertyHashMask;
    h = shape->hash_table[h1];
    property = getShapeProperty(shape);
    lpr = NULL;
    lprIndex = 0;   /* prevent warning */
    while (h != 0) {
        propertySlot = &property[h - 1];
        if (likely(propertySlot->atom == atom)) {
            /* found ! */
            if (!(propertySlot->flags & JS_PROP_CONFIGURABLE))
                return FALSE;
            /* realloc the shape if needed */
            if (lpr)
                lprIndex = lpr - getShapeProperty(shape);
            if (jsShapePrepareUpdate(context, p, &propertySlot))
                return -1;
            shape = p->shape;
            /* remove property */
            if (lpr) {
                lpr = getShapeProperty(shape) + lprIndex;
                lpr->hashNext = propertySlot->hashNext;
            } else {
                shape->hash_table[h1] = propertySlot->hashNext;
            }
            shape->deletedPropertyCount++;
            /* free the entry */
            pr1 = &p->property[h - 1];
            if (unlikely(p->class_id == JS_CLASS_GLOBAL_OBJECT)) {
                if ((propertySlot->flags & JS_PROP_TMASK) == JS_PROP_VARREF)
                    if (removeGlobalObjectProperty(context, p, propertySlot, pr1))
                        return -1;
            }
            freeProperty(context->runtime, pr1, propertySlot->flags);
            context->FreeAtom(propertySlot->atom);
            /* put default values */
            propertySlot->flags = 0;
            propertySlot->atom = JS_ATOM_NULL;
            pr1->u.value = JS_UNDEFINED;

            /* compact the properties if too many deleted properties */
            if (shape->deletedPropertyCount >= 8 &&
                shape->deletedPropertyCount >= ((unsigned)shape->prop_count / 2)) {
                compactProperties(context, p);
            }
            return TRUE;
        }
        lpr = propertySlot;
        h = propertySlot->hashNext;
    }

    if (p->isExotic) {
        if (p->fastArray) {
            uint32_t index;
            if (JS_AtomIsArrayIndex(context, &index, atom) &&
                index < p->u.array.count) {
                if (p->class_id == JS_CLASS_ARRAY ||
                    p->class_id == JS_CLASS_ARGUMENTS ||
                    p->class_id == JS_CLASS_MAPPED_ARGUMENTS) {
                    /* Special case deleting the last element of a fast Array */
                    if (index == p->u.array.count - 1) {
                        if (p->class_id == JS_CLASS_MAPPED_ARGUMENTS) {
                            freeVariableReference(context->runtime, p->u.array.u.variableReferences[index]);
                        } else {
                            context->FreeValue(p->u.array.u.values[index]);
                        }
                        p->u.array.count = index;
                        return TRUE;
                    }
                    if (convertFastArrayToArray(context, p))
                        return -1;
                    goto redo;
                } else {
                    return FALSE;
                }
            }
        } else {
            const JSClassExoticMethods *em = context->runtime->classArray[p->class_id].exotic;
            if (em && em->deleteProperty) {
                return em->deleteProperty(context, JS_MKPTR(JS_TAG_OBJECT, p), atom);
            }
        }
    }
    /* not found */
    return TRUE;
}

static int callSetter(JSContext *context, JSObject *setter,
                       JSValueConst this_obj, JSValue value, int flags)
{
    JSValue returnValue, func;
    if (likely(setter)) {
        func = JS_MKPTR(JS_TAG_OBJECT, setter);
        /* Note: the field could be removed in the setter */
        func = context->DupValue(func);
        returnValue = JS_CallFree(context, func, this_obj, 1, (JSValueConst *)&value);
        context->FreeValue(value);
        if (JS_IsException(returnValue))
            return -1;
        context->FreeValue(returnValue);
        return TRUE;
    } else {
        context->FreeValue(value);
        if ((flags & JS_PROP_THROW) ||
            ((flags & JS_PROP_THROW_STRICT) && isStrictMode(context))) {
            context->ThrowTypeError("no setter for property");
            return -1;
        }
        return FALSE;
    }
}

static void deletePropertyNoMove(JSContext *context, JSObject *p, JSShapeProperty *propertySlotDel)
{
    JSShape *shape;
    JSShapeProperty *propertySlot, *lpr, *property;
    JSProperty *pr1;
    intptr_t h, h1;

    shape = p->shape;
    h1 = propertySlotDel->atom & shape->propertyHashMask;
    h = shape->hash_table[h1];
    property = getShapeProperty(shape);
    lpr = NULL;
    while (h != 0) {
        propertySlot = &property[h - 1];
        if (propertySlot == propertySlotDel) {
            /* remove property */
            if (lpr) {
                lpr->hashNext = propertySlot->hashNext;
            } else {
                shape->hash_table[h1] = propertySlot->hashNext;
            }
            shape->deletedPropertyCount++;
            /* free the entry */
            pr1 = &p->property[h - 1];
            freeProperty(context->runtime, pr1, propertySlot->flags);
            context->FreeAtom(propertySlot->atom);
            /* put default values */
            propertySlot->flags = 0;
            propertySlot->atom = JS_ATOM_NULL;
            pr1->u.value = JS_UNDEFINED;
            return;
        }
        lpr = propertySlot;
        h = propertySlot->hashNext;
    }
    /* the property is not in its hash chain: the shape is corrupted */
    context->runtime->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "corrupted property hash");
}

/* set the array length and remove the array elements if necessary. */
static int setArrayLength(JSContext *context, JSObject *p, JSValue value,
                            int flags)
{
    uint32_t length, index, currentLength;
    int i, returnValue;

    /* Note: this call can reallocate the properties of 'p' */
    returnValue = JS_ToArrayLengthFree(context, &length, value, FALSE);
    if (returnValue)
        return -1;
    /* JS_ToArrayLengthFree() must be done before the read-only test */
    if (unlikely(!(getShapeProperty(p->shape)[0].flags & JS_PROP_WRITABLE)))
        return context->ThrowTypeErrorReadOnly(flags, JS_ATOM_length);

    if (likely(p->fastArray)) {
        uint32_t old_len = p->u.array.count;
        if (length < old_len) {
            for(i = length; i < old_len; i++) {
                context->FreeValue(p->u.array.u.values[i]);
            }
            p->u.array.count = length;
        }
        p->property[0].u.value = context->NewUint32(length);
    } else {
        /* Note: length is always a uint32 because the object is an
           array */
        context->ToUint32(&currentLength, p->property[0].u.value);
        if (length < currentLength) {
            uint32_t d;
            JSShape *shape;
            JSShapeProperty *propertySlot;

            d = currentLength - length;
            shape = p->shape;
            if (d <= shape->prop_count) {
                JSAtom atom;

                /* faster to iterate */
                while (currentLength > length) {
                    atom = context->NewAtomUInt32(currentLength - 1);
                    returnValue = deleteProperty(context, p, atom);
                    context->FreeAtom(atom);
                    if (unlikely(!returnValue)) {
                        /* unlikely case: property is not
                           configurable */
                        break;
                    }
                    currentLength--;
                }
            } else {
                /* faster to iterate thru all the properties. Need two
                   passes in case one of the properties is not
                   configurable */
                currentLength = length;
                for(i = 0, propertySlot = getShapeProperty(shape); i < shape->prop_count;
                    i++, propertySlot++) {
                    if (propertySlot->atom != JS_ATOM_NULL &&
                        JS_AtomIsArrayIndex(context, &index, propertySlot->atom)) {
                        if (index >= currentLength &&
                            !(propertySlot->flags & JS_PROP_CONFIGURABLE)) {
                            currentLength = index + 1;
                        }
                    }
                }

                if (jsShapePrepareUpdate(context, p, NULL))
                    return -1;
                shape = p->shape;
                
                for(i = 0, propertySlot = getShapeProperty(shape); i < shape->prop_count;
                    i++, propertySlot++) {
                    if (propertySlot->atom != JS_ATOM_NULL &&
                        JS_AtomIsArrayIndex(context, &index, propertySlot->atom)) {
                        if (index >= currentLength) {
                            /* remove the property without compaction (cannot fail) */
                            deletePropertyNoMove(context, p, propertySlot);
                        }
                    }
                }

                /* compact the properties if too many deleted properties */
                if (shape->deletedPropertyCount >= 8 &&
                    shape->deletedPropertyCount >= ((unsigned)shape->prop_count / 2)) {
                    compactProperties(context, p);
                }
            }
        } else {
            currentLength = length;
        }
        set_value(context, &p->property[0].u.value, context->NewUint32(currentLength));
        if (unlikely(currentLength > length)) {
            return context->ThrowTypeErrorOrFalse(flags, "not configurable");
        }
    }
    return TRUE;
}

/* return -1 if exception. new_len <= INT32_MAX */
int expandFastArray(JSContext *context, JSObject *p, uint32_t new_len)
{
    uint32_t new_size;
    size_t slack;
    JSValue *newArrayProperty;
    new_size = maximumUint32(new_len, p->u.array.u1.size + p->u.array.u1.size / 2);
    newArrayProperty = (JSValue *)context->ReallocArray(p->u.array.u.values, new_size, sizeof(JSValue), &slack);
    if (!newArrayProperty)
        return -1;
    new_size += slack;
    p->u.array.u.values = newArrayProperty;
    p->u.array.u1.size = new_size;
    return 0;
}

/* Preconditions: 'p' must be of class JS_CLASS_ARRAY, p->fast_array =
   TRUE, p->extensible = TRUE and p->u.array.count < 2^31 - 1 */
static inline int addFastArrayElement(JSContext *context, JSObject *p,
                                         JSValue value, int flags)
{
    uint32_t new_len, arrayLength;
    /* extend the array by one */
    new_len = p->u.array.count + 1;
    /* update the length if necessary. We assume that if the length is
       not an integer, then if it >= 2^31.  */
    if (likely(p->property[0].u.value.tag() == JS_TAG_INT)) {
        arrayLength = p->property[0].u.value.as_int();
        if (new_len > arrayLength) {
            if (unlikely(!(getShapeProperty(p->shape)->flags & JS_PROP_WRITABLE))) {
                context->FreeValue(value);
                return context->ThrowTypeErrorReadOnly(flags, JS_ATOM_length);
            }
            if (unlikely(new_len > p->u.array.u1.size)) {
                if (expandFastArray(context, p, new_len)) {
                    context->FreeValue(value);
                    return -1;
                }
            }
            p->property[0].u.value = context->NewInt32(new_len);
        } else {
            goto testResize;
        }
    } else {
    testResize:
        if (unlikely(new_len > p->u.array.u1.size)) {
            if (expandFastArray(context, p, new_len)) {
                context->FreeValue(value);
                return -1;
            }
        }
    }
    p->u.array.u.values[new_len - 1] = value;
    p->u.array.count = new_len;
    return TRUE;
}

/* Allocate a new fast array initialized to JS_UNDEFINED. Its maximum
   size is 2^31-1 elements. For convenience, 'len' is a 64 bit
   integer. */
JSValue jsAllocateFastArray(JSContext *context, int64_t length)
{
    JSValue array;
    JSObject *p;
    int i;
    
    if (length > INT32_MAX)
        return context->ThrowRangeError("invalid array length");
    array = context->NewArray();
    if (JS_IsException(array))
        return array;
    if (length > 0) {
        p = JS_VALUE_GET_OBJ(array);
        if (expandFastArray(context, p, length) < 0) {
            context->FreeValue(array);
            return JS_EXCEPTION;
        }
        p->u.array.count = length;
        for(i = 0; i < length; i++) 
            p->u.array.u.values[i] = JS_UNDEFINED;
        /* update the 'length' field */
        set_value(context, &p->property[0].u.value, context->NewInt32(length));
    }
    return array;
}

JSValue jsCreateArray(JSContext *context, int length, JSValueConst *tab)
{
    JSValue object;
    JSObject *p;
    int i;

    object = context->NewArray();
    if (JS_IsException(object))
        return JS_EXCEPTION;
    if (length > 0) {
        p = JS_VALUE_GET_OBJ(object);
        if (expandFastArray(context, p, length) < 0) {
            context->FreeValue(object);
            return JS_EXCEPTION;
        }
        p->u.array.count = length;
        for(i = 0; i < length; i++) 
            p->u.array.u.values[i] = context->DupValue(tab[i]);
        /* update the 'length' field */
        set_value(context, &p->property[0].u.value, context->NewInt32(length));
    }
    return object;
}

JSValue jsCreateArrayFree(JSContext *context, int length, JSValue *tab)
{
    JSValue object;
    JSObject *p;
    int i;

    object = context->NewArray();
    if (JS_IsException(object))
        goto fail;
    if (length > 0) {
        p = JS_VALUE_GET_OBJ(object);
        if (expandFastArray(context, p, length) < 0) {
            context->FreeValue(object);
        fail:
            for(i = 0; i < length; i++)
                context->FreeValue(tab[i]);
            return JS_EXCEPTION;
        }
        p->u.array.count = length;
        for(i = 0; i < length; i++) 
            p->u.array.u.values[i] = tab[i];
        /* update the 'length' field */
        set_value(context, &p->property[0].u.value, context->NewInt32(length));
    }
    return object;
}

void jsFreeDescriptor(JSContext *context, JSPropertyDescriptor *descriptor)
{
    context->FreeValue(descriptor->getter);
    context->FreeValue(descriptor->setter);
    context->FreeValue(descriptor->value);
}

/* return -1 in case of exception or TRUE or FALSE. Warning: 'val' is
   freed by the function. 'flags' is a bitmask of JS_PROP_THROW and
   JS_PROP_THROW_STRICT. 'this_obj' is the receiver. If obj !=
   this_obj, then obj must be an object (Reflect.set case). */
int JSContext::SetPropertyInternal(JSValueConst object, JSAtom property, JSValue value, JSValueConst this_obj, int flags)
{
    JSContext *context = this;
    JSObject *p, *p1;
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;
    uint32_t tag;
    JSPropertyDescriptor descriptor;
    int returnValue;
#if 0
    printf("JS_SetPropertyInternal: "); printAtom(context, property); printf("\n");
#endif
    tag = this_obj.tag();
    if (unlikely(tag != JS_TAG_OBJECT)) {
        if (object.tag() == JS_TAG_OBJECT) {
            p = NULL;
            p1 = JS_VALUE_GET_OBJ(object);
            goto prototypeLookup;
        } else {
            switch(tag) {
            case JS_TAG_NULL:
                context->FreeValue(value);
                context->ThrowTypeErrorAtom("cannot set property '%s' of null", property);
                return -1;
            case JS_TAG_UNDEFINED:
                context->FreeValue(value);
                context->ThrowTypeErrorAtom("cannot set property '%s' of undefined", property);
                return -1;
            default:
                /* even on a primitive type we can have setters on the prototype */
                p = NULL;
                p1 = JS_VALUE_GET_OBJ(JS_GetPrototypePrimitive(context, object));
                goto prototypeLookup;
            }
        }
    } else {
        p = JS_VALUE_GET_OBJ(this_obj);
        p1 = JS_VALUE_GET_OBJ(object);
        if (unlikely(p != p1))
            goto retry2;
    }

    /* fast path if obj == this_obj */
 retry:
    shapeProperty = findOwnProperty(&propertySlot, p1, property);
    if (shapeProperty) {
        if (likely((shapeProperty->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE |
                                  JS_PROP_LENGTH)) == JS_PROP_WRITABLE)) {
            /* fast case */
            set_value(context, &propertySlot->u.value, value);
            return TRUE;
        } else if (shapeProperty->flags & JS_PROP_LENGTH) {
            assert(p->class_id == JS_CLASS_ARRAY);
            assert(property == JS_ATOM_length);
            /* must be tested before JS_ToArrayLengthFree() in
               OrdinarySetWithOwnDescriptor() */
            if (!(shapeProperty->flags & JS_PROP_WRITABLE))
                goto readOnlyProperty;
            return setArrayLength(context, p, value, flags);
        } else if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_GETSET) {
            return callSetter(context, propertySlot->u.getset->setter, this_obj, value, flags);
        } else if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF) {
            /* XXX: already use var_ref->is_const. Cannot simplify use the
               writable flag for JS_CLASS_MODULE_NS. */
            if (p->class_id == JS_CLASS_MODULE_NS || propertySlot->u.variableReference->is_const)
                goto readOnlyProperty;
            set_value(context, propertySlot->u.variableReference->pvalue, value);
            return TRUE;
        } else if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT) {
            /* Instantiate property and retry (potentially useless) */
            if (JS_AutoInitProperty(context, p, property, propertySlot, shapeProperty)) {
                context->FreeValue(value);
                return -1;
            }
            goto retry;
        } else {
            goto readOnlyProperty;
        }
    }

    for(;;) {
        if (p1->isExotic) {
            if (p1->fastArray) {
                if (__JS_AtomIsTaggedInt(property)) {
                    uint32_t index = __JS_AtomToUInt32(property);
                    if (index < p1->u.array.count) {
                        if (unlikely(p == p1)) {
                            return JS_SetPropertyValue(context, this_obj, context->NewInt32(index), value, flags);
                        } else {
                            if ((p1->class_id >= JS_CLASS_UINT8C_ARRAY &&
                                 p1->class_id <= JS_CLASS_FLOAT64_ARRAY) &&
                                p1->u.typedArray->buffer->u.arrayBuffer->immutable) {
                                context->FreeValue(value);
                                return context->ThrowTypeErrorOrFalse(flags, "ArrayBuffer is immutable");
                            }
                            break;
                        }
                    } else if (p1->class_id >= JS_CLASS_UINT8C_ARRAY &&
                               p1->class_id <= JS_CLASS_FLOAT64_ARRAY) {
                        goto typedArrayOob;
                    }
                } else if (p1->class_id >= JS_CLASS_UINT8C_ARRAY &&
                           p1->class_id <= JS_CLASS_FLOAT64_ARRAY) {
                    returnValue = JS_AtomIsNumericIndex(context, property);
                    if (returnValue != 0) {
                        if (returnValue < 0) {
                            context->FreeValue(value);
                            return -1;
                        }
                    typedArrayOob:
                        if (p1->u.typedArray->buffer->u.arrayBuffer->immutable) {
                            context->FreeValue(value);
                            return context->ThrowTypeErrorOrFalse(flags, "ArrayBuffer is immutable");
                        }
                        if (p == p1) {
                            /* must convert the argument even if out of bound access */
                            if (p1->class_id == JS_CLASS_BIG_INT64_ARRAY ||
                                p1->class_id == JS_CLASS_BIG_UINT64_ARRAY) {
                                int64_t v;
                                if (JS_ToBigInt64Free(context, &v, value))
                                    return -1;
                            } else {
                                value = JS_ToNumberFree(context, value);
                                context->FreeValue(value);
                                if (JS_IsException(value))
                                    return -1;
                            }
                        } else {
                            context->FreeValue(value);
                        }
                        return TRUE;
                    }
                }
            } else {
                const JSClassExoticMethods *em = context->runtime->classArray[p1->class_id].exotic;
                if (em) {
                    JSValue obj1;
                    if (em->set_property) {
                        /* set_property can free the prototype */
                        obj1 = context->DupValue(JS_MKPTR(JS_TAG_OBJECT, p1));
                        returnValue = em->set_property(context, obj1, property,
                                               value, this_obj, flags);
                        context->FreeValue(obj1);
                        context->FreeValue(value);
                        return returnValue;
                    }
                    if (em->getOwnProperty) {
                        /* get_own_property can free the prototype */
                        obj1 = context->DupValue(JS_MKPTR(JS_TAG_OBJECT, p1));
                        returnValue = em->getOwnProperty(context, &descriptor,
                                                   obj1, property);
                        context->FreeValue(obj1);
                        if (returnValue < 0) {
                            context->FreeValue(value);
                            return returnValue;
                        }
                        if (returnValue) {
                            if (descriptor.flags & JS_PROP_GETSET) {
                                JSObject *setter;
                                if (JS_IsUndefined(descriptor.setter))
                                    setter = NULL;
                                else
                                    setter = JS_VALUE_GET_OBJ(descriptor.setter);
                                returnValue = callSetter(context, setter, this_obj, value, flags);
                                context->FreeValue(descriptor.getter);
                                context->FreeValue(descriptor.setter);
                                return returnValue;
                            } else {
                                context->FreeValue(descriptor.value);
                                if (!(descriptor.flags & JS_PROP_WRITABLE))
                                    goto readOnlyProperty;
                                if (likely(p == p1)) {
                                    returnValue = context->DefineProperty(this_obj, property, value,
                                                            JS_UNDEFINED, JS_UNDEFINED,
                                                            JS_PROP_HAS_VALUE);
                                    context->FreeValue(value);
                                    return returnValue;
                                } else {
                                    break;
                                }
                            }
                        }
                    }
                }
            }
        }
        p1 = p1->shape->prototype;
    prototypeLookup:
        if (!p1)
            break;

    retry2:
        shapeProperty = findOwnProperty(&propertySlot, p1, property);
        if (shapeProperty) {
            if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_GETSET) {
                return callSetter(context, propertySlot->u.getset->setter, this_obj, value, flags);
            } else if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT) {
                /* Instantiate property and retry (potentially useless) */
                if (JS_AutoInitProperty(context, p1, property, propertySlot, shapeProperty)) {
                    context->FreeValue(value);
                    return -1;
                }
                goto retry2;
            } else if (!(shapeProperty->flags & JS_PROP_WRITABLE)) {
                goto readOnlyProperty;
            } else {
                break;
            }
        }
    }

    if (unlikely(!p)) {
        context->FreeValue(value);
        return context->ThrowTypeErrorOrFalse(flags, "not an object");
    }

    if (likely(p == JS_VALUE_GET_OBJ(object))) {
        if (p->isExotic) {
            if (p->class_id == JS_CLASS_ARRAY && p->fastArray &&
                __JS_AtomIsTaggedInt(property)) {
                uint32_t index = __JS_AtomToUInt32(property);
                if (index == p->u.array.count) {
                    if (unlikely(!p->extensible)) {
                        context->FreeValue(value);
                        return context->ThrowTypeErrorOrFalse(flags, "object is not extensible");
                    }
                    if (index == INT32_MAX)
                        goto genericCreateProperty;
                    /* fast case */
                    return addFastArrayElement(context, p, value, flags);
                } else {
                    goto genericCreateProperty;
                }
            } else {
                goto genericCreateProperty;
            }
        } else {
            if (unlikely(p->class_id == JS_CLASS_GLOBAL_OBJECT))
                goto genericCreateProperty;
            if (unlikely(!p->extensible)) {
                context->FreeValue(value);
                return context->ThrowTypeErrorOrFalse(flags, "object is not extensible");
            }
            propertySlot = addProperty(context, p, property, JS_PROP_C_W_E);
            if (unlikely(!propertySlot)) {
                context->FreeValue(value);
                return -1;
            }
            propertySlot->u.value = value;
            return TRUE;
        }
    } else {
        /* generic case: modify the property in this_obj if it already exists */
        returnValue = JS_GetOwnPropertyInternal(context, &descriptor, p, property);
        if (returnValue < 0) {
            context->FreeValue(value);
            return returnValue;
        }
        if (returnValue) {
            if (descriptor.flags & JS_PROP_GETSET) {
                context->FreeValue(descriptor.getter);
                context->FreeValue(descriptor.setter);
                context->FreeValue(value);
                return context->ThrowTypeErrorOrFalse(flags, "setter is forbidden");
            } else {
                context->FreeValue(descriptor.value);
                if (!(descriptor.flags & JS_PROP_WRITABLE) ||
                    p->class_id == JS_CLASS_MODULE_NS) {
                readOnlyProperty:
                    context->FreeValue(value);
                    return context->ThrowTypeErrorReadOnly(flags, property);
                }
            }
            returnValue = context->DefineProperty(this_obj, property, value,
                                    JS_UNDEFINED, JS_UNDEFINED,
                                    JS_PROP_HAS_VALUE);
            context->FreeValue(value);
            return returnValue;
        } else {
        genericCreateProperty:
            /* the extensibility test is included in JS_CreateProperty() */
            returnValue = JS_CreateProperty(context, p, property, value, JS_UNDEFINED, JS_UNDEFINED,
                                    flags |
                                    JS_PROP_HAS_VALUE |
                                    JS_PROP_HAS_ENUMERABLE |
                                    JS_PROP_HAS_WRITABLE |
                                    JS_PROP_HAS_CONFIGURABLE |
                                    JS_PROP_C_W_E);
            context->FreeValue(value);
            return returnValue;
        }
    }
}


/* flags can be JS_PROP_THROW or JS_PROP_THROW_STRICT */
int JS_SetPropertyValue(JSContext *context, JSValueConst this_obj,
                               JSValue property, JSValue value, int flags)
{
    if (likely(this_obj.tag() == JS_TAG_OBJECT &&
               property.tag() == JS_TAG_INT)) {
        JSObject *p;
        uint32_t index;
        double d;
        int32_t v;

        /* fast path for array access */
        p = JS_VALUE_GET_OBJ(this_obj);
        index = property.as_int();
        switch(p->class_id) {
        case JS_CLASS_ARRAY:
            if (unlikely(index >= (uint32_t)p->u.array.count)) {
                /* fast path to add an element to the array */
                if (unlikely(index != (uint32_t)p->u.array.count ||
                             index == INT32_MAX ||
                             !p->fastArray ||
                             !canExtendFastArray(p))) {
                    goto slowPath;
                }
                /* add element */
                return addFastArrayElement(context, p, value, flags);
            }
            set_value(context, &p->u.array.u.values[index], value);
            break;
        case JS_CLASS_ARGUMENTS:
            if (unlikely(index >= (uint32_t)p->u.array.count))
                goto slowPath;
            set_value(context, &p->u.array.u.values[index], value);
            break;
        case JS_CLASS_MAPPED_ARGUMENTS:
            if (unlikely(index >= (uint32_t)p->u.array.count))
                goto slowPath;
            set_value(context, p->u.array.u.variableReferences[index]->pvalue, value);
            break;
        case JS_CLASS_UINT8C_ARRAY:
            if (unlikely(p->u.typedArray->immutable))
                goto typedArrayImmutable;
            if (JS_ToUint8ClampFree(context, &v, value))
                return -1;
            /* Note: the conversion can detach the typed array, so the
               array bound check must be done after */
            if (unlikely(index >= (uint32_t)p->u.array.count))
                goto typedArrayOutOfBound;
            p->u.array.u.uint8Pointer[index] = v;
            break;
        case JS_CLASS_INT8_ARRAY:
        case JS_CLASS_UINT8_ARRAY:
            if (unlikely(p->u.typedArray->immutable))
                goto typedArrayImmutable;
            if (JS_ToInt32Free(context, &v, value))
                return -1;
            if (unlikely(index >= (uint32_t)p->u.array.count))
                goto typedArrayOutOfBound;
            p->u.array.u.uint8Pointer[index] = v;
            break;
        case JS_CLASS_INT16_ARRAY:
        case JS_CLASS_UINT16_ARRAY:
            if (unlikely(p->u.typedArray->immutable))
                goto typedArrayImmutable;
            if (JS_ToInt32Free(context, &v, value))
                return -1;
            if (unlikely(index >= (uint32_t)p->u.array.count))
                goto typedArrayOutOfBound;
            p->u.array.u.uint16Pointer[index] = v;
            break;
        case JS_CLASS_INT32_ARRAY:
        case JS_CLASS_UINT32_ARRAY:
            if (unlikely(p->u.typedArray->immutable))
                goto typedArrayImmutable;
            if (JS_ToInt32Free(context, &v, value))
                return -1;
            if (unlikely(index >= (uint32_t)p->u.array.count))
                goto typedArrayOutOfBound;
            p->u.array.u.uint32Pointer[index] = v;
            break;
        case JS_CLASS_BIG_INT64_ARRAY:
        case JS_CLASS_BIG_UINT64_ARRAY:
            /* XXX: need specific conversion function */
            {
                int64_t v;
                if (unlikely(p->u.typedArray->immutable))
                    goto typedArrayImmutable;
                if (JS_ToBigInt64Free(context, &v, value))
                    return -1;
                if (unlikely(index >= (uint32_t)p->u.array.count))
                    goto typedArrayOutOfBound;
                p->u.array.u.uint64Pointer[index] = v;
            }
            break;
        case JS_CLASS_FLOAT16_ARRAY:
            if (unlikely(p->u.typedArray->immutable))
                goto typedArrayImmutable;
            if (JS_ToFloat64Free(context, &d, value))
                return -1;
            if (unlikely(index >= (uint32_t)p->u.array.count))
                goto typedArrayOutOfBound;
            p->u.array.u.fp16Pointer[index] = tofp16(d);
            break;
        case JS_CLASS_FLOAT32_ARRAY:
            if (unlikely(p->u.typedArray->immutable))
                goto typedArrayImmutable;
            if (JS_ToFloat64Free(context, &d, value))
                return -1;
            if (unlikely(index >= (uint32_t)p->u.array.count))
                goto typedArrayOutOfBound;
            p->u.array.u.floatPointer[index] = d;
            break;
        case JS_CLASS_FLOAT64_ARRAY:
            if (unlikely(p->u.typedArray->immutable)) {
            typedArrayImmutable:
                context->FreeValue(value);
                return context->ThrowTypeErrorOrFalse(flags, "ArrayBuffer is immutable");
            }
            if (JS_ToFloat64Free(context, &d, value))
                return -1;
            if (unlikely(index >= (uint32_t)p->u.array.count)) {
            typedArrayOutOfBound:
                return TRUE;
            }
            p->u.array.u.doublePointer[index] = d;
            break;
        default:
            goto slowPath;
        }
        return TRUE;
    } else {
        JSAtom atom;
        int returnValue;
    slowPath:
        atom = context->ValueToAtom(property);
        context->FreeValue(property);
        if (unlikely(atom == JS_ATOM_NULL)) {
            context->FreeValue(value);
            return -1;
        }
        returnValue = context->SetPropertyInternal(this_obj, atom, value, this_obj, flags);
        context->FreeAtom(atom);
        return returnValue;
    }
}

int JSContext::SetPropertyUint32(JSValueConst this_obj, uint32_t index, JSValue value)
{
    JSContext *context = this;
    return JS_SetPropertyValue(context, this_obj, context->NewUint32(index), value,
                               JS_PROP_THROW);
}

int JSContext::SetPropertyInt64(JSValueConst this_obj, int64_t index, JSValue value)
{
    JSContext *context = this;
    JSAtom property;
    int result;

    if ((uint64_t)index <= INT32_MAX) {
        /* fast path for fast arrays */
        return JS_SetPropertyValue(context, this_obj, context->NewInt32(index), value,
                                   JS_PROP_THROW);
    }
    property = JS_NewAtomInt64(context, index);
    if (property == JS_ATOM_NULL) {
        context->FreeValue(value);
        return -1;
    }
    result = context->SetProperty(this_obj, property, value);
    context->FreeAtom(property);
    return result;
}

int JSContext::SetPropertyStr(JSValueConst this_obj, CString property, JSValue value)
{
    JSContext *context = this;
    JSAtom atom;
    int returnValue;
    atom = context->NewAtom(property);
    if (atom == JS_ATOM_NULL) {
        context->FreeValue(value);
        return -1;
    }
    returnValue = context->SetPropertyInternal(this_obj, atom, value, this_obj, JS_PROP_THROW);
    context->FreeAtom(atom);
    return returnValue;
}

/* compute the property flags. For each flag: (JS_PROP_HAS_x forces
   it, otherwise def_flags is used)
   Note: makes assumption about the bit pattern of the flags
*/
static int getPropertyFlags(int flags, int definitionFlags)
{
    int mask;
    mask = (flags >> JS_PROP_HAS_SHIFT) & JS_PROP_C_W_E;
    return (flags & mask) | (definitionFlags & ~mask);
}

static int JS_CreateProperty(JSContext *context, JSObject *p,
                             JSAtom property, JSValueConst value,
                             JSValueConst getter, JSValueConst setter,
                             int flags)
{
    JSProperty *propertySlot;
    int returnValue, propertyFlags;
    JSVarRef *variableReference;
    JSObject *deleteObject;
    JSPropertyGetSet *getset = NULL;

    /* add a new property or modify an existing exotic one */
    if (p->isExotic) {
        if (p->class_id == JS_CLASS_ARRAY) {
            uint32_t index, length;

            if (p->fastArray) {
                if (__JS_AtomIsTaggedInt(property)) {
                    index = __JS_AtomToUInt32(property);
                    if (index == p->u.array.count) {
                        if (!p->extensible)
                            goto notExtensible;
                        if (index == INT32_MAX)
                            goto convertToArray;
                        if (flags & (JS_PROP_HAS_GET | JS_PROP_HAS_SET))
                            goto convertToArray;
                        propertyFlags = getPropertyFlags(flags, 0);
                        if (propertyFlags != JS_PROP_C_W_E)
                            goto convertToArray;
                        return addFastArrayElement(context, p,
                                                      context->DupValue(value), flags);
                    } else {
                        goto convertToArray;
                    }
                } else if (JS_AtomIsArrayIndex(context, &index, property)) {
                    /* convert the fast array to normal array */
                convertToArray:
                    if (convertFastArrayToArray(context, p))
                        return -1;
                    goto genericArray;
                }
            } else if (JS_AtomIsArrayIndex(context, &index, property)) {
                JSProperty *plen;
                JSShapeProperty *pslen;
            genericArray:
                /* update the length field */
                if (!p->extensible)
                    goto notExtensible;
                plen = &p->property[0];
                context->ToUint32(&length, plen->u.value);
                if ((index + 1) > length) {
                    pslen = getShapeProperty(p->shape);
                    if (unlikely(!(pslen->flags & JS_PROP_WRITABLE)))
                        return context->ThrowTypeErrorReadOnly(flags, JS_ATOM_length);
                    /* XXX: should update the length after defining
                       the property */
                    length = index + 1;
                    set_value(context, &plen->u.value, context->NewUint32(length));
                }
            }
        } else if (p->class_id >= JS_CLASS_UINT8C_ARRAY &&
                   p->class_id <= JS_CLASS_FLOAT64_ARRAY) {
            returnValue = JS_AtomIsNumericIndex(context, property);
            if (returnValue != 0) {
                if (returnValue < 0)
                    return -1;
                return context->ThrowTypeErrorOrFalse(flags, "cannot create numeric index in typed array");
            }
        } else if (!(flags & JS_PROP_NO_EXOTIC)) {
            const JSClassExoticMethods *em = context->runtime->classArray[p->class_id].exotic;
            if (em) {
                if (em->defineOwnProperty) {
                    return em->defineOwnProperty(context, JS_MKPTR(JS_TAG_OBJECT, p),
                                                   property, value, getter, setter, flags);
                }
                returnValue = context->IsExtensible(JS_MKPTR(JS_TAG_OBJECT, p));
                if (returnValue < 0)
                    return -1;
                if (!returnValue)
                    goto notExtensible;
            }
        }
    }

    if (!p->extensible) {
    notExtensible:
        return context->ThrowTypeErrorOrFalse(flags, "object is not extensible");
    }

    variableReference = NULL;
    deleteObject = NULL;
    if (flags & (JS_PROP_HAS_GET | JS_PROP_HAS_SET)) {
        propertyFlags = (flags & (JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE)) |
            JS_PROP_GETSET;
    } else {
        propertyFlags = flags & JS_PROP_C_W_E;
        if (p->class_id == JS_CLASS_GLOBAL_OBJECT) {
            JSObject *p1 = JS_VALUE_GET_OBJ(p->u.globalObject.uninitializedVariables);
            JSShapeProperty *prs1;
            JSProperty *pr1;
            prs1 = findOwnProperty(&pr1, p1, property);
            if (prs1) {
                deleteObject = p1;
                variableReference = pr1->u.variableReference;
                jsRegisterCode(variableReference)->ref_count++;
            } else {
                variableReference = jsCreateVariableReference(context, FALSE);
                if (!variableReference)
                    return -1;
            }
            variableReference->is_const = !(propertyFlags & JS_PROP_WRITABLE);
            propertyFlags |= JS_PROP_VARREF;
        }
    }

    if (flags & (JS_PROP_HAS_GET | JS_PROP_HAS_SET)) {
        /* allocate before to avoid problems in case of memory error */
        getset = (JSPropertyGetSet *)context->Malloc(sizeof(JSPropertyGetSet));
        if (!getset)
            return -1;
    }
    
    propertySlot = addProperty(context, p, property, propertyFlags);
    if (unlikely(!propertySlot)) {
        if (variableReference)
            freeVariableReference(context->runtime, variableReference);
        context->Free(getset);
        return -1;
    }
    if (flags & (JS_PROP_HAS_GET | JS_PROP_HAS_SET)) {
        propertySlot->u.getset = getset; /* fail safe if malloc error */
        getset->getter = NULL;
        if ((flags & JS_PROP_HAS_GET) && JS_IsFunction(context, getter)) {
            getset->getter =
                JS_VALUE_GET_OBJ(context->DupValue(getter));
        }
        getset->setter = NULL;
        if ((flags & JS_PROP_HAS_SET) && JS_IsFunction(context, setter)) {
            getset->setter =
                JS_VALUE_GET_OBJ(context->DupValue(setter));
        }
    } else if (p->class_id == JS_CLASS_GLOBAL_OBJECT) {
        if (deleteObject)
            deleteProperty(context, deleteObject, property);
        propertySlot->u.variableReference = variableReference;
        if (flags & JS_PROP_HAS_VALUE) {
            *variableReference->pvalue = context->DupValue(value);
        } else {
            *variableReference->pvalue = JS_UNDEFINED;
        }
    } else {
        if (flags & JS_PROP_HAS_VALUE) {
            propertySlot->u.value = context->DupValue(value);
        } else {
            propertySlot->u.value = JS_UNDEFINED;
        }
    }
    return TRUE;
}

/* return FALSE if not OK */
BOOL checkDefinePropertyFlags(int propertyFlags, int flags)
{
    BOOL hasAccessor, isGetset;

    if (!(propertyFlags & JS_PROP_CONFIGURABLE)) {
        if ((flags & (JS_PROP_HAS_CONFIGURABLE | JS_PROP_CONFIGURABLE)) ==
            (JS_PROP_HAS_CONFIGURABLE | JS_PROP_CONFIGURABLE)) {
            return FALSE;
        }
        if ((flags & JS_PROP_HAS_ENUMERABLE) &&
            (flags & JS_PROP_ENUMERABLE) != (propertyFlags & JS_PROP_ENUMERABLE))
            return FALSE;
        if (flags & (JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE |
                     JS_PROP_HAS_GET | JS_PROP_HAS_SET)) {
            hasAccessor = ((flags & (JS_PROP_HAS_GET | JS_PROP_HAS_SET)) != 0);
            isGetset = ((propertyFlags & JS_PROP_TMASK) == JS_PROP_GETSET);
            if (hasAccessor != isGetset)
                return FALSE;
            if (!isGetset && !(propertyFlags & JS_PROP_WRITABLE)) {
                /* not writable: cannot set the writable bit */
                if ((flags & (JS_PROP_HAS_WRITABLE | JS_PROP_WRITABLE)) ==
                    (JS_PROP_HAS_WRITABLE | JS_PROP_WRITABLE))
                    return FALSE;
            }
        }
    }
    return TRUE;
}

/* ensure that the shape can be safely modified */
static int jsShapePrepareUpdate(JSContext *context, JSObject *p,
                                   JSShapeProperty **pprs)
{
    JSShape *shape;
    uint32_t index = 0;    /* prevent warning */

    shape = p->shape;
    if (shape->isHashed) {
        if (jsRegisterCode(shape)->ref_count != 1) {
            if (pprs)
                index = *pprs - getShapeProperty(shape);
            /* clone the shape (the resulting one is no longer hashed) */
            shape = jsCloneShape(context, shape);
            if (!shape)
                return -1;
            context->runtime->FreeShape(p->shape);
            p->shape = shape;
            if (pprs)
                *pprs = getShapeProperty(shape) + index;
        } else {
            context->runtime->ShapeHashUnlink(shape);
            shape->isHashed = FALSE;
        }
    }
    return 0;
}

static int jsUpdatePropertyFlags(JSContext *context, JSObject *p,
                                    JSShapeProperty **pprs, int flags)
{
    if (flags != (*pprs)->flags) {
        if (jsShapePrepareUpdate(context, p, pprs))
            return -1;
        (*pprs)->flags = flags;
    }
    return 0;
}

/* allowed flags:
   JS_PROP_CONFIGURABLE, JS_PROP_WRITABLE, JS_PROP_ENUMERABLE
   JS_PROP_HAS_GET, JS_PROP_HAS_SET, JS_PROP_HAS_VALUE,
   JS_PROP_HAS_CONFIGURABLE, JS_PROP_HAS_WRITABLE, JS_PROP_HAS_ENUMERABLE,
   JS_PROP_THROW, JS_PROP_NO_EXOTIC.
   If JS_PROP_THROW is set, return an exception instead of FALSE.
   if JS_PROP_NO_EXOTIC is set, do not call the exotic
   define_own_property callback.
   return -1 (exception), FALSE or TRUE.
*/
int JSContext::DefineProperty(JSValueConst this_obj, JSAtom property, JSValueConst value, JSValueConst getter, JSValueConst setter, int flags)
{
    JSContext *context = this;
    JSObject *p;
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;
    int mask, result;

    if (this_obj.tag() != JS_TAG_OBJECT) {
        context->ThrowTypeErrorNotAnObject();
        return -1;
    }
    p = JS_VALUE_GET_OBJ(this_obj);

 redoPropertyUpdate:
    shapeProperty = findOwnProperty(&propertySlot, p, property);
    if (shapeProperty) {
        /* the range of the Array length property is always tested before */
        if ((shapeProperty->flags & JS_PROP_LENGTH) && (flags & JS_PROP_HAS_VALUE)) {
            uint32_t arrayLength;
            if (JS_ToArrayLengthFree(context, &arrayLength,
                                     context->DupValue(value), FALSE)) {
                return -1;
            }
            /* this code relies on the fact that Uint32 are never allocated */
            value = (JSValueConst)context->NewUint32(arrayLength);
            /* prs may have been modified */
            shapeProperty = findOwnProperty(&propertySlot, p, property);
            assert(shapeProperty != NULL);
        }
        /* property already exists */
        if (!checkDefinePropertyFlags(shapeProperty->flags, flags)) {
        notConfigurable:
            return context->ThrowTypeErrorOrFalse(flags, "property is not configurable");
        }

        if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT) {
            /* Instantiate property and retry */
            if (JS_AutoInitProperty(context, p, property, propertySlot, shapeProperty))
                return -1;
            goto redoPropertyUpdate;
        }

        if (flags & (JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE |
                     JS_PROP_HAS_GET | JS_PROP_HAS_SET)) {
            if (flags & (JS_PROP_HAS_GET | JS_PROP_HAS_SET)) {
                JSObject *newGetter, *newSetter;

                if (JS_IsFunction(context, getter)) {
                    newGetter = JS_VALUE_GET_OBJ(getter);
                } else {
                    newGetter = NULL;
                }
                if (JS_IsFunction(context, setter)) {
                    newSetter = JS_VALUE_GET_OBJ(setter);
                } else {
                    newSetter = NULL;
                }

                if ((shapeProperty->flags & JS_PROP_TMASK) != JS_PROP_GETSET) {
                    JSPropertyGetSet *getset;
                    getset = (JSPropertyGetSet *)context->Malloc(sizeof(JSPropertyGetSet));
                    if (!getset)
                        return -1;
                    if (jsShapePrepareUpdate(context, p, &shapeProperty)) {
                        context->Free(getset);
                        return -1;
                    }
                    /* convert to getset */
                    if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF) {
                        if (unlikely(p->class_id == JS_CLASS_GLOBAL_OBJECT)) {
                            if (removeGlobalObjectProperty(context, p, shapeProperty, propertySlot)) {
                                context->Free(getset);
                                return -1;
                            }
                        }
                        freeVariableReference(context->runtime, propertySlot->u.variableReference);
                    } else {
                        context->FreeValue(propertySlot->u.value);
                    }
                    shapeProperty->flags = (shapeProperty->flags &
                                  (JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE)) |
                        JS_PROP_GETSET;
                    propertySlot->u.getset = getset;
                    getset->getter = NULL;
                    getset->setter = NULL;
                } else {
                    if (!(shapeProperty->flags & JS_PROP_CONFIGURABLE)) {
                        if ((flags & JS_PROP_HAS_GET) &&
                            newGetter != propertySlot->u.getset->getter) {
                            goto notConfigurable;
                        }
                        if ((flags & JS_PROP_HAS_SET) &&
                            newSetter != propertySlot->u.getset->setter) {
                            goto notConfigurable;
                        }
                    }
                }
                if (flags & JS_PROP_HAS_GET) {
                    if (propertySlot->u.getset->getter)
                        context->FreeValue(JS_MKPTR(JS_TAG_OBJECT, propertySlot->u.getset->getter));
                    if (newGetter)
                        context->DupValue(getter);
                    propertySlot->u.getset->getter = newGetter;
                }
                if (flags & JS_PROP_HAS_SET) {
                    if (propertySlot->u.getset->setter)
                        context->FreeValue(JS_MKPTR(JS_TAG_OBJECT, propertySlot->u.getset->setter));
                    if (newSetter)
                        context->DupValue(setter);
                    propertySlot->u.getset->setter = newSetter;
                }
            } else {
                if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_GETSET) {
                    /* convert to data descriptor */
                    JSVarRef *variableReference;
                    if (unlikely(p->class_id == JS_CLASS_GLOBAL_OBJECT)) {
                        variableReference = jsGlobalObjectFindUninitializedVariable(context, p, property, FALSE);
                        if (!variableReference)
                            return -1;
                    } else {
                        variableReference = NULL;
                    }
                    if (jsShapePrepareUpdate(context, p, &shapeProperty)) {
                        if (variableReference)
                            freeVariableReference(context->runtime, variableReference);
                        return -1;
                    }
                    if (propertySlot->u.getset->getter)
                        context->FreeValue(JS_MKPTR(JS_TAG_OBJECT, propertySlot->u.getset->getter));
                    if (propertySlot->u.getset->setter)
                        context->FreeValue(JS_MKPTR(JS_TAG_OBJECT, propertySlot->u.getset->setter));
                    context->Free(propertySlot->u.getset);
                    if (variableReference) {
                        shapeProperty->flags = (shapeProperty->flags & ~JS_PROP_TMASK) |
                            JS_PROP_VARREF | JS_PROP_WRITABLE;
                        propertySlot->u.variableReference = variableReference;
                    } else {
                        shapeProperty->flags &= ~(JS_PROP_TMASK | JS_PROP_WRITABLE);
                        propertySlot->u.value = JS_UNDEFINED;
                    }
                } else if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF) {
                    /* Note: JS_PROP_VARREF is always writable */
                } else {
                    if ((shapeProperty->flags & (JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE)) == 0 &&
                        (flags & JS_PROP_HAS_VALUE)) {
                        if (!jsSameValue(context, value, propertySlot->u.value)) {
                            goto notConfigurable;
                        } else {
                            return TRUE;
                        }
                    }
                }
                if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF) {
                    if (flags & JS_PROP_HAS_VALUE) {
                        if (p->class_id == JS_CLASS_MODULE_NS) {
                            /* JS_PROP_WRITABLE is always true for variable
                               references, but they are write protected in module name
                               spaces. */
                            if (!jsSameValue(context, value, *propertySlot->u.variableReference->pvalue))
                                goto notConfigurable;
                        } else {
                            /* update the reference */
                            set_value(context, propertySlot->u.variableReference->pvalue,
                                      context->DupValue(value));
                        }
                    }
                    if ((flags & (JS_PROP_HAS_WRITABLE | JS_PROP_WRITABLE)) == JS_PROP_HAS_WRITABLE) {
                        JSValue val1;
                        if (p->class_id == JS_CLASS_MODULE_NS) {
                            return context->ThrowTypeErrorOrFalse(flags, "module namespace properties have writable = false");
                        }
                        if (jsShapePrepareUpdate(context, p, &shapeProperty))
                            return -1;
                        if (p->class_id == JS_CLASS_GLOBAL_OBJECT) {
                            propertySlot->u.variableReference->is_const = TRUE; /* mark as read-only */
                            shapeProperty->flags &= ~JS_PROP_WRITABLE;
                        } else {
                            /* if writable is set to false, no longer a
                               reference (for mapped arguments) */
                            val1 = context->DupValue(*propertySlot->u.variableReference->pvalue);
                            freeVariableReference(context->runtime, propertySlot->u.variableReference);
                            propertySlot->u.value = val1;
                            shapeProperty->flags &= ~(JS_PROP_TMASK | JS_PROP_WRITABLE);
                        }
                    }
                } else if (shapeProperty->flags & JS_PROP_LENGTH) {
                    if (flags & JS_PROP_HAS_VALUE) {
                        /* Note: no JS code is executable because
                           'val' is guaranted to be a Uint32 */
                        result = setArrayLength(context, p, context->DupValue(value),
                                               flags);
                    } else {
                        result = TRUE;
                    }
                    /* still need to reset the writable flag if
                       needed.  The JS_PROP_LENGTH is kept because the
                       Uint32 test is still done if the length
                       property is read-only. */
                    if ((flags & (JS_PROP_HAS_WRITABLE | JS_PROP_WRITABLE)) ==
                        JS_PROP_HAS_WRITABLE) {
                        shapeProperty = getShapeProperty(p->shape);
                        if (jsUpdatePropertyFlags(context, p, &shapeProperty,
                                                     shapeProperty->flags & ~JS_PROP_WRITABLE))
                            return -1;
                    }
                    return result;
                } else {
                    if (flags & JS_PROP_HAS_VALUE) {
                        context->FreeValue(propertySlot->u.value);
                        propertySlot->u.value = context->DupValue(value);
                    }
                    if (flags & JS_PROP_HAS_WRITABLE) {
                        if (jsUpdatePropertyFlags(context, p, &shapeProperty,
                                                     (shapeProperty->flags & ~JS_PROP_WRITABLE) |
                                                     (flags & JS_PROP_WRITABLE)))
                            return -1;
                    }
                }
            }
        }
        mask = 0;
        if (flags & JS_PROP_HAS_CONFIGURABLE)
            mask |= JS_PROP_CONFIGURABLE;
        if (flags & JS_PROP_HAS_ENUMERABLE)
            mask |= JS_PROP_ENUMERABLE;
        if (jsUpdatePropertyFlags(context, p, &shapeProperty,
                                     (shapeProperty->flags & ~mask) | (flags & mask)))
            return -1;
        return TRUE;
    }

    /* handle modification of fast array elements */
    if (p->fastArray) {
        uint32_t index;
        uint32_t propertyFlags;
        if (p->class_id == JS_CLASS_ARRAY) {
            if (__JS_AtomIsTaggedInt(property)) {
                index = __JS_AtomToUInt32(property);
                if (index < p->u.array.count) {
                    propertyFlags = getPropertyFlags(flags, JS_PROP_C_W_E);
                    if (propertyFlags != JS_PROP_C_W_E)
                        goto convertToSlowArray;
                    if (flags & (JS_PROP_HAS_GET | JS_PROP_HAS_SET)) {
                    convertToSlowArray:
                        if (convertFastArrayToArray(context, p))
                            return -1;
                        else
                            goto redoPropertyUpdate;
                    }
                    if (flags & JS_PROP_HAS_VALUE) {
                        set_value(context, &p->u.array.u.values[index], context->DupValue(value));
                    }
                    return TRUE;
                }
            }
        } else if (p->class_id >= JS_CLASS_UINT8C_ARRAY &&
                   p->class_id <= JS_CLASS_FLOAT64_ARRAY) {
            JSValue number;
            int returnValue, expectedPropertyFlags;

            if (!__JS_AtomIsTaggedInt(property)) {
                /* slow path with to handle all numeric indexes */
                number = JS_AtomIsNumericIndex1(context, property);
                if (JS_IsUndefined(number))
                    goto typedArrayDone;
                if (JS_IsException(number))
                    return -1;
                returnValue = JS_NumberIsInteger(context, number);
                if (returnValue < 0) {
                    context->FreeValue(number);
                    return -1;
                }
                if (!returnValue) {
                    context->FreeValue(number);
                    return context->ThrowTypeErrorOrFalse(flags, "non integer index in typed array");
                }
                returnValue = JS_NumberIsNegativeOrMinusZero(context, number);
                context->FreeValue(number);
                if (returnValue) {
                    return context->ThrowTypeErrorOrFalse(flags, "negative index in typed array");
                }
                if (!__JS_AtomIsTaggedInt(property))
                    goto typedArrayOob;
            }
            index = __JS_AtomToUInt32(property);
            /* if the typed array is detached, p->u.array.count = 0 */
            if (index >= p->u.array.count) {
            typedArrayOob:
                return context->ThrowTypeErrorOrFalse(flags, "out-of-bound index in typed array");
            }
            expectedPropertyFlags = JS_PROP_ENUMERABLE;
            if (!p->u.typedArray->immutable)
                expectedPropertyFlags |= JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE;
            propertyFlags = getPropertyFlags(flags, expectedPropertyFlags);
            if (flags & (JS_PROP_HAS_GET | JS_PROP_HAS_SET) ||
                propertyFlags != expectedPropertyFlags) {
                return context->ThrowTypeErrorOrFalse(flags, "invalid descriptor flags");
            }
            if (flags & JS_PROP_HAS_VALUE) {
                if (p->u.typedArray->immutable) {
                    JSValue currentValue;
                    int result;
                    currentValue = JS_GetPropertyValue(context, this_obj, context->NewInt32(index));
                    if (JS_IsException(currentValue))
                        return -1;
                    result = jsSameValue(context, value, currentValue);
                    context->FreeValue(currentValue);
                    if (!result)
                        goto notConfigurable;
                } else {
                    return JS_SetPropertyValue(context, this_obj, context->NewInt32(index), context->DupValue(value), flags);
                }
            }
            return TRUE;
        typedArrayDone: ;
        }
    }

    return JS_CreateProperty(context, p, property, value, getter, setter, flags);
}

static int JS_DefineAutoInitProperty(JSContext *context, JSValueConst this_obj,
                                     JSAtom property, JSAutoInitIDEnum id,
                                     void *opaque, int flags)
{
    JSObject *p;
    JSProperty *propertySlot;
    JSPropertyAutoInit *initialize;
    
    if (this_obj.tag() != JS_TAG_OBJECT)
        return FALSE;

    p = JS_VALUE_GET_OBJ(this_obj);

    if (findOwnProperty(&propertySlot, p, property)) {
        /* property already exists */
        char buf1[ATOM_GET_STR_BUF_SIZE];
        context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL,
                           "JS_DefineAutoInitProperty: property '%s' already exists",
                           JS_AtomGetStr(context, buf1, sizeof(buf1), property));
        return -1;
    }

    initialize = (JSPropertyAutoInit *)context->Malloc(sizeof(*initialize));
    if (!initialize)
        return -1;
    /* Specialized CreateProperty */
    propertySlot = addProperty(context, p, property, (flags & JS_PROP_C_W_E) | JS_PROP_AUTOINIT);
    if (unlikely(!propertySlot))
        return -1;
    propertySlot->u.initialize = initialize;
    initialize->realmAndId = (uintptr_t)context->DupContext();
    assert((initialize->realmAndId & 3) == 0);
    assert((int)id <= 3);
    initialize->realmAndId |= (int)id;
    initialize->opaque = opaque;
    return TRUE;
}

/* shortcut to add or redefine a new property value */
/* XXX: rename to JS_DefinePropertyValue ?  */
int JS_DefinePropertyValueC(JSContext *context, JSValueConst this_obj,
                            JSAtom property, JSValueConst  value, int flags)
{
    return context->DefineProperty(this_obj, property, value, JS_UNDEFINED, JS_UNDEFINED,
                            flags | JS_PROP_HAS_VALUE | JS_PROP_HAS_CONFIGURABLE | JS_PROP_HAS_WRITABLE | JS_PROP_HAS_ENUMERABLE);
}

/* shortcut to add or redefine a new property value */
/* XXX: rename to JS_DefinePropertyValueFree ?  */
int JSContext::DefinePropertyValue(JSValueConst this_obj, JSAtom property, JSValue value, int flags)
{
    JSContext *context = this;
    int returnValue;
    returnValue = JS_DefinePropertyValueC(context, this_obj, property, value, flags);
    context->FreeValue(value);
    return returnValue;
}

int JS_DefinePropertyValueValue(JSContext *context, JSValueConst this_obj,
                                JSValue property, JSValue value, int flags)
{
    JSAtom atom;
    int returnValue;
    atom = context->ValueToAtom(property);
    context->FreeValue(property);
    if (unlikely(atom == JS_ATOM_NULL)) {
        context->FreeValue(value);
        return -1;
    }
    returnValue = context->DefinePropertyValue(this_obj, atom, value, flags);
    context->FreeAtom(atom);
    return returnValue;
}

int JSContext::DefinePropertyValueUint32(JSValueConst this_obj, uint32_t index, JSValue value, int flags)
{
    JSContext *context = this;
    return JS_DefinePropertyValueValue(context, this_obj, context->NewUint32(index),
                                       value, flags);
}

int JS_DefinePropertyValueInt64(JSContext *context, JSValueConst this_obj,
                                int64_t index, JSValue value, int flags)
{
    return JS_DefinePropertyValueValue(context, this_obj, context->NewInt64(index),
                                       value, flags);
}

int JSContext::DefinePropertyValueStr(JSValueConst this_obj, CString property, JSValue value, int flags)
{
    JSContext *context = this;
    JSAtom atom;
    int returnValue;
    atom = context->NewAtom(property);
    if (atom == JS_ATOM_NULL) {
        context->FreeValue(value);
        return -1;
    }
    returnValue = context->DefinePropertyValue(this_obj, atom, value, flags);
    context->FreeAtom(atom);
    return returnValue;
}

/* shortcut to add getter & setter */
int JSContext::DefinePropertyGetSet(JSValueConst this_obj, JSAtom property, JSValue getter, JSValue setter, int flags)
{
    JSContext *context = this;
    int returnValue;
    returnValue = context->DefineProperty(this_obj, property, JS_UNDEFINED, getter, setter,
                            flags | JS_PROP_HAS_GET | JS_PROP_HAS_SET |
                            JS_PROP_HAS_CONFIGURABLE | JS_PROP_HAS_ENUMERABLE);
    context->FreeValue(getter);
    context->FreeValue(setter);
    return returnValue;
}

int JS_CreateDataPropertyUint32(JSContext *context, JSValueConst this_obj,
                                       int64_t index, JSValue value, int flags)
{
    return JS_DefinePropertyValueValue(context, this_obj, context->NewInt64(index),
                                       value, flags | JS_PROP_CONFIGURABLE |
                                       JS_PROP_ENUMERABLE | JS_PROP_WRITABLE);
}


/* return TRUE if 'obj' has a non empty 'name' string */
static BOOL jsObjectHasName(JSContext *context, JSValueConst object)
{
    JSProperty *propertySlot;
    JSShapeProperty *shapeProperty;
    JSValueConst value;
    JSString *p;

    shapeProperty = findOwnProperty(&propertySlot, JS_VALUE_GET_OBJ(object), JS_ATOM_name);
    if (!shapeProperty)
        return FALSE;
    if ((shapeProperty->flags & JS_PROP_TMASK) != JS_PROP_NORMAL)
        return TRUE;
    value = propertySlot->u.value;
    if (value.tag() != JS_TAG_STRING)
        return TRUE;
    p = JS_VALUE_GET_STRING(value);
    return (p->length != 0);
}

static int JS_DefineObjectName(JSContext *context, JSValueConst object,
                               JSAtom name, int flags)
{
    if (name != JS_ATOM_NULL
    &&  JS_IsObject(object)
    &&  !jsObjectHasName(context, object)
    &&  context->DefinePropertyValue(object, JS_ATOM_name, context->AtomToString(name), flags) < 0) {
        return -1;
    }
    return 0;
}

static int JS_DefineObjectNameComputed(JSContext *context, JSValueConst object,
                                       JSValueConst str, int flags)
{
    if (JS_IsObject(object) &&
        !jsObjectHasName(context, object)) {
        JSAtom property;
        JSValue nameString;
        property = context->ValueToAtom(str);
        if (property == JS_ATOM_NULL)
            return -1;
        nameString = jsGetFunctionName(context, property);
        context->FreeAtom(property);
        if (JS_IsException(nameString))
            return -1;
        if (context->DefinePropertyValue(object, JS_ATOM_name, nameString, flags) < 0)
            return -1;
    }
    return 0;
}

#define DEFINE_GLOBAL_LEX_VAR (1 << 7)
#define DEFINE_GLOBAL_FUNC_VAR (1 << 6)

JSValue JSContext::ThrowSyntaxErrorVarRedeclaration(JSAtom property)
{
    JSContext *context = this;
    return context->ThrowSyntaxErrorAtom("redeclaration of '%s'", property);
}

/* flags is 0, DEFINE_GLOBAL_LEX_VAR or DEFINE_GLOBAL_FUNC_VAR */
/* XXX: could support exotic global object. */
static int JS_CheckDefineGlobalVar(JSContext *context, JSAtom property, int flags)
{
    JSObject *p;
    JSShapeProperty *shapeProperty;

    p = JS_VALUE_GET_OBJ(context->globalObject);
    shapeProperty = findOwnProperty1(p, property);
    /* XXX: should handle JS_PROP_AUTOINIT */
    if (flags & DEFINE_GLOBAL_LEX_VAR) {
        if (shapeProperty && !(shapeProperty->flags & JS_PROP_CONFIGURABLE))
            goto failRedeclaration;
    } else {
        if (!shapeProperty && !p->extensible)
            goto defineError;
        if (flags & DEFINE_GLOBAL_FUNC_VAR) {
            if (shapeProperty) {
                if (!(shapeProperty->flags & JS_PROP_CONFIGURABLE) &&
                    ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_GETSET ||
                     ((shapeProperty->flags & (JS_PROP_WRITABLE | JS_PROP_ENUMERABLE)) !=
                      (JS_PROP_WRITABLE | JS_PROP_ENUMERABLE)))) {
                defineError:
                    context->ThrowTypeErrorAtom("cannot define variable '%s'",
                                          property);
                    return -1;
                }
            }
        }
    }
    /* check if there already is a lexical declaration */
    p = JS_VALUE_GET_OBJ(context->globalVariableObject);
    shapeProperty = findOwnProperty1(p, property);
    if (shapeProperty) {
    failRedeclaration:
        context->ThrowSyntaxErrorVarRedeclaration(property);
        return -1;
    }
    return 0;
}

/* construct a reference to a global variable */
static int JS_GetGlobalVarRef(JSContext *context, JSAtom property, JSValue *stackPointer)
{
    JSObject *p;
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;

    /* no exotic behavior is possible in global_var_obj */
    p = JS_VALUE_GET_OBJ(context->globalVariableObject);
    shapeProperty = findOwnProperty(&propertySlot, p, property);
    if (shapeProperty) {
        /* XXX: conformance: do these tests in
           OP_put_var_ref/OP_get_var_ref ? */
        if (unlikely(JS_IsUninitialized(*propertySlot->u.variableReference->pvalue))) {
            context->ThrowReferenceErrorUninitialized(shapeProperty->atom);
            return -1;
        }
        if (unlikely(!(shapeProperty->flags & JS_PROP_WRITABLE))) {
            return context->ThrowTypeErrorReadOnly(JS_PROP_THROW, property);
        }
        stackPointer[0] = context->DupValue(context->globalVariableObject);
    } else {
        int returnValue;
        returnValue = context->HasProperty(context->globalObject, property);
        if (returnValue < 0)
            return -1;
        if (returnValue) {
            stackPointer[0] = context->DupValue(context->globalObject);
        } else {
            stackPointer[0] = JS_UNDEFINED;
        }
    }
    stackPointer[1] = context->AtomToValue(property);
    return 0;
}

/* return -1, FALSE or TRUE */
static int JS_DeleteGlobalVar(JSContext *context, JSAtom property)
{
    JSObject *p;
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;
    int returnValue;

    /* 9.1.1.4.7 DeleteBinding ( N ) */
    p = JS_VALUE_GET_OBJ(context->globalVariableObject);
    shapeProperty = findOwnProperty(&propertySlot, p, property);
    if (shapeProperty)
        return FALSE; /* lexical variables cannot be deleted */
    returnValue = context->HasProperty(context->globalObject, property);
    if (returnValue < 0)
        return -1;
    if (returnValue) {
        return context->DeleteProperty(context->globalObject, property, 0);
    } else {
        return TRUE;
    }
}

/* return -1, FALSE or TRUE. return FALSE if not configurable or
   invalid object. return -1 in case of exception.
   flags can be 0, JS_PROP_THROW or JS_PROP_THROW_STRICT */
int JSContext::DeleteProperty(JSValueConst object, JSAtom property, int flags)
{
    JSContext *context = this;
    JSValue obj1;
    JSObject *p;
    int result;

    obj1 = context->ToObject(object);
    if (JS_IsException(obj1))
        return -1;
    p = JS_VALUE_GET_OBJ(obj1);
    result = deleteProperty(context, p, property);
    context->FreeValue(obj1);
    if (result != FALSE)
        return result;
    if ((flags & JS_PROP_THROW) ||
        ((flags & JS_PROP_THROW_STRICT) && isStrictMode(context))) {
        context->ThrowTypeError("could not delete property");
        return -1;
    }
    return FALSE;
}

int JS_DeletePropertyInt64(JSContext *context, JSValueConst object, int64_t index, int flags)
{
    JSAtom property;
    int result;

    if ((uint64_t)index <= JS_ATOM_MAX_INT) {
        /* fast path for fast arrays */
        return context->DeleteProperty(object, __JS_AtomFromUInt32(index), flags);
    }
    property = JS_NewAtomInt64(context, index);
    if (property == JS_ATOM_NULL)
        return -1;
    result = context->DeleteProperty(object, property, flags);
    context->FreeAtom(property);
    return result;
}

BOOL JS_IsFunction(JSContext *context, JSValueConst value)
{
    JSObject *p;
    if (value.tag() != JS_TAG_OBJECT)
        return FALSE;
    p = JS_VALUE_GET_OBJ(value);
    switch(p->class_id) {
    case JS_CLASS_BYTECODE_FUNCTION:
        return TRUE;
    case JS_CLASS_PROXY:
        return p->u.proxyData->isFunction;
    default:
        return (context->runtime->classArray[p->class_id].call != NULL);
    }
}

BOOL JS_IsCFunction(JSContext *context, JSValueConst value, JSCFunction *func, int magic)
{
    JSObject *p;
    if (value.tag() != JS_TAG_OBJECT)
        return FALSE;
    p = JS_VALUE_GET_OBJ(value);
    if (p->class_id == JS_CLASS_C_FUNCTION)
        return (p->u.cfunc.cFunction.generic == func && p->u.cfunc.magic == magic);
    else
        return FALSE;
}

BOOL JS_IsConstructor(JSContext *context, JSValueConst value)
{
    JSObject *p;
    if (value.tag() != JS_TAG_OBJECT)
        return FALSE;
    p = JS_VALUE_GET_OBJ(value);
    return p->is_constructor;
}

BOOL JSContext::SetConstructorBit(JSValueConst functionObject, BOOL value)
{
    JSObject *p;
    if (functionObject.tag() != JS_TAG_OBJECT)
        return FALSE;
    p = JS_VALUE_GET_OBJ(functionObject);
    p->is_constructor = value;
    return TRUE;
}

BOOL JSContext::IsError(JSValueConst value)
{
    JSObject *p;
    if (value.tag() != JS_TAG_OBJECT)
        return FALSE;
    p = JS_VALUE_GET_OBJ(value);
    return (p->class_id == JS_CLASS_ERROR);
}

/* must be called after JS_Throw() */
void JSContext::SetUncatchableException(BOOL flag)
{
    JSContext *context = this;
    context->runtime->currentExceptionIsUncatchable = flag;
}

void JS_SetOpaque(JSValue object, void *opaque)
{
   JSObject *p;
    if (object.tag() == JS_TAG_OBJECT) {
        p = JS_VALUE_GET_OBJ(object);
        p->u.opaque = opaque;
    }
}

/* return NULL if not an object of class class_id */
void *JS_GetOpaque(JSValueConst object, JSClassID class_id)
{
    JSObject *p;
    if (object.tag() != JS_TAG_OBJECT)
        return NULL;
    p = JS_VALUE_GET_OBJ(object);
    if (p->class_id != class_id)
        return NULL;
    return p->u.opaque;
}

void *JSContext::GetOpaque2(JSValueConst object, JSClassID class_id)
{
    JSContext *context = this;
    void *p = JS_GetOpaque(object, class_id);
    if (unlikely(!p)) {
        context->ThrowTypeErrorInvalidClass(class_id);
    }
    return p;
}

void *JS_GetAnyOpaque(JSValueConst object, JSClassID *class_id)
{
    JSObject *p;
    if (object.tag() != JS_TAG_OBJECT) {
        *class_id = 0;
        return NULL;
    }
    p = JS_VALUE_GET_OBJ(object);
    *class_id = p->class_id;
    return p->u.opaque;
}

JSValue JS_ToPrimitiveFree(JSContext *context, JSValue value, int hint)
{
    int i;
    BOOL forceOrdinary;

    JSAtom method_name;
    JSValue method, returnValue;
    if (value.tag() != JS_TAG_OBJECT)
        return value;
    forceOrdinary = hint & JS_HINT_FORCE_ORDINARY;
    hint &= ~JS_HINT_FORCE_ORDINARY;
    if (!forceOrdinary) {
        method = context->GetProperty(value, JS_ATOM_Symbol_toPrimitive);
        if (JS_IsException(method))
            goto exception;
        /* ECMA says *If exoticToPrim is not undefined* but tests in
           test262 use null as a non callable converter */
        if (!JS_IsUndefined(method) && !JS_IsNull(method)) {
            JSAtom atom;
            JSValue argument;
            switch(hint) {
            case JS_HINT_STRING:
                atom = JS_ATOM_string;
                break;
            case JS_HINT_NUMBER:
                atom = JS_ATOM_number;
                break;
            default:
            case JS_HINT_NONE:
                atom = JS_ATOM_default;
                break;
            }
            argument = context->AtomToString(atom);
            returnValue = JS_CallFree(context, method, value, 1, (JSValueConst *)&argument);
            context->FreeValue(argument);
            if (JS_IsException(returnValue))
                goto exception;
            context->FreeValue(value);
            if (returnValue.tag() != JS_TAG_OBJECT)
                return returnValue;
            context->FreeValue(returnValue);
            return context->ThrowTypeError("toPrimitive");
        }
    }
    if (hint != JS_HINT_STRING)
        hint = JS_HINT_NUMBER;
    for(i = 0; i < 2; i++) {
        if ((i ^ hint) == 0) {
            method_name = JS_ATOM_toString;
        } else {
            method_name = JS_ATOM_valueOf;
        }
        method = context->GetProperty(value, method_name);
        if (JS_IsException(method))
            goto exception;
        if (JS_IsFunction(context, method)) {
            returnValue = JS_CallFree(context, method, value, 0, NULL);
            if (JS_IsException(returnValue))
                goto exception;
            if (returnValue.tag() != JS_TAG_OBJECT) {
                context->FreeValue(value);
                return returnValue;
            }
            context->FreeValue(returnValue);
        } else {
            context->FreeValue(method);
        }
    }
    context->ThrowTypeError("toPrimitive");
exception:
    context->FreeValue(value);
    return JS_EXCEPTION;
}

JSValue JSContext::ToPrimitive(JSValueConst value, int hint)
{
    JSContext *context = this;
    return JS_ToPrimitiveFree(context, context->DupValue(value), hint);
}

void JSContext::SetIsHTMLDDA(JSValueConst object)
{
    JSObject *p;
    if (object.tag() != JS_TAG_OBJECT)
        return;
    p = JS_VALUE_GET_OBJ(object);
    p->is_HTMLDDA = TRUE;
}

static inline BOOL JS_IsHTMLDDA(JSContext *context, JSValueConst object)
{
    JSObject *p;
    if (object.tag() != JS_TAG_OBJECT)
        return FALSE;
    p = JS_VALUE_GET_OBJ(object);
    return p->is_HTMLDDA;
}

int JS_ToBoolFree(JSContext *context, JSValue value)
{
    uint32_t tag = value.tag();
    switch((int)(tag)) {
    case JS_TAG_INT:
        return value.as_int() != 0;
    case JS_TAG_BOOL:
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED:
        return value.as_int();
    case JS_TAG_EXCEPTION:
        return -1;
    case JS_TAG_STRING:
        {
            BOOL returnValue = JS_VALUE_GET_STRING(value)->length != 0;
            context->FreeValue(value);
            return returnValue;
        }
    case JS_TAG_STRING_ROPE:
        {
            BOOL returnValue = JS_VALUE_GET_STRING_ROPE(value)->length != 0;
            context->FreeValue(value);
            return returnValue;
        }
    case JS_TAG_SHORT_BIG_INT:
        return value.asShortBigInt() != 0;
    case JS_TAG_BIG_INT:
        {
            JSBigInt *p = (JSBigInt *)value.asPointer();
            BOOL returnValue;
            int i;
            
            /* fail safe: we assume it is not necessarily
               normalized. Beginning from the MSB ensures that the
               test is fast. */
            returnValue = FALSE;
            for(i = p->length - 1; i >= 0; i--) {
                if (p->tab[i] != 0) {
                    returnValue = TRUE;
                    break;
                }
            }
            context->FreeValue(value);
            return returnValue;
        }
    case JS_TAG_OBJECT:
        {
            JSObject *p = JS_VALUE_GET_OBJ(value);
            BOOL returnValue;
            returnValue = !p->is_HTMLDDA;
            context->FreeValue(value);
            return returnValue;
        }
        break;
    default:
        if (JS_TAG_IS_FLOAT64(tag)) {
            double d = value.asFloat64();
            return !isnan(d) && d != 0;
        } else {
            context->FreeValue(value);
            return TRUE;
        }
    }
}

int JSContext::ToBool(JSValueConst value)
{
    JSContext *context = this;
    return JS_ToBoolFree(context, context->DupValue(value));
}

int skipSpaces(const char *programCounter)
{
    const uint8_t *p, *p_next, *pStart;
    uint32_t c;

    p = pStart = (const uint8_t *)programCounter;
    for (;;) {
        c = *p;
        if (c < 128) {
            if (!((c >= 0x09 && c <= 0x0d) || (c == 0x20)))
                break;
            p++;
        } else {
            c = unicodeFromUtf8(p, UTF8_CHAR_LEN_MAX, &p_next);
            if (!lreIsSpace(c))
                break;
            p = p_next;
        }
    }
    return p - pStart;
}

static inline int toDigit(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    else if (c >= 'A' && c <= 'Z')
        return c - 'A' + 10;
    else if (c >= 'a' && c <= 'z')
        return c - 'a' + 10;
    else
        return 36;
}
