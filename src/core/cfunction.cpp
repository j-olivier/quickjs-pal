/*
 * QuickJS Javascript Engine
 *
 * C functions and objects
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/*******************************************************************/
/* runtime functions & objects */


int checkFunction(JSContext *context, JSValueConst object)
{
    if (likely(JS_IsFunction(context, object)))
        return 0;
    context->ThrowTypeError("not a function");
    return -1;
}

int checkExceptionFree(JSContext *context, JSValue object)
{
    context->FreeValue(object);
    return JS_IsException(object);
}

static JSAtom findAtom(JSContext *context, CString name)
{
    JSAtom atom;
    int length;

    if (name.length > 0 && name.p[0] == '[') {
        const char *np = name.p + 1;
        length = name.length - 2;
        /* We assume 8 bit non null strings, which is the case for these
           symbols */
        for(atom = JS_ATOM_Symbol_toPrimitive; atom < JS_ATOM_END; atom++) {
            JSAtomStruct *p = context->runtime->atomArray[atom];
            JSString *str = p;
            if (str->length == length && !memcmp(str->u.str8, np, length))
                return context->DupAtom(atom);
        }
        context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "find_atom: symbol name not found");
        return JS_ATOM_NULL;
    } else {
        atom = context->NewAtom(name);
    }
    return atom;
}

JSValue JS_NewObjectProtoList(JSContext *context, JSValueConst prototype,
                                     const JSCFunctionListEntry *fields, int nFields)
{
    JSValue object;
    object = JS_NewObjectProtoClassAlloc(context, prototype, JS_CLASS_OBJECT, nFields);
    if (JS_IsException(object))
        return object;
    if (context->SetPropertyFunctionList(object, fields, nFields)) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    return object;
}

static JSValue JS_InstantiateFunctionListItem2(JSContext *context, JSObject *p,
                                               JSAtom atom, void *opaque)
{
    const JSCFunctionListEntry *e = (const JSCFunctionListEntry *)opaque;
    JSValue value, prototype;

    switch(e->def_type) {
    case JS_DEF_CFUNC:
        value = context->NewCFunction2(e->u.func.cfunc.generic,
                               e->name, e->u.func.length, (JSCFunctionEnum)e->u.func.cproto, e->magic);
        break;
    case JS_DEF_PROP_STRING:
        value = context->NewAtomString(e->u.str);
        break;
    case JS_DEF_OBJECT:
        /* XXX: could add a flag */
        if (atom == JS_ATOM_Symbol_unscopables)
            prototype = JS_NULL;
        else
            prototype = context->classPrototype[JS_CLASS_OBJECT];
        value = JS_NewObjectProtoList(context, prototype,
                                    e->u.prop_list.tab, e->u.prop_list.length);
        break;
    default:
        return context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "JS_InstantiateFunctionListItem2: unhandled def_type");
    }
    return value;
}

