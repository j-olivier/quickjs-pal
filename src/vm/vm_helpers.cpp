/*
 * QuickJS Javascript Engine
 *
 * interpreter helpers: arguments, iteration, closures
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* XXX: not 100% compatible, but mozilla seems to use a similar
   implementation to ensure that caller in non strict mode does not
   throw (ES5 compatibility) */
JSValue jsThrowTypeError(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSFunctionBytecode *b = JS_GetFunctionBytecode(thisValue);
    if (!b || (b->jsMode & JS_MODE_STRICT) || !b->hasPrototype || argumentCount >= 1) {
        return context->ThrowTypeError("invalid property access");
    }
    return JS_UNDEFINED;
}

JSValue js_function_proto_fileName(JSContext *context,
                                          JSValueConst thisValue)
{
    JSFunctionBytecode *b = JS_GetFunctionBytecode(thisValue);
    if (b && b->hasDebug) {
        return context->AtomToString(b->debug.filename);
    }
    return JS_UNDEFINED;
}

JSValue js_function_proto_lineNumber(JSContext *context,
                                            JSValueConst thisValue, int isCol)
{
    JSFunctionBytecode *b = JS_GetFunctionBytecode(thisValue);
    if (b && b->hasDebug) {
        int line_num, colNumber;
        line_num = findLineNumber(context, b, -1, &colNumber);
        if (isCol)
            return context->NewInt32(colNumber);
        else
            return context->NewInt32(line_num);
    }
    return JS_UNDEFINED;
}

static int jsArgumentsDefineOwnProperty(JSContext *context,
                                            JSValueConst this_obj,
                                            JSAtom property, JSValueConst value,
                                            JSValueConst getter, JSValueConst setter, int flags)
{
    JSObject *p;
    uint32_t index;
    p = JS_VALUE_GET_OBJ(this_obj);
    /* convert to normal array when redefining an existing numeric field */
    if (p->fastArray && JS_AtomIsArrayIndex(context, &index, property) &&
        index < p->u.array.count) {
        if (convertFastArrayToArray(context, p))
            return -1;
    }
    /* run the default define own property */
    return context->DefineProperty(this_obj, property, value, getter, setter,
                             flags | JS_PROP_NO_EXOTIC);
}

JS_FWD_STATIC_CONST JSClassExoticMethods jsArgumentsExoticMethods = {
    .defineOwnProperty = jsArgumentsDefineOwnProperty,
};

static JSValue jsBuildArguments(JSContext *context, int argumentCount, JSValueConst *argumentValues)
{
    JSValue value, *tab;
    JSProperty props[3];
    JSPropertyGetSet *getset;
    JSObject *p;
    int i;

    getset = (JSPropertyGetSet *)context->Malloc(sizeof(*getset));
    if (!getset)
        return JS_EXCEPTION;
    props[0].u.value = context->NewInt32(argumentCount); /* length */
    props[1].u.value = context->DupValue(context->arrayPrototypeValues); /* Symbol.iterator */
    getset->getter = JS_VALUE_GET_OBJ(context->DupValue(context->throwTypeError)); /* callee */
    getset->setter = JS_VALUE_GET_OBJ(context->DupValue(context->throwTypeError)); /* callee */
    props[2].u.getset = getset;
    
    value = JS_NewObjectFromShape(context, jsDuplicateShape(context->argumentsShape),
                                JS_CLASS_ARGUMENTS, props);
    if (JS_IsException(value))
        return value;
    p = JS_VALUE_GET_OBJ(value);

    /* initialize the fast array part */
    tab = NULL;
    if (argumentCount > 0) {
        tab = (JSValue *)context->MallocArray(argumentCount, sizeof(tab[0]));
        if (!tab)
            goto fail;
        for(i = 0; i < argumentCount; i++) {
            tab[i] = context->DupValue(argumentValues[i]);
        }
    }
    p->u.array.u.values = tab;
    p->u.array.count = argumentCount;
    return value;
 fail:
    context->FreeValue(value);
    return JS_EXCEPTION;
}

#define GLOBAL_VAR_OFFSET 0x40000000
#define ARGUMENT_VAR_OFFSET 0x20000000

static void jsMappedArgumentsFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSVarRef **variableReferences = p->u.array.u.variableReferences;
    int i;
    for(i = 0; i < p->u.array.count; i++)
        freeVariableReference(runtime, variableReferences[i]);
    runtime->Free(variableReferences);
}

static void jsMappedArgumentsMark(JSRuntime *runtime, JSValueConst value,
                                     JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSVarRef **variableReferences = p->u.array.u.variableReferences;
    int i;
    
    for(i = 0; i < p->u.array.count; i++)
        markFunction(runtime, &variableReferences[i]->header);
}

/* legacy arguments object: add references to the function arguments */
static JSValue jsBuildMappedArguments(JSContext *context, int argumentCount,
                                         JSValueConst *argumentValues,
                                         JSStackFrame *frame, int arg_count)
{
    JSValue value;
    JSProperty props[3];
    JSVarRef **tab, *variableReference;
    JSObject *p;
    int i, j;

    props[0].u.value = context->NewInt32(argumentCount); /* length */
    props[1].u.value = context->DupValue(context->arrayPrototypeValues); /* Symbol.iterator */
    props[2].u.value = context->DupValue(context->runtime->currentStackFrame->currentFunction); /* callee */
    
    value = JS_NewObjectFromShape(context, jsDuplicateShape(context->mappedArgumentsShape),
                                JS_CLASS_MAPPED_ARGUMENTS, props);
    if (JS_IsException(value))
        return value;
    p = JS_VALUE_GET_OBJ(value);

    /* initialize the fast array part */
    tab = NULL;
    if (argumentCount > 0) {
        tab = (JSVarRef **)context->MallocArray(argumentCount, sizeof(tab[0]));
        if (!tab)
            goto fail;
        for(i = 0; i < arg_count; i++) {
            variableReference = getVariableReference(context, frame, i, TRUE);
            if (!variableReference)
                goto fail1;
            tab[i] = variableReference;
        }
        for(i = arg_count; i < argumentCount; i++) {
            variableReference = jsCreateVariableReference(context, FALSE);
            if (!variableReference) {
            fail1:
                for(j = 0; j < i; j++)
                    freeVariableReference(context->runtime, tab[j]);
                context->Free(tab);
                goto fail;
            }
            variableReference->value = context->DupValue(argumentValues[i]);
            tab[i] = variableReference;
        }
    }
    p->u.array.u.variableReferences = tab;
    p->u.array.count = argumentCount;
    return value;
 fail:
    context->FreeValue(value);
    return JS_EXCEPTION;
}