static int JS_InstantiateFunctionListItem(JSContext *context, JSValueConst object,
                                          JSAtom atom,
                                          const JSCFunctionListEntry *e)
{
    JSValue value;
    int propertyFlags = e->propertyFlags;

    switch(e->def_type) {
    case JS_DEF_ALIAS: /* using autoinit for aliases is not safe */
        {
            JSAtom atom1 = findAtom(context, e->u.alias.name);
            switch (e->u.alias.base) {
            case -1:
                value = context->GetProperty(object, atom1);
                break;
            case 0:
                value = context->GetProperty(context->globalObject, atom1);
                break;
            case 1:
                value = context->GetProperty(context->classPrototype[JS_CLASS_ARRAY], atom1);
                break;
            default:
                context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "JS_InstantiateFunctionListItem: unhandled u.alias.base");
                value = JS_EXCEPTION;
                break;
            }
            context->FreeAtom(atom1);
            if (JS_IsException(value))
                return -1;
            if (atom == JS_ATOM_Symbol_toPrimitive) {
                /* Symbol.toPrimitive functions are not writable */
                propertyFlags = JS_PROP_CONFIGURABLE;
            } else if (atom == JS_ATOM_Symbol_hasInstance) {
                /* Function.prototype[Symbol.hasInstance] is not writable nor configurable */
                propertyFlags = 0;
            }
        }
        break;
    case JS_DEF_CFUNC:
        if (atom == JS_ATOM_Symbol_toPrimitive) {
            /* Symbol.toPrimitive functions are not writable */
            propertyFlags = JS_PROP_CONFIGURABLE;
        } else if (atom == JS_ATOM_Symbol_hasInstance) {
            /* Function.prototype[Symbol.hasInstance] is not writable nor configurable */
            propertyFlags = 0;
        }
        if (JS_DefineAutoInitProperty(context, object, atom, JSAutoInitIDEnum::JS_AUTOINIT_ID_PROP,
                                      (void *)e, propertyFlags) < 0)
            return -1;
        return 0;
    case JS_DEF_CGETSET: /* XXX: use autoinit again ? */
    case JS_DEF_CGETSET_MAGIC:
        {
            JSValue getter, setter;
            char buffer[64];

            getter = JS_UNDEFINED;
            if (e->u.getset.get.generic) {
                int n = snprintf(buffer, sizeof(buffer), "get %.*s", (int)e->name.length, e->name.p);
                if (n >= (int)sizeof(buffer)) n = sizeof(buffer) - 1;
                getter = context->NewCFunction2(e->u.getset.get.generic,
                                          CString(buffer, n), 0, e->def_type == JS_DEF_CGETSET_MAGIC ? JS_CFUNC_getter_magic : JS_CFUNC_getter,
                                          e->magic);
                if (JS_IsException(getter))
                    return -1;
            }
            setter = JS_UNDEFINED;
            if (e->u.getset.set.generic) {
                int n = snprintf(buffer, sizeof(buffer), "set %.*s", (int)e->name.length, e->name.p);
                if (n >= (int)sizeof(buffer)) n = sizeof(buffer) - 1;
                setter = context->NewCFunction2(e->u.getset.set.generic,
                                          CString(buffer, n), 1, e->def_type == JS_DEF_CGETSET_MAGIC ? JS_CFUNC_setter_magic : JS_CFUNC_setter,
                                          e->magic);
                if (JS_IsException(setter)) {
                    context->FreeValue(getter);
                    return -1;
                }
            }
            if (context->DefinePropertyGetSet(object, atom, getter, setter, propertyFlags) < 0)
                return -1;
            return 0;
        }
        break;
    case JS_DEF_PROP_INT32:
        value = context->NewInt32(e->u.i32);
        break;
    case JS_DEF_PROP_INT64:
        value = context->NewInt64(e->u.i64);
        break;
    case JS_DEF_PROP_DOUBLE:
        value = __JS_NewFloat64(context, e->u.f64);
        break;
    case JS_DEF_PROP_UNDEFINED:
        value = JS_UNDEFINED;
        break;
    case JS_DEF_PROP_ATOM:
        value = context->AtomToValue(e->u.i32);
        break;
    case JS_DEF_PROP_BOOL:
        value = context->NewBool(e->u.i32);
        break;
    case JS_DEF_PROP_STRING:
    case JS_DEF_OBJECT:
        if (JS_DefineAutoInitProperty(context, object, atom, JSAutoInitIDEnum::JS_AUTOINIT_ID_PROP,
                                      (void *)e, propertyFlags) < 0)
            return -1;
        return 0;
    default:
        context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "JS_InstantiateFunctionListItem: unhandled def_type");
        return -1;
    }
    if (context->DefinePropertyValue(object, atom, value, propertyFlags) < 0)
        return -1;
    return 0;
}

int JSContext::SetPropertyFunctionList(JSValueConst object, const JSCFunctionListEntry *tab, int length)
{
    JSContext *context = this;
    int i, returnValue;

    for (i = 0; i < length; i++) {
        const JSCFunctionListEntry *e = &tab[i];
        JSAtom atom = findAtom(context, e->name);
        if (atom == JS_ATOM_NULL)
            return -1;
        returnValue = JS_InstantiateFunctionListItem(context, object, atom, e);
        context->FreeAtom(atom);
        if (returnValue)
            return -1;
    }
    return 0;
}

int JSContext::AddModuleExportList(JSModuleDef *m, const JSCFunctionListEntry *tab, int length)
{
    JSContext *context = this;
    int i;
    for(i = 0; i < length; i++) {
        if (context->AddModuleExport(m, tab[i].name))
            return -1;
    }
    return 0;
}

int JSContext::SetModuleExportList(JSModuleDef *m, const JSCFunctionListEntry *tab, int length)
{
    JSContext *context = this;
    int i;
    JSValue value;

    for(i = 0; i < length; i++) {
        const JSCFunctionListEntry *e = &tab[i];
        switch(e->def_type) {
        case JS_DEF_CFUNC:
            value = context->NewCFunction2(e->u.func.cfunc.generic,
                                   e->name, e->u.func.length, (JSCFunctionEnum)e->u.func.cproto, e->magic);
            break;
        case JS_DEF_PROP_STRING:
            value = context->NewString(e->u.str);
            break;
        case JS_DEF_PROP_INT32:
            value = context->NewInt32(e->u.i32);
            break;
        case JS_DEF_PROP_INT64:
            value = context->NewInt64(e->u.i64);
            break;
        case JS_DEF_PROP_DOUBLE:
            value = __JS_NewFloat64(context, e->u.f64);
            break;
        case JS_DEF_OBJECT:
            value = JS_NewObjectProtoList(context, context->classPrototype[JS_CLASS_OBJECT],
                                        e->u.prop_list.tab, e->u.prop_list.length);
            break;
        default:
            context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "JS_SetModuleExportList: unhandled def_type");
            return -1;
        }
        if (context->SetModuleExport(m, e->name, value))
            return -1;
    }
    return 0;
}