static JSValue buildForInIterator(JSContext *context, JSValue object)
{
    JSObject *p, *p1;
    JSPropertyEnum *tableAtom;
    int i;
    JSValue enum_obj;
    JSForInIterator *it;
    uint32_t tag, tableAtomCount;

    tag = object.tag();
    if (tag != JS_TAG_OBJECT && tag != JS_TAG_NULL && tag != JS_TAG_UNDEFINED) {
        object = JS_ToObjectFree(context, object);
        if (JS_IsException(object))
            return object;
    }

    it = (JSForInIterator *)context->Malloc(sizeof(*it));
    if (!it) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    enum_obj = context->NewObjectProtoClass(JS_NULL, JS_CLASS_FOR_IN_ITERATOR);
    if (JS_IsException(enum_obj)) {
        context->Free(it);
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    it->is_array = FALSE;
    it->object = object;
    it->index = 0;
    it->tableAtom = NULL;
    it->atomCount = 0;
    it->inPrototypeChain = FALSE;
    p1 = JS_VALUE_GET_OBJ(enum_obj);
    p1->u.forInIterator = it;

    if (tag == JS_TAG_NULL || tag == JS_TAG_UNDEFINED)
        return enum_obj;

    p = JS_VALUE_GET_OBJ(object);
    if (p->fastArray) {
        JSShape *shape;
        JSShapeProperty *shapeProperty;
        /* check that there are no enumerable normal fields */
        shape = p->shape;
        for(i = 0, shapeProperty = getShapeProperty(shape); i < shape->prop_count; i++, shapeProperty++) {
            if (shapeProperty->flags & JS_PROP_ENUMERABLE)
                goto normalCase;
        }
        /* for fast arrays, we only store the number of elements */
        it->is_array = TRUE;
        it->atomCount = p->u.array.count;
    } else {
    normalCase:
        if (JS_GetOwnPropertyNamesInternal(context, &tableAtom, &tableAtomCount, p,
                                           JS_GPN_STRING_MASK | JS_GPN_SET_ENUM)) {
            context->FreeValue(enum_obj);
            return JS_EXCEPTION;
        }
        it->tableAtom = tableAtom;
        it->atomCount = tableAtomCount;
    }
    return enum_obj;
}


/* return -1 if exception, 0 if slow case, 1 if the enumeration is finished */
static __exception int jsForInPreparePrototypeChainEnum(JSContext *context,
                                                              JSValueConst enum_obj)
{
    JSObject *p;
    JSForInIterator *it;
    JSPropertyEnum *tableAtom;
    uint32_t tableAtomCount, i;
    JSValue obj1;

    p = JS_VALUE_GET_OBJ(enum_obj);
    it = p->u.forInIterator;

    /* check if there are enumerable properties in the prototype chain (fast path) */
    obj1 = context->DupValue(it->object);
    for(;;) {
        obj1 = JS_GetPrototypeFree(context, obj1);
        if (JS_IsNull(obj1))
            break;
        if (JS_IsException(obj1))
            goto fail;
        if (JS_GetOwnPropertyNamesInternal(context, &tableAtom, &tableAtomCount,
                                           JS_VALUE_GET_OBJ(obj1),
                                           JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY)) {
            context->FreeValue(obj1);
            goto fail;
        }
        context->FreePropertyEnum(tableAtom, tableAtomCount);
        if (tableAtomCount != 0) {
            context->FreeValue(obj1);
            goto slowPath;
        }
        /* must check for timeout to avoid infinite loop */
        if (jsPollInterrupts(context)) {
            context->FreeValue(obj1);
            goto fail;
        }
    }
    context->FreeValue(obj1);
    return 1;

 slowPath:
    /* add the visited properties, even if they are not enumerable */
    if (it->is_array) {
        if (JS_GetOwnPropertyNamesInternal(context, &tableAtom, &tableAtomCount,
                                           JS_VALUE_GET_OBJ(it->object),
                                           JS_GPN_STRING_MASK | JS_GPN_SET_ENUM)) {
            goto fail;
        }
        it->is_array = FALSE;
        it->tableAtom = tableAtom;
        it->atomCount = tableAtomCount;
    }

    for(i = 0; i < it->atomCount; i++) {
        if (context->DefinePropertyValue(enum_obj, it->tableAtom[i].atom, JS_NULL, JS_PROP_ENUMERABLE) < 0)
            goto fail;
    }
    return 0;
 fail:
    return -1;
}

/* enum_obj -> enum_obj value done */
static __exception int jsForInNext(JSContext *context, JSValue *stackPointer)
{
    JSValueConst enum_obj;
    JSObject *p;
    JSAtom property;
    JSForInIterator *it;
    JSPropertyEnum *tableAtom;
    uint32_t tableAtomCount;
    int returnValue;

    enum_obj = stackPointer[-1];
    /* fail safe */
    if (enum_obj.tag() != JS_TAG_OBJECT)
        goto done;
    p = JS_VALUE_GET_OBJ(enum_obj);
    if (p->class_id != JS_CLASS_FOR_IN_ITERATOR)
        goto done;
    it = p->u.forInIterator;

    for(;;) {
        if (it->index >= it->atomCount) {
            if (JS_IsNull(it->object) || JS_IsUndefined(it->object))
                goto done; /* not an object */
            /* no more property in the current object: look in the prototype */
            if (!it->inPrototypeChain) {
                returnValue = jsForInPreparePrototypeChainEnum(context, enum_obj);
                if (returnValue < 0)
                    return -1;
                if (returnValue)
                    goto done;
                it->inPrototypeChain = TRUE;
            }
            it->object = JS_GetPrototypeFree(context, it->object);
            if (JS_IsException(it->object))
                return -1;
            if (JS_IsNull(it->object))
                goto done; /* no more prototype */

            /* must check for timeout to avoid infinite loop */
            if (jsPollInterrupts(context))
                return -1;

            if (JS_GetOwnPropertyNamesInternal(context, &tableAtom, &tableAtomCount,
                                               JS_VALUE_GET_OBJ(it->object),
                                               JS_GPN_STRING_MASK | JS_GPN_SET_ENUM)) {
                return -1;
            }
            context->FreePropertyEnum(it->tableAtom, it->atomCount);
            it->tableAtom = tableAtom;
            it->atomCount = tableAtomCount;
            it->index = 0;
        } else {
            if (it->is_array) {
                property = __JS_AtomFromUInt32(it->index);
                it->index++;
            } else {
                BOOL isEnumerable;
                property = it->tableAtom[it->index].atom;
                isEnumerable = it->tableAtom[it->index].isEnumerable;
                it->index++;
                if (it->inPrototypeChain) {
                    /* slow case: we are in the prototype chain */
                    returnValue = JS_GetOwnPropertyInternal(context, NULL, JS_VALUE_GET_OBJ(enum_obj), property);
                    if (returnValue < 0)
                        return returnValue;
                    if (returnValue)
                        continue; /* already visited */
                    /* add to the visited property list */
                    if (context->DefinePropertyValue(enum_obj, property, JS_NULL,
                                               JS_PROP_ENUMERABLE) < 0)
                        return -1;
                }
                if (!isEnumerable)
                    continue;
            }
            /* check if the property was deleted */
            returnValue = JS_GetOwnPropertyInternal(context, NULL, JS_VALUE_GET_OBJ(it->object), property);
            if (returnValue < 0)
                return returnValue;
            if (returnValue)
                break;
        }
    }
    /* return the property */
    stackPointer[0] = context->AtomToValue(property);
    stackPointer[1] = JS_FALSE;
    return 0;
 done:
    /* return the end */
    stackPointer[0] = JS_UNDEFINED;
    stackPointer[1] = JS_TRUE;
    return 0;
}

JSValue JS_GetIterator2(JSContext *context, JSValueConst object,
                               JSValueConst method)
{
    JSValue enum_obj;

    enum_obj = context->Call(method, object, 0, NULL);
    if (JS_IsException(enum_obj))
        return enum_obj;
    if (!JS_IsObject(enum_obj)) {
        context->FreeValue(enum_obj);
        return context->ThrowTypeErrorNotAnObject();
    }
    return enum_obj;
}

JSValue JSContext::GetIterator(JSValueConst object, BOOL isAsync)
{
    JSContext *context = this;
    JSValue method, returnValue, syncIterator;

    if (isAsync) {
        method = context->GetProperty(object, JS_ATOM_Symbol_asyncIterator);
        if (JS_IsException(method))
            return method;
        if (JS_IsUndefined(method) || JS_IsNull(method)) {
            method = context->GetProperty(object, JS_ATOM_Symbol_iterator);
            if (JS_IsException(method))
                return method;
            syncIterator = JS_GetIterator2(context, object, method);
            context->FreeValue(method);
            if (JS_IsException(syncIterator))
                return syncIterator;
            returnValue = JS_CreateAsyncFromSyncIterator(context, syncIterator);
            context->FreeValue(syncIterator);
            return returnValue;
        }
    } else {
        method = context->GetProperty(object, JS_ATOM_Symbol_iterator);
        if (JS_IsException(method))
            return method;
    }
    if (!JS_IsFunction(context, method)) {
        context->FreeValue(method);
        return context->ThrowTypeError("value is not iterable");
    }
    returnValue = JS_GetIterator2(context, object, method);
    context->FreeValue(method);
    return returnValue;
}

/* return *pdone = 2 if the iterator object is not parsed */
JSValue JS_IteratorNext3(JSContext *context, JSValueConst enum_obj,
                                JSValueConst method,
                                int argumentCount, JSValueConst *argumentValues, int *pdone,
                                BOOL checkObject)
{
    JSValue object;

    /* fast path for the built-in iterators (avoid creating the
       intermediate result object) */
    if (JS_IsObject(method)) {
        JSObject *p = JS_VALUE_GET_OBJ(method);
        if (p->class_id == JS_CLASS_C_FUNCTION &&
            p->u.cfunc.cproto == JS_CFUNC_iterator_next) {
            JSCFunctionType func;
            JSValueConst arguments[1];

            if (context->runtime->CheckStackOverflow(0)) {
                context->ThrowStackOverflow();
                goto fail;
            }
            /* in case the function expects one argument */
            if (argumentCount == 0) {
                arguments[0] = JS_UNDEFINED;
                argumentValues = arguments;
            }
            func = p->u.cfunc.cFunction;
            return func.iterator_next(context, enum_obj, argumentCount, argumentValues,
                                      pdone, p->u.cfunc.magic);
        }
    }
    object = context->Call(method, enum_obj, argumentCount, argumentValues);
    if (JS_IsException(object))
        goto fail;
    if (checkObject && !JS_IsObject(object)) {
        context->FreeValue(object);
        context->ThrowTypeError("iterator must return an object");
        goto fail;
    }
    *pdone = 2;
    return object;
 fail:
    *pdone = FALSE;
    return JS_EXCEPTION;
}

JSValue JS_IteratorNext2(JSContext *context, JSValueConst enum_obj,
                                JSValueConst method,
                                int argumentCount, JSValueConst *argumentValues, int *pdone)
{
    return JS_IteratorNext3(context, enum_obj, method, argumentCount, argumentValues, pdone, TRUE);
}

/* Note: always return JS_UNDEFINED when *pdone = TRUE. */
JSValue JSContext::IteratorNext(JSValueConst enum_obj, JSValueConst method, BOOL *pdone)
{
    JSContext *context = this;
    JSValue object, value, doneValue;
    int done;

    object = JS_IteratorNext2(context, enum_obj, method, 0, NULL, &done);
    if (JS_IsException(object))
        goto fail;
    if (likely(done == 0)) {
        *pdone = FALSE;
        return object;
    } else if (done != 2) {
        context->FreeValue(object);
        *pdone = TRUE;
        return JS_UNDEFINED;
    } else {
        doneValue = context->GetProperty(object, JS_ATOM_done);
        if (JS_IsException(doneValue))
            goto fail;
        *pdone = JS_ToBoolFree(context, doneValue);
        value = JS_UNDEFINED;
        if (!*pdone) {
            value = context->GetProperty(object, JS_ATOM_value);
        }
        context->FreeValue(object);
        return value;
    }
 fail:
    context->FreeValue(object);
    *pdone = FALSE;
    return JS_EXCEPTION;
}

/* return < 0 in case of exception */
int JSContext::IteratorClose(JSValueConst enum_obj, BOOL isExceptionPending)
{
    JSContext *context = this;
    JSValue method, returnValue, exObject;
    int result;

    if (isExceptionPending) {
        exObject = context->runtime->current_exception;
        context->runtime->current_exception = JS_UNINITIALIZED;
        result = -1;
    } else {
        exObject = JS_UNDEFINED;
        result = 0;
    }
    method = context->GetProperty(enum_obj, JS_ATOM_return);
    if (JS_IsException(method)) {
        result = -1;
        goto done;
    }
    if (JS_IsUndefined(method) || JS_IsNull(method)) {
        goto done;
    }
    returnValue = JS_CallFree(context, method, enum_obj, 0, NULL);
    if (!isExceptionPending) {
        if (JS_IsException(returnValue)) {
            result = -1;
        } else if (!JS_IsObject(returnValue)) {
            context->ThrowTypeErrorNotAnObject();
            result = -1;
        }
    }
    context->FreeValue(returnValue);
 done:
    if (isExceptionPending) {
        context->Throw(exObject);
    }
    return result;
}


/* enum_rec [objs] -> enum_rec [objs] value done. There are 'offset'
   objs. If 'done' is true or in case of exception, 'enum_rec' is set
   to undefined. If 'done' is true, 'value' is always set to
   undefined. */


JSValue JS_IteratorGetCompleteValue(JSContext *context, JSValueConst object,
                                           BOOL *pdone)
{
    JSValue doneValue, value;
    BOOL done;
    doneValue = context->GetProperty(object, JS_ATOM_done);
    if (JS_IsException(doneValue))
        goto fail;
    done = JS_ToBoolFree(context, doneValue);
    value = context->GetProperty(object, JS_ATOM_value);
    if (JS_IsException(value))
        goto fail;
    *pdone = done;
    return value;
 fail:
    *pdone = FALSE;
    return JS_EXCEPTION;
}


static __exception int jsOperationUsingCheck(JSContext *context, JSValueConst value,
                                         int hint, JSValue *pmethod)
{
    JSValue method;
    BOOL isSyncFallback = FALSE;

    *pmethod = JS_UNDEFINED;
    if (JS_IsNull(value) || JS_IsUndefined(value))
        return 0;
    if (!JS_IsObject(value)) {
        context->ThrowTypeErrorNotAnObject();
        return -1;
    }
    if (hint == 1) {
        method = context->GetProperty(value, JS_ATOM_Symbol_asyncDispose);
        if (JS_IsException(method))
            return -1;
        if (JS_IsUndefined(method) || JS_IsNull(method)) {
            context->FreeValue(method);
            method = context->GetProperty(value, JS_ATOM_Symbol_dispose);
            if (JS_IsException(method))
                return -1;
            isSyncFallback = TRUE;
        }
    } else {
        method = context->GetProperty(value, JS_ATOM_Symbol_dispose);
        if (JS_IsException(method))
            return -1;
    }
    if (JS_IsUndefined(method) || JS_IsNull(method)) {
        context->ThrowTypeError("value is not disposable");
        return -1;
    }
    if (!JS_IsFunction(context, method)) {
        context->FreeValue(method);
        context->ThrowTypeError("dispose method is not a function");
        return -1;
    }
    if (isSyncFallback) {
        JSValueConst data[1];
        JSValue wrapped;
        data[0] = method;
        wrapped = context->NewCFunctionData(jsSyncDisposeWrapper, 0, 0,
                                      1, data);
        context->FreeValue(method);
        if (JS_IsException(wrapped))
            return -1;
        method = wrapped;
    }
    *pmethod = method;
    return 0;
}


JSValue jsCreateIteratorResult(JSContext *context,
                                         JSValue value,
                                         BOOL done)
{
    JSValue object;
    object = context->NewObject();
    if (JS_IsException(object)) {
        context->FreeValue(value);
        return object;
    }
    if (context->DefinePropertyValue(object, JS_ATOM_value,
                               value, JS_PROP_C_W_E) < 0) {
        goto fail;
    }
    if (context->DefinePropertyValue(object, JS_ATOM_done,
                               context->NewBool(done), JS_PROP_C_W_E) < 0) {
    fail:
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    return object;
}



/* Access an Array's internal JSValue array if available */
BOOL jsGetFastArray(JSContext *context, JSValueConst object,
                              JSValue **arrpp, uint32_t *countp)
{
    /* Try and handle fast arrays explicitly */
    if (object.tag() == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(object);
        if (p->class_id == JS_CLASS_ARRAY && p->fastArray) {
            *countp = p->u.array.count;
            *arrpp = p->u.array.u.values;
            return TRUE;
        }
    }
    return FALSE;
}

static __exception int jsAppendEnumerate(JSContext *context, JSValue *stackPointer)
{
    JSValue iterator, enumobj, method, value;
    int isArrayIterator;
    JSValue *arrp;
    uint32_t i, count32, position;
    JSCFunctionType ft;

    if ((stackPointer[-2]).tag() != JS_TAG_INT) {
        context->ThrowInternalError("invalid index for append");
        return -1;
    }

    position = (stackPointer[-2]).as_int();

    /* XXX: further optimisations:
       - use ctx->array_proto_values?
       - check if array_iterator_prototype next method is built-in and
         avoid constructing actual iterator object?
       - build this into js_for_of_start and use in all `for (x of o)` loops
     */
    iterator = context->GetProperty(stackPointer[-1], JS_ATOM_Symbol_iterator);
    if (JS_IsException(iterator))
        return -1;
    ft.generic_magic = jsCreateArrayIterator;
    isArrayIterator = JS_IsCFunction(context, iterator, ft.generic,
                                       JS_ITERATOR_KIND_VALUE);

    enumobj = JS_GetIterator2(context, stackPointer[-1], iterator);
    context->FreeValue(iterator);
    if (JS_IsException(enumobj))
        return -1;
    method = context->GetProperty(enumobj, JS_ATOM_next);
    if (JS_IsException(method)) {
        context->FreeValue(enumobj);
        return -1;
    }

    ft.iterator_next = jsArrayIteratorNext;
    if (isArrayIterator
    &&  JS_IsCFunction(context, method, ft.generic, 0)
    &&  jsGetFastArray(context, stackPointer[-1], &arrp, &count32)) {
        uint32_t length;
        if (jsGetLength32(context, &length, stackPointer[-1]))
            goto exception;
        /* if len > count32, the elements >= count32 might be read in
           the prototypes and might have side effects */
        if (length != count32)
            goto generalCase;
        /* Handle fast arrays explicitly */
        for (i = 0; i < count32; i++) {
            if (context->DefinePropertyValueUint32(stackPointer[-3], position++,
                                             context->DupValue(arrp[i]), JS_PROP_C_W_E) < 0)
                goto exception;
        }
    } else {
    generalCase:
        for (;;) {
            BOOL done;
            value = context->IteratorNext(enumobj, method, &done);
            if (JS_IsException(value))
                goto exceptionNoClose;
            if (done) {
                /* value is JS_UNDEFINED */
                break;
            }
            if (context->DefinePropertyValueUint32(stackPointer[-3], position++, value, JS_PROP_C_W_E) < 0)
                goto exception;
        }
    }
    /* Note: could raise an error if too many elements */
    stackPointer[-2] = context->NewInt32(position);
    context->FreeValue(enumobj);
    context->FreeValue(method);
    return 0;

 exception:
    context->IteratorClose(enumobj, TRUE);
 exceptionNoClose:
    context->FreeValue(enumobj);
    context->FreeValue(method);
    return -1;
}

__exception int JS_CopyDataProperties(JSContext *context,
                                             JSValueConst target,
                                             JSValueConst source0,
                                             JSValueConst excluded,
                                             BOOL setprop)
{
    JSPropertyEnum *tableAtom;
    JSValue value, source;
    uint32_t i, tableAtomCount;
    JSObject *p;
    JSObject *pexcl = NULL;
    int returnValue, gpnFlags;
    JSPropertyDescriptor descriptor;
    BOOL isEnumerable;

    if (JS_IsNull(source0) || JS_IsUndefined(source0))
        return 0;
    source = context->ToObject(source0);
    if (JS_IsException(source))
        return -1;

    if (excluded.tag() == JS_TAG_OBJECT)
        pexcl = JS_VALUE_GET_OBJ(excluded);

    p = JS_VALUE_GET_OBJ(source);

    gpnFlags = JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK | JS_GPN_ENUM_ONLY;
    if (p->isExotic) {
        const JSClassExoticMethods *em = context->runtime->classArray[p->class_id].exotic;
        /* cannot use JS_GPN_ENUM_ONLY with e.g. proxies because it
           introduces a visible change */
        if (em && em->getOwnPropertyNames) {
            gpnFlags &= ~JS_GPN_ENUM_ONLY;
        }
    }
    if (JS_GetOwnPropertyNamesInternal(context, &tableAtom, &tableAtomCount, p,
                                       gpnFlags)) {
        context->FreeValue(source);
        return -1;
    }

    for (i = 0; i < tableAtomCount; i++) {
        if (pexcl) {
            returnValue = JS_GetOwnPropertyInternal(context, NULL, pexcl, tableAtom[i].atom);
            if (returnValue) {
                if (returnValue < 0)
                    goto exception;
                continue;
            }
        }
        if (!(gpnFlags & JS_GPN_ENUM_ONLY)) {
            /* test if the property is enumerable */
            returnValue = JS_GetOwnPropertyInternal(context, &descriptor, p, tableAtom[i].atom);
            if (returnValue < 0)
                goto exception;
            if (!returnValue)
                continue;
            isEnumerable = (descriptor.flags & JS_PROP_ENUMERABLE) != 0;
            jsFreeDescriptor(context, &descriptor);
            if (!isEnumerable)
                continue;
        }
        value = context->GetProperty(source, tableAtom[i].atom);
        if (JS_IsException(value))
            goto exception;
        if (setprop)
            returnValue = context->SetProperty(target, tableAtom[i].atom, value);
        else
            returnValue = context->DefinePropertyValue(target, tableAtom[i].atom, value,
                                         JS_PROP_C_W_E);
        if (returnValue < 0)
            goto exception;
    }
    context->FreePropertyEnum(tableAtom, tableAtomCount);
    context->FreeValue(source);
    return 0;
 exception:
    context->FreePropertyEnum(tableAtom, tableAtomCount);
    context->FreeValue(source);
    return -1;
}

/* only valid inside C functions */
JSValueConst JS_GetActiveFunction(JSContext *context)
{
    return context->runtime->currentStackFrame->currentFunction;
}

static JSVarRef *jsCreateVariableReference(JSContext *context, BOOL isLexical)
{
    JSVarRef *variableReference;
    variableReference = (JSVarRef *)context->Malloc(sizeof(JSVarRef));
    if (!variableReference)
        return NULL;
    jsRegisterCode(variableReference)->ref_count = 1;
    if (isLexical)
        variableReference->value = JS_UNINITIALIZED;
    else
        variableReference->value = JS_UNDEFINED;
    variableReference->pvalue = &variableReference->value;
    variableReference->isDetached = TRUE;
    variableReference->isLexical = FALSE;
    variableReference->is_const = FALSE;
    addGcObject(context->runtime, &variableReference->header, JS_GC_OBJ_TYPE_VAR_REF);
    return variableReference;
}

static JSVarRef *getVariableReference(JSContext *context, JSStackFrame *frame, int variableIndex,
                             BOOL isArgument)
{
    JSObject *p;
    JSFunctionBytecode *b;
    JSVarRef *variableReference;
    JSValue *pvalue;
    int variableReferenceIndex;
    JSBytecodeVarDef *variableDefinition;
    
    p = JS_VALUE_GET_OBJ(frame->currentFunction);
    b = p->u.func.functionBytecode;
    
    if (isArgument) {
        variableDefinition = &b->vardefs[variableIndex];
        pvalue = &frame->argumentBuffer[variableIndex];
    } else {
        variableDefinition = &b->vardefs[b->arg_count + variableIndex];
        pvalue = &frame->variableBuffer[variableIndex];
    }
    assert(variableDefinition->isCaptured);
    variableReferenceIndex = variableDefinition->variableReferenceIndex;
    assert(variableReferenceIndex < b->variableReferenceCount);
    variableReference = frame->variableReferences[variableReferenceIndex];
    if (variableReference) {
        /* reference to the already created local variable */
        assert(variableReference->pvalue == pvalue);
        jsRegisterCode(variableReference)->ref_count++;
        return variableReference;
    }

    /* create a new one */
    variableReference = (JSVarRef *)context->Malloc(sizeof(JSVarRef));
    if (!variableReference)
        return NULL;
    jsRegisterCode(variableReference)->ref_count = 1;
    addGcObject(context->runtime, &variableReference->header, JS_GC_OBJ_TYPE_VAR_REF);
    variableReference->isDetached = FALSE;
    variableReference->isLexical = FALSE;
    variableReference->is_const = FALSE;
    variableReference->variableReferenceIndex = variableReferenceIndex;
    variableReference->stackFrame = frame;
    frame->variableReferences[variableReferenceIndex] = variableReference;
    if (frame->jsMode & JS_MODE_ASYNC) {
        JSAsyncFunctionState *asyncFunction = containerOf(frame, JSAsyncFunctionState, frame);
        /* The stack frame is detached and may be destroyed at any
           time so its reference count must be increased. Calling
           close_var_refs() when destroying the stack frame is not
           possible because it would change the graph between the GC
           objects. Another solution could be to temporarily detach
           the JSVarRef of async functions during the GC. It would
           have the advantage of allowing the release of unused stack
           frames in a cycle. */
        jsRegisterCode(asyncFunction)->ref_count++;
    }
    variableReference->pvalue = pvalue;
    return variableReference;
}

static void jsGlobalObjectFinalizer(JSRuntime *runtime, JSValue object)
{
    JSObject *p = JS_VALUE_GET_OBJ(object);
    runtime->FreeValue(p->u.globalObject.uninitializedVariables);
}

static void jsGlobalObjectMark(JSRuntime *runtime, JSValueConst value,
                                  JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    runtime->MarkValue(p->u.globalObject.uninitializedVariables, markFunction);
}

static JSVarRef *jsGlobalObjectGetUninitializedVariable(JSContext *context, JSObject *p1, 
                                                        JSAtom atom)
{
    JSObject *p = JS_VALUE_GET_OBJ(p1->u.globalObject.uninitializedVariables);
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;
    JSVarRef *variableReference;
    
    shapeProperty = findOwnProperty(&propertySlot, p, atom);
    if (shapeProperty) {
        assert((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF);
        variableReference = propertySlot->u.variableReference;
        jsRegisterCode(variableReference)->ref_count++;
        return variableReference;
    }

    variableReference = jsCreateVariableReference(context, TRUE);
    if (!variableReference)
        return NULL;
    propertySlot = addProperty(context, p, atom, JS_PROP_C_W_E | JS_PROP_VARREF);
    if (unlikely(!propertySlot)) {
        freeVariableReference(context->runtime, variableReference);
        return NULL;
    }
    propertySlot->u.variableReference = variableReference;
    jsRegisterCode(variableReference)->ref_count++;
    return variableReference;
}

/* return a new variable reference. Get it from the uninitialized
   variables if it is present. Return NULL in case of memory error. */
static JSVarRef *jsGlobalObjectFindUninitializedVariable(JSContext *context, JSObject *p,
                                                         JSAtom atom, BOOL isLexical)
{
    JSObject *p1;
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;
    JSVarRef *variableReference;
    
    p1 = JS_VALUE_GET_OBJ(p->u.globalObject.uninitializedVariables);
    shapeProperty = findOwnProperty(&propertySlot, p1, atom);
    if (shapeProperty) {
        assert((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF);
        variableReference = propertySlot->u.variableReference;
        jsRegisterCode(variableReference)->ref_count++;
        deleteProperty(context, p1, atom);
        if (!isLexical)
            variableReference->value = JS_UNDEFINED;
    } else {
        variableReference = jsCreateVariableReference(context, isLexical);
        if (!variableReference)
            return NULL;
    }
    return variableReference;
}

static JSVarRef *jsClosureDefineGlobalVariable(JSContext *context, JSClosureVar *closureVariableEntry,
                                              BOOL isDirectOrIndirectEval)
{
    JSObject *p, *p1;
    JSShapeProperty *shapeProperty;
    int flags;
    JSProperty *propertySlot;
    JSVarRef *variableReference;
    
    if (closureVariableEntry->isLexical) {
        p = JS_VALUE_GET_OBJ(context->globalVariableObject);
        flags = JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE;
        if (!closureVariableEntry->is_const)
            flags |= JS_PROP_WRITABLE;

        shapeProperty = findOwnProperty(&propertySlot, p, closureVariableEntry->var_name);
        if (shapeProperty) {
            assert((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF);
            variableReference = propertySlot->u.variableReference;
            jsRegisterCode(variableReference)->ref_count++;
            return variableReference;
        }

        /* if there is a corresponding global variable, reuse its
           reference and create a new one for the global variable */
        p1 = JS_VALUE_GET_OBJ(context->globalObject);
        shapeProperty = findOwnProperty(&propertySlot, p1, closureVariableEntry->var_name);
        if (shapeProperty && (shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF) {
            JSVarRef *variableRef1;
            variableRef1 = jsCreateVariableReference(context, FALSE);
            if (!variableRef1)
                return NULL;
            variableReference = propertySlot->u.variableReference;
            variableRef1->value = variableReference->value;
            variableReference->value = JS_UNINITIALIZED;
            propertySlot->u.variableReference = variableRef1;
            goto addVariableReference;
        }
    } else {
        p = JS_VALUE_GET_OBJ(context->globalObject);
        flags = JS_PROP_ENUMERABLE | JS_PROP_WRITABLE;
        if (isDirectOrIndirectEval)
            flags |= JS_PROP_CONFIGURABLE;

    retry:
        shapeProperty = findOwnProperty(&propertySlot, p, closureVariableEntry->var_name);
        if (shapeProperty) {
            if (unlikely((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT)) {
                if (JS_AutoInitProperty(context, p, closureVariableEntry->var_name, propertySlot, shapeProperty))
                    return NULL;
                goto retry;
            } else if ((shapeProperty->flags & JS_PROP_TMASK) != JS_PROP_VARREF) {
                variableReference = jsGlobalObjectGetUninitializedVariable(context, p, closureVariableEntry->var_name);
                if (!variableReference)
                    return NULL;
            } else {
                variableReference = propertySlot->u.variableReference;
                jsRegisterCode(variableReference)->ref_count++;
            }
            if (closureVariableEntry->variableKind == JSVarKindEnum::JS_VAR_GLOBAL_FUNCTION_DECL &&
                (shapeProperty->flags & JS_PROP_CONFIGURABLE)) {
                /* update the property flags if possible when
                   declaring a global function */
                if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_GETSET) {
                    freeProperty(context->runtime, propertySlot, shapeProperty->flags);
                    shapeProperty->flags = flags | JS_PROP_VARREF;
                    propertySlot->u.variableReference = variableReference;
                    jsRegisterCode(variableReference)->ref_count++;
                } else {
                    assert((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF);
                    shapeProperty->flags = (shapeProperty->flags & ~JS_PROP_C_W_E) | flags;
                }
                variableReference->is_const = FALSE;
            }
            return variableReference;
        }
        
        if (!p->extensible) {
            return jsGlobalObjectGetUninitializedVariable(context, p, closureVariableEntry->var_name);
        }
    }
    
    /* if there is a corresponding uninitialized variable, use it */
    p1 = JS_VALUE_GET_OBJ(context->globalObject);
    variableReference = jsGlobalObjectFindUninitializedVariable(context, p1, closureVariableEntry->var_name, closureVariableEntry->isLexical);
    if (!variableReference)
        return NULL;
 addVariableReference:
    if (closureVariableEntry->isLexical) {
        variableReference->isLexical = TRUE;
        variableReference->is_const = closureVariableEntry->is_const;
    }

    propertySlot = addProperty(context, p, closureVariableEntry->var_name, flags | JS_PROP_VARREF);
    if (unlikely(!propertySlot)) {
        freeVariableReference(context->runtime, variableReference);
        return NULL;
    }
    propertySlot->u.variableReference = variableReference;
    jsRegisterCode(variableReference)->ref_count++;
    return variableReference;
}

static JSVarRef *jsClosureGlobalVariable(JSContext *context, JSClosureVar *closureVariableEntry)
{
    JSObject *p;
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;
    JSVarRef *variableReference;
    
    p = JS_VALUE_GET_OBJ(context->globalVariableObject);
    shapeProperty = findOwnProperty(&propertySlot, p, closureVariableEntry->var_name);
    if (shapeProperty) {
        assert((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF);
        variableReference = propertySlot->u.variableReference;
        jsRegisterCode(variableReference)->ref_count++;
        return variableReference;
    }
    p = JS_VALUE_GET_OBJ(context->globalObject);
 redo:
    shapeProperty = findOwnProperty(&propertySlot, p, closureVariableEntry->var_name);
    if (shapeProperty) {
        if (unlikely((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT)) {
            /* Instantiate property and retry */
            if (JS_AutoInitProperty(context, p, closureVariableEntry->var_name, propertySlot, shapeProperty))
                return NULL;
            goto redo;
        }
        if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF) {
            variableReference = propertySlot->u.variableReference;
            jsRegisterCode(variableReference)->ref_count++;
            return variableReference;
        }
    }
    return jsGlobalObjectGetUninitializedVariable(context, p, closureVariableEntry->var_name);
}

static JSValue jsClosure2(JSContext *context, JSValue functionObject,
                           JSFunctionBytecode *b,
                           JSVarRef **currentVariableReferences,
                           JSStackFrame *frame,
                           BOOL isEval, JSModuleDef *m)
{
    JSObject *p;
    JSVarRef **variableReferences;
    int i;

    p = JS_VALUE_GET_OBJ(functionObject);
    p->u.func.functionBytecode = b;
    p->u.func.home_object = NULL;
    p->u.func.variableReferences = NULL;
    if (b->closureVariableCount) {
        variableReferences = (JSVarRef **)context->MalloczArray(b->closureVariableCount, sizeof(variableReferences[0]));
        if (!variableReferences)
            goto fail;
        p->u.func.variableReferences = variableReferences;
        if (isEval) {
            /* first pass to check the global variable definitions */
            for(i = 0; i < b->closureVariableCount; i++) {
                JSClosureVar *closureVariableEntry = &b->closureVariable[i];
                if (closureVariableEntry->closureType == JSClosureTypeEnum::JS_CLOSURE_GLOBAL_DECL) {
                    int flags;
                    flags = 0;
                    if (closureVariableEntry->isLexical)
                        flags |= DEFINE_GLOBAL_LEX_VAR;
                    if (closureVariableEntry->variableKind == JSVarKindEnum::JS_VAR_GLOBAL_FUNCTION_DECL)
                        flags |= DEFINE_GLOBAL_FUNC_VAR;
                    if (JS_CheckDefineGlobalVar(context, closureVariableEntry->var_name, flags))
                        goto fail;
                }
            }
        }
        for(i = 0; i < b->closureVariableCount; i++) {
            JSClosureVar *closureVariableEntry = &b->closureVariable[i];
            JSVarRef *variableReference;
            switch(closureVariableEntry->closureType) {
            case JSClosureTypeEnum::JS_CLOSURE_MODULE_IMPORT:
                /* imported from other modules */
                continue;
            case JSClosureTypeEnum::JS_CLOSURE_MODULE_DECL:
                variableReference = jsCreateVariableReference(context, closureVariableEntry->isLexical);
                break;
            case JSClosureTypeEnum::JS_CLOSURE_GLOBAL_DECL:
                variableReference = jsClosureDefineGlobalVariable(context, closureVariableEntry, b->isDirectOrIndirectEval);
                break;
            case JSClosureTypeEnum::JS_CLOSURE_GLOBAL:
                variableReference = jsClosureGlobalVariable(context, closureVariableEntry);
                break;
            case JSClosureTypeEnum::JS_CLOSURE_LOCAL:
                /* reuse the existing variable reference if it already exists */
                variableReference = getVariableReference(context, frame, closureVariableEntry->variableIndex, FALSE);
                break;
            case JSClosureTypeEnum::JS_CLOSURE_ARG:
                /* reuse the existing variable reference if it already exists */
                variableReference = getVariableReference(context, frame, closureVariableEntry->variableIndex, TRUE);
                break;
            case JSClosureTypeEnum::JS_CLOSURE_REF:
            case JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF:
                variableReference = currentVariableReferences[closureVariableEntry->variableIndex];
                jsRegisterCode(variableReference)->ref_count++;
                break;
            default:
                context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_closure2: unhandled closure_type");
                variableReference = NULL;
                break;
            }
            if (!variableReference)
                goto fail;
            variableReferences[i] = variableReference;
        }
    }
    return functionObject;
 fail:
    /* bfunc is freed when func_obj is freed */
    context->FreeValue(functionObject);
    return JS_EXCEPTION;
}

static JSValue jsInstantiatePrototype(JSContext *context, JSObject *p, JSAtom atom, void *opaque)
{
    JSValue object, thisValue;
    int returnValue;

    thisValue = JS_MKPTR(JS_TAG_OBJECT, p);
    object = context->NewObject();
    if (JS_IsException(object))
        return JS_EXCEPTION;
    setCycleFlag(context, object);
    setCycleFlag(context, thisValue);
    returnValue = JS_DefinePropertyValueC(context, object, JS_ATOM_constructor,
                                  thisValue,
                                  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    if (returnValue < 0) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    return object;
}

const uint16_t functionKindToClassId[] = {
    [JS_FUNC_NORMAL] = JS_CLASS_BYTECODE_FUNCTION,
    [JS_FUNC_GENERATOR] = JS_CLASS_GENERATOR_FUNCTION,
    [JS_FUNC_ASYNC] = JS_CLASS_ASYNC_FUNCTION,
    [JS_FUNC_ASYNC_GENERATOR] = JS_CLASS_ASYNC_GENERATOR_FUNCTION,
};

static JSValue jsClosure(JSContext *context, JSValue bfunc,
                          JSVarRef **currentVariableReferences,
                          JSStackFrame *frame, BOOL isEval)
{
    JSFunctionBytecode *b;
    JSValue functionObject;
    JSAtom nameAtom;

    b = (JSFunctionBytecode *)bfunc.asPointer();
    functionObject = context->NewObjectClass(functionKindToClassId[b->functionKind]);
    if (JS_IsException(functionObject)) {
        context->FreeValue(bfunc);
        return JS_EXCEPTION;
    }
    functionObject = jsClosure2(context, functionObject, b, currentVariableReferences, frame, isEval, NULL);
    if (JS_IsException(functionObject)) {
        /* bfunc has been freed */
        goto fail;
    }
    nameAtom = b->func_name;
    if (nameAtom == JS_ATOM_NULL)
        nameAtom = JS_ATOM_empty_string;
    jsFunctionSetProperties(context, functionObject, nameAtom,
                               b->definedArgumentCount);

    if (b->functionKind & JS_FUNC_GENERATOR) {
        JSValue prototype;
        int prototypeClassId;
        /* generators have a prototype field which is used as
           prototype for the generator object */
        if (b->functionKind == JS_FUNC_ASYNC_GENERATOR)
            prototypeClassId = JS_CLASS_ASYNC_GENERATOR;
        else
            prototypeClassId = JS_CLASS_GENERATOR;
        prototype = context->NewObjectProto(context->classPrototype[prototypeClassId]);
        if (JS_IsException(prototype))
            goto fail;
        context->DefinePropertyValue(functionObject, JS_ATOM_prototype, prototype,
                               JS_PROP_WRITABLE);
    } else if (b->hasPrototype) {
        /* add the 'prototype' property: delay instantiation to avoid
           creating cycles for every javascript function. The prototype
           object is created on the fly when first accessed */
        context->SetConstructorBit(functionObject, TRUE);
        JS_DefineAutoInitProperty(context, functionObject, JS_ATOM_prototype,
                                  JSAutoInitIDEnum::JS_AUTOINIT_ID_PROTOTYPE, NULL,
                                  JS_PROP_WRITABLE);
    }
    return functionObject;
 fail:
    /* bfunc is freed when func_obj is freed */
    context->FreeValue(functionObject);
    return JS_EXCEPTION;
}

#define JS_DEFINE_CLASS_HAS_HERITAGE     (1 << 0)

static int jsOperationDefineClass(JSContext *context, JSValue *stackPointer,
                              JSAtom class_name, int classFlags,
                              JSVarRef **currentVariableReferences,
                              JSStackFrame *frame, BOOL isComputedName)
{
    JSValue bfunc, parentClass, prototype = JS_UNDEFINED;
    JSValue constructor = JS_UNDEFINED, parentPrototype = JS_UNDEFINED;
    JSFunctionBytecode *b;

    parentClass = stackPointer[-2];
    bfunc = stackPointer[-1];

    if (classFlags & JS_DEFINE_CLASS_HAS_HERITAGE) {
        if (JS_IsNull(parentClass)) {
            parentPrototype = JS_NULL;
            parentClass = context->DupValue(context->functionPrototype);
        } else {
            if (!JS_IsConstructor(context, parentClass)) {
                context->ThrowTypeError("parent class must be constructor");
                goto fail;
            }
            parentPrototype = context->GetProperty(parentClass, JS_ATOM_prototype);
            if (JS_IsException(parentPrototype))
                goto fail;
            if (!JS_IsNull(parentPrototype) && !JS_IsObject(parentPrototype)) {
                context->ThrowTypeError("parent prototype must be an object or null");
                goto fail;
            }
        }
    } else {
        /* parent_class is JS_UNDEFINED in this case */
        parentPrototype = context->DupValue(context->classPrototype[JS_CLASS_OBJECT]);
        parentClass = context->DupValue(context->functionPrototype);
    }
    prototype = context->NewObjectProto(parentPrototype);
    if (JS_IsException(prototype))
        goto fail;

    b = (JSFunctionBytecode *)bfunc.asPointer();
    assert(b->functionKind == JS_FUNC_NORMAL);
    constructor = context->NewObjectProtoClass(parentClass,
                                  JS_CLASS_BYTECODE_FUNCTION);
    if (JS_IsException(constructor))
        goto fail;
    constructor = jsClosure2(context, constructor, b, currentVariableReferences, frame, FALSE, NULL);
    bfunc = JS_UNDEFINED;
    if (JS_IsException(constructor))
        goto fail;
    jsMethodSetHomeObject(context, constructor, prototype);
    context->SetConstructorBit(constructor, TRUE);

    context->DefinePropertyValue(constructor, JS_ATOM_length,
                           context->NewInt32(b->definedArgumentCount),
                           JS_PROP_CONFIGURABLE);

    if (isComputedName) {
        if (JS_DefineObjectNameComputed(context, constructor, stackPointer[-3],
                                        JS_PROP_CONFIGURABLE) < 0)
            goto fail;
    } else {
        if (JS_DefineObjectName(context, constructor, class_name, JS_PROP_CONFIGURABLE) < 0)
            goto fail;
    }

    /* the constructor property must be first. It can be overriden by
       computed property names */
    if (JS_DefinePropertyValueC(context, prototype, JS_ATOM_constructor,
                                constructor,
                                JS_PROP_CONFIGURABLE |
                                JS_PROP_WRITABLE | JS_PROP_THROW) < 0)
        goto fail;
    /* set the prototype property */
    if (JS_DefinePropertyValueC(context, constructor, JS_ATOM_prototype,
                                prototype, JS_PROP_THROW) < 0)
        goto fail;
    setCycleFlag(context, constructor);
    setCycleFlag(context, prototype);

    context->FreeValue(parentPrototype);
    context->FreeValue(parentClass);

    stackPointer[-2] = constructor;
    stackPointer[-1] = prototype;
    return 0;
 fail:
    context->FreeValue(parentClass);
    context->FreeValue(parentPrototype);
    context->FreeValue(bfunc);
    context->FreeValue(prototype);
    context->FreeValue(constructor);
    stackPointer[-2] = JS_UNDEFINED;
    stackPointer[-1] = JS_UNDEFINED;
    return -1;
}

static void closeVariableReference(JSRuntime *runtime, JSStackFrame *frame, JSVarRef *variableReference)
{
    if (frame->jsMode & JS_MODE_ASYNC) {
        JSAsyncFunctionState *asyncFunction = containerOf(frame, JSAsyncFunctionState, frame);
        asyncFunctionFree(runtime, asyncFunction);
    }
    variableReference->value = runtime->DupValue(*variableReference->pvalue);
    variableReference->pvalue = &variableReference->value;
    /* the reference is no longer to a local variable */
    variableReference->isDetached = TRUE;
}

static void closeVariableReferences(JSRuntime *runtime, JSFunctionBytecode *b, JSStackFrame *frame)
{
    JSVarRef *variableReference;
    int i;

    for(i = 0; i < b->variableReferenceCount; i++) {
        variableReference = frame->variableReferences[i];
        if (variableReference)
            closeVariableReference(runtime, frame, variableReference);
    }
}

static void closeLexicalVariable(JSContext *context, JSFunctionBytecode *b,
                              JSStackFrame *frame, int variableIndex)
{
    JSVarRef *variableReference;
    int variableReferenceIndex;
    
    variableReferenceIndex = b->vardefs[b->arg_count + variableIndex].variableReferenceIndex;
    variableReference = frame->variableReferences[variableReferenceIndex];
    if (variableReference) {
        closeVariableReference(context->runtime, frame, variableReference);
        frame->variableReferences[variableReferenceIndex] = NULL;
    }
}

#define JS_CALL_FLAG_COPY_ARGV   (1 << 1)
#define JS_CALL_FLAG_GENERATOR   (1 << 2)