/* Note: 'func_obj' is not necessarily a constructor */
int JS_SetConstructor2(JSContext *context,
                              JSValueConst functionObject,
                              JSValueConst prototype,
                              int prototypeFlags, int constructorFlags)
{
    if (JS_DefinePropertyValueC(context, functionObject, JS_ATOM_prototype,
                                prototype, prototypeFlags) < 0)
        return -1;
    if (JS_DefinePropertyValueC(context, prototype, JS_ATOM_constructor,
                                functionObject,
                                constructorFlags) < 0)
        return -1;
    setCycleFlag(context, functionObject);
    setCycleFlag(context, prototype);
    return 0;
}

/* return 0 if OK, -1 if exception */
int JSContext::SetConstructor(JSValueConst functionObject, JSValueConst prototype)
{
    JSContext *context = this;
    return JS_SetConstructor2(context, functionObject, prototype,
                              0, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}

/* Return the constructor and. Define it as a global variable unless
   JS_NEW_CTOR_NO_GLOBAL is set. The new class inherit from
   parent_ctor if it is not JS_UNDEFINED. if class_id is != -1,
   class_proto[class_id] is set. */
JSValue JSContext::NewCConstructor(int class_id, CString name, JSCFunction *func, int length, JSCFunctionEnum cproto, int magic, JSValueConst parentConstructor, const JSCFunctionListEntry *constructorFields, int nConstructorFields, const JSCFunctionListEntry *prototypeFields, int nPrototypeFields, int flags)
{
    JSContext *context = this;
    JSValue constructor = JS_UNDEFINED, prototype, parentPrototype;
    int prototypeClassId, prototypeFlags, constructorFlags;

    prototypeFlags = 0;
    if (flags & JS_NEW_CTOR_READONLY) {
        constructorFlags = JS_PROP_CONFIGURABLE;
    } else {
        constructorFlags = JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE;
    }
    
    if (JS_IsUndefined(parentConstructor)) {
        parentPrototype = context->DupValue(context->classPrototype[JS_CLASS_OBJECT]);
        parentConstructor = context->functionPrototype;
    } else {
        parentPrototype = context->GetProperty(parentConstructor, JS_ATOM_prototype);
        if (JS_IsException(parentPrototype))
            return JS_EXCEPTION;
    }
    
    if (flags & JS_NEW_CTOR_PROTO_EXIST) {
        prototype = context->DupValue(context->classPrototype[class_id]);
    } else {
        if (flags & JS_NEW_CTOR_PROTO_CLASS)
            prototypeClassId = class_id;
        else
            prototypeClassId = JS_CLASS_OBJECT;
        /* one additional field: constructor */
        prototype = JS_NewObjectProtoClassAlloc(context, parentPrototype, prototypeClassId,
                                            nPrototypeFields + 1);
        if (JS_IsException(prototype))
            goto fail;
        if (class_id >= 0)
            context->classPrototype[class_id] = context->DupValue(prototype);
    }
    if (context->SetPropertyFunctionList(prototype, prototypeFields, nPrototypeFields))
        goto fail;

    /* additional fields: name, length, prototype */
    constructor = JS_NewCFunction3(context, func, name, length, cproto, magic, parentConstructor,
                            nConstructorFields + 3);
    if (JS_IsException(constructor))
        goto fail;
    if (context->SetPropertyFunctionList(constructor, constructorFields, nConstructorFields))
        goto fail;
    if (!(flags & JS_NEW_CTOR_NO_GLOBAL)) {
        if (context->DefinePropertyValueStr(context->globalObject, name,
                                      context->DupValue(constructor),
                                      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0)
            goto fail;
    }
    JS_SetConstructor2(context, constructor, prototype, prototypeFlags, constructorFlags);

    context->FreeValue(prototype);
    context->FreeValue(parentPrototype);
    return constructor;
 fail:
    context->FreeValue(prototype);
    context->FreeValue(parentPrototype);
    context->FreeValue(constructor);
    return JS_EXCEPTION;
}

JSValue jsGlobalEval(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    return JS_EvalObject(context, context->globalObject, argumentValues[0], JS_EVAL_TYPE_INDIRECT, -1);
}

JSValue js_global_isNaN(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    double d;

    if (unlikely(context->ToFloat64(&d, argumentValues[0])))
        return JS_EXCEPTION;
    return context->NewBool(isnan(d));
}

JSValue js_global_isFinite(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    double d;
    if (unlikely(context->ToFloat64(&d, argumentValues[0])))
        return JS_EXCEPTION;
    return context->NewBool(isfinite(d));
}
