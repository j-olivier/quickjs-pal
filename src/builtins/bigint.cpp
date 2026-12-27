/*
 * QuickJS Javascript Engine
 *
 * eval and BigInt
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* eval */

int JSContext::AddIntrinsicEval()
{
    JSContext *context = this;
    context->evalInternal = __JS_EvalInternal;
    return 0;
}

/* BigInt */

static JSValue JS_ToBigIntCtorFree(JSContext *context, JSValue value)
{
    uint32_t tag;

 redo:
    tag = value.normTag();
    switch((int)(tag)) {
    case JS_TAG_INT:
    case JS_TAG_BOOL:
        value = context->NewBigInt64(value.as_int());
        break;
    case JS_TAG_SHORT_BIG_INT:
    case JS_TAG_BIG_INT:
        break;
    case JS_TAG_FLOAT64:
        {
            double d = value.asFloat64();
            JSBigInt *r;
            int result;
            r = jsBigintFromFloat64(context, &result, d);
            if (!r) {
                if (result == 0) {
                    value = JS_EXCEPTION;
                } else if (result == 1) {
                    value = context->ThrowRangeError("cannot convert to BigInt: not an integer");
                } else {
                    value = context->ThrowRangeError("cannot convert NaN or Infinity to BigInt");                }
            } else {
                value = JS_CompactBigInt(context, r);
            }
        }
        break;
    case JS_TAG_STRING:
    case JS_TAG_STRING_ROPE:
        value = JS_StringToBigIntErr(context, value);
        break;
    case JS_TAG_OBJECT:
        value = JS_ToPrimitiveFree(context, value, JS_HINT_NUMBER);
        if (JS_IsException(value))
            break;
        goto redo;
    case JS_TAG_NULL:
    case JS_TAG_UNDEFINED:
    default:
        context->FreeValue(value);
        return context->ThrowTypeError("cannot convert to BigInt");
    }
    return value;
}

static JSValue jsBigintConstructor(JSContext *context,
                                     JSValueConst new_target,
                                     int argumentCount, JSValueConst *argumentValues)
{
    if (!JS_IsUndefined(new_target))
        return context->ThrowTypeErrorNotAConstructor(new_target);
    return JS_ToBigIntCtorFree(context, context->DupValue(argumentValues[0]));
}

static JSValue js_thisBigIntValue(JSContext *context, JSValueConst thisValue)
{
    if (context->IsBigInt(thisValue))
        return context->DupValue(thisValue);

    if (thisValue.tag() == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(thisValue);
        if (p->class_id == JS_CLASS_BIG_INT) {
            if (context->IsBigInt(p->u.objectData))
                return context->DupValue(p->u.objectData);
        }
    }
    return context->ThrowTypeError("not a BigInt");
}

static JSValue js_bigint_toString(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    JSValue value;
    int base;
    JSValue returnValue;

    value = js_thisBigIntValue(context, thisValue);
    if (JS_IsException(value))
        return value;
    if (argumentCount == 0 || JS_IsUndefined(argumentValues[0])) {
        base = 10;
    } else {
        base = jsGetRadix(context, argumentValues[0]);
        if (base < 0)
            goto fail;
    }
    returnValue = jsBigintToString1(context, value, base);
    context->FreeValue(value);
    return returnValue;
 fail:
    context->FreeValue(value);
    return JS_EXCEPTION;
}

static JSValue js_bigint_toLocaleString(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    if (context->localeCallbacks && context->localeCallbacks->bigint_toLocaleString) {
        JSValue value, returnValue;

        value = js_thisBigIntValue(context, thisValue);
        if (JS_IsException(value))
            return value;
        returnValue = context->localeCallbacks->bigint_toLocaleString(context, value, argumentCount, argumentValues);
        context->FreeValue(value);
        return returnValue;
    }
    
    return js_bigint_toString(context, thisValue, 0, NULL);
}

static JSValue js_bigint_valueOf(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    return js_thisBigIntValue(context, thisValue);
}

static JSValue js_bigint_asUintN(JSContext *context,
                                  JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues, int asIntN)
{
    uint64_t bits;
    JSValue result, a;
    JSBigInt *p;
    JSBigIntBuf buffer;
    
    if (context->ToIndex(&bits, argumentValues[0]))
        return JS_EXCEPTION;
    a = JS_ToBigInt(context, argumentValues[1]);
    if (JS_IsException(a))
        return JS_EXCEPTION;
    if (bits == 0) {
        context->FreeValue(a);
        result = __JS_NewShortBigInt(context, 0);
    } else if (a.tag() == JS_TAG_SHORT_BIG_INT) {
        /* fast case */
        jsSlimbT sv = a.asShortBigInt();
        if (bits >= JS_SHORT_BIG_INT_BITS) {
            if (!asIntN && sv < 0) {
                p = jsBigintSetShort(&buffer, a);
                goto slowCase;
            } else {
                result = a;
            }
        } else {
            uint64_t v = sv;
            int shift;
            shift = 64 - bits;
            v = v << shift;
            if (asIntN)
                v = (int64_t)v >> shift;
            else
                v = v >> shift;
            result = __JS_NewShortBigInt(context, v);
        }
    } else {
        JSBigInt *r;
        p = (JSBigInt *)a.asPointer();
        if (bits >= p->length * JS_LIMB_BITS && (asIntN || !jsBigintSign(p))) {
            result = a;
        } else {
            uint64_t len64;
            int length, shift, i, l, is_neg;
            jsLimbT v;
        slowCase:
            is_neg = jsBigintSign(p);
            len64 = (bits + JS_LIMB_BITS - 1) / JS_LIMB_BITS;
            length = minimumInt64(len64, INT32_MAX);
            r = jsBigintNew(context, length);
            if (!r) {
                context->FreeValue(a);
                return JS_EXCEPTION;
            }
            /* sign extend */
            r->length = length;
            l = minimumInt(length, p->length);
            for(i = 0; i < l; i++)
                r->tab[i] = p->tab[i];
            for(i = l; i < length; i++)
                r->tab[i] = -is_neg;

            shift = (-bits) & (JS_LIMB_BITS - 1);
            /* 0 <= shift <= JS_LIMB_BITS - 1 */
            v = r->tab[length - 1] << shift;
            if (asIntN)
                v = (jsSlimbT)v >> shift;
            else
                v = v >> shift;
            r->tab[length - 1] = v;
            
            if (!asIntN) {
                r = jsBigintExtend(context, r, 0);
                if (!r) {
                    context->FreeValue(a);
                    return JS_EXCEPTION;
                }
            } else {
                r = jsBigintNormalize(context, r);
            }
            context->FreeValue(a);
            result = JS_CompactBigInt(context, r);
        }
    }
    return result;
}

static const JSCFunctionListEntry jsBigintFunctions[] = {
    JS_CFUNC_MAGIC_DEF("asUintN", 2, js_bigint_asUintN, 0 ),
    JS_CFUNC_MAGIC_DEF("asIntN", 2, js_bigint_asUintN, 1 ),
};

static const JSCFunctionListEntry jsBigintPrototypeFunctions[] = {
    JS_CFUNC_DEF("toString", 0, js_bigint_toString ),
    JS_CFUNC_DEF("toLocaleString", 0, js_bigint_toLocaleString ),
    JS_CFUNC_DEF("valueOf", 0, js_bigint_valueOf ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "BigInt", JS_PROP_CONFIGURABLE ),
};

static int JS_AddIntrinsicBigInt(JSContext *context)
{
    JSValue obj1;

    obj1 = context->NewCConstructor(JS_CLASS_BIG_INT, CSTR("BigInt"),
                                     jsBigintConstructor, 1, JS_CFUNC_constructor_or_func, 0,
                                     JS_UNDEFINED,
                                     jsBigintFunctions, countof(jsBigintFunctions),
                                     jsBigintPrototypeFunctions, countof(jsBigintPrototypeFunctions),
                                     0);
    if (JS_IsException(obj1))
        return -1;
    context->FreeValue(obj1);
    return 0;
}

/* Minimum amount of objects to be able to compile code and display
   error messages. */
int JS_AddIntrinsicBasicObjects(JSContext *context)
{
    JSValue object;
    JSCFunctionType ft;
    int i;

    /* warning: ordering is tricky */
    context->classPrototype[JS_CLASS_OBJECT] =
        JS_NewObjectProtoClassAlloc(context, JS_NULL, JS_CLASS_OBJECT,
                                    countof(jsObjectPrototypeFunctions) + 1);
    if (JS_IsException(context->classPrototype[JS_CLASS_OBJECT]))
        return -1;
    JS_SetImmutablePrototype(context, context->classPrototype[JS_CLASS_OBJECT]);

    /* 2 more properties: caller and arguments */
    context->functionPrototype = JS_NewCFunction3(context, jsFunctionPrototype, CSTR(""), 0,
                                           JS_CFUNC_generic, 0,
                                           context->classPrototype[JS_CLASS_OBJECT],
                                           countof(jsFunctionPrototypeFunctions) + 3 + 2);
    if (JS_IsException(context->functionPrototype))
        return -1;
    context->classPrototype[JS_CLASS_BYTECODE_FUNCTION] = context->DupValue(context->functionPrototype);

    context->globalObject = JS_NewObjectProtoClassAlloc(context, context->classPrototype[JS_CLASS_OBJECT],
                                                  JS_CLASS_GLOBAL_OBJECT, 64);
    if (JS_IsException(context->globalObject))
        return -1;
    {
        JSObject *p;
        object = JS_NewObjectProtoClassAlloc(context, JS_NULL, JS_CLASS_OBJECT, 4);
        p = JS_VALUE_GET_OBJ(context->globalObject);
        p->u.globalObject.uninitializedVariables = object;
    }
    context->globalVariableObject = JS_NewObjectProtoClassAlloc(context, JS_NULL,
                                                      JS_CLASS_OBJECT, 16);
    if (JS_IsException(context->globalVariableObject))
        return -1;

    /* Error */
    ft.generic_magic = jsErrorConstructor;
    object = context->NewCConstructor(JS_CLASS_ERROR, CSTR("Error"),
                                    ft.generic, 1, JS_CFUNC_constructor_or_func_magic, -1,
                                    JS_UNDEFINED,
                                    jsErrorFunctions, countof(jsErrorFunctions),
                                    jsErrorPrototypeFunctions, countof(jsErrorPrototypeFunctions),
                                    0);
    if (JS_IsException(object))
        return -1;

    for(i = 0; i < JS_NATIVE_ERROR_COUNT; i++) {
        JSValue functionObject;
        const JSCFunctionListEntry *funcs;
        int nArguments;
        char buffer[ATOM_GET_STR_BUF_SIZE];
        const char *name = JS_AtomGetStr(context, buffer, sizeof(buffer),
                                         JS_ATOM_EvalError + i);
        switch(i) {
        case JS_AGGREGATE_ERROR:
            nArguments = 2;
            break;
        case JS_SUPPRESSED_ERROR:
            nArguments = 3;
            break;
        default:
            nArguments = 1;
            break;
        }
        funcs = jsNativeErrorPrototypeFunctions + 2 * i;
        functionObject = context->NewCConstructor(-1, CString::FromNul(name, CSTRING_MAX_LEN),
                                      ft.generic, nArguments, JS_CFUNC_constructor_or_func_magic, i,
                                      object,
                                      NULL, 0,
                                      funcs, 2,
                                      0);
        if (JS_IsException(functionObject)) {
            context->FreeValue(object);
            return -1;
        }
        context->nativeErrorPrototype[i] = context->GetProperty(functionObject, JS_ATOM_prototype);
        context->FreeValue(functionObject);
        if (JS_IsException(context->nativeErrorPrototype[i])) {
            context->FreeValue(object);
            return -1;
        }
    }
    context->FreeValue(object);

    /* Array */
    object = context->NewCConstructor(JS_CLASS_ARRAY, CSTR("Array"),
                                    jsArrayConstructor, 1, JS_CFUNC_constructor_or_func, 0,
                                    JS_UNDEFINED,
                                    jsArrayFunctions, countof(jsArrayFunctions),
                                    jsArrayPrototypeFunctions, countof(jsArrayPrototypeFunctions),
                                    JS_NEW_CTOR_PROTO_CLASS);
    if (JS_IsException(object))
        return -1;
    context->arrayConstructor = object;

    {
        JSObject *p = JS_VALUE_GET_OBJ(context->classPrototype[JS_CLASS_ARRAY]);
        p->isStdArrayPrototype = TRUE;
    }
    
    context->arrayShape = jsNewShape2(context, getPrototypeObject(context->classPrototype[JS_CLASS_ARRAY]),
                                     JS_PROP_INITIAL_HASH_SIZE, 1);
    if (!context->arrayShape)
        return -1;
    if (addShapeProperty(context, &context->arrayShape, NULL,
                           JS_ATOM_length, JS_PROP_WRITABLE | JS_PROP_LENGTH))
        return -1;

    context->argumentsShape = jsNewShape2(context, getPrototypeObject(context->classPrototype[JS_CLASS_OBJECT]),
                                         JS_PROP_INITIAL_HASH_SIZE, 3);
    if (!context->argumentsShape)
        return -1;
    if (addShapeProperty(context, &context->argumentsShape, NULL,
                           JS_ATOM_length, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE))
        return -1;
    if (addShapeProperty(context, &context->argumentsShape, NULL,
                           JS_ATOM_Symbol_iterator, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE))
        return -1;
    if (addShapeProperty(context, &context->argumentsShape, NULL,
                           JS_ATOM_callee, JS_PROP_GETSET))
        return -1;

    context->mappedArgumentsShape = jsNewShape2(context, getPrototypeObject(context->classPrototype[JS_CLASS_OBJECT]),
                                         JS_PROP_INITIAL_HASH_SIZE, 3);
    if (!context->mappedArgumentsShape)
        return -1;
    if (addShapeProperty(context, &context->mappedArgumentsShape, NULL,
                           JS_ATOM_length, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE))
        return -1;
    if (addShapeProperty(context, &context->mappedArgumentsShape, NULL,
                           JS_ATOM_Symbol_iterator, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE))
        return -1;
    if (addShapeProperty(context, &context->mappedArgumentsShape, NULL,
                           JS_ATOM_callee, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE))
        return -1;
    
    return 0;
}

int JSContext::AddIntrinsicBaseObjects()
{
    JSContext *context = this;
    JSValue obj1, obj2;
    JSCFunctionType ft;

    context->throwTypeError = context->NewCFunction(jsThrowTypeError, CString(), 0);
    if (JS_IsException(context->throwTypeError))
        return -1;
    /* add caller and arguments properties to throw a TypeError */
    if (context->DefineProperty(context->functionPrototype, JS_ATOM_caller, JS_UNDEFINED,
                          context->throwTypeError, context->throwTypeError,
                          JS_PROP_HAS_GET | JS_PROP_HAS_SET |
                          JS_PROP_HAS_CONFIGURABLE | JS_PROP_CONFIGURABLE) < 0)
        return -1;
    if (context->DefineProperty(context->functionPrototype, JS_ATOM_arguments, JS_UNDEFINED,
                          context->throwTypeError, context->throwTypeError,
                          JS_PROP_HAS_GET | JS_PROP_HAS_SET |
                          JS_PROP_HAS_CONFIGURABLE | JS_PROP_CONFIGURABLE) < 0)
        return -1;
    context->FreeValue(jsObjectSeal(context, JS_UNDEFINED, 1, (JSValueConst *)&context->throwTypeError, 1));

    /* Object */
    obj1 = context->NewCConstructor(JS_CLASS_OBJECT, CSTR("Object"),
                              jsObjectConstructor, 1, JS_CFUNC_constructor_or_func, 0,
                              JS_UNDEFINED,
                              jsObjectFunctions, countof(jsObjectFunctions),
                              jsObjectPrototypeFunctions, countof(jsObjectPrototypeFunctions),
                              JS_NEW_CTOR_PROTO_EXIST);
    if (JS_IsException(obj1))
        return -1;
    context->FreeValue(obj1);
    
    /* Function */
    ft.generic_magic = jsFunctionConstructor;
    obj1 = context->NewCConstructor(JS_CLASS_BYTECODE_FUNCTION, CSTR("Function"),
                              ft.generic, 1, JS_CFUNC_constructor_or_func_magic, JS_FUNC_NORMAL,
                              JS_UNDEFINED,
                              NULL, 0,
                              jsFunctionPrototypeFunctions, countof(jsFunctionPrototypeFunctions),
                              JS_NEW_CTOR_PROTO_EXIST);
    if (JS_IsException(obj1))
        return -1;
    context->functionConstructor = obj1;

    /* Iterator */
    obj2 = context->NewCConstructor(JS_CLASS_ITERATOR, CSTR("Iterator"),
                                     jsIteratorConstructor, 0, JS_CFUNC_constructor_or_func, 0,
                                     JS_UNDEFINED,
                                     jsIteratorFunctions, countof(jsIteratorFunctions),
                                     jsIteratorPrototypeFunctions, countof(jsIteratorPrototypeFunctions),
                                     0);
    if (JS_IsException(obj2))
        return -1;
    // quirk: Iterator.prototype.constructor is an accessor property
    // TODO(bnoordhuis) mildly inefficient because JS_NewGlobalCConstructor
    // first creates a .constructor value property that we then replace with
    // an accessor
    obj1 = context->NewCFunctionData(jsIteratorConstructorGetset,
                               0, 0, 1, (JSValueConst *)&obj2);
    if (JS_IsException(obj1)) {
        context->FreeValue(obj2);
        return -1;
    }
    if (context->DefineProperty(context->classPrototype[JS_CLASS_ITERATOR],
                          JS_ATOM_constructor, JS_UNDEFINED,
                          obj1, obj1,
                          JS_PROP_HAS_GET | JS_PROP_HAS_SET | JS_PROP_CONFIGURABLE) < 0) {
        context->FreeValue(obj2);
        context->FreeValue(obj1);
        return -1;
    }
    context->FreeValue(obj1);
    context->iteratorConstructor = obj2;
    
    context->classPrototype[JS_CLASS_ITERATOR_HELPER] =
        JS_NewObjectProtoList(context, context->classPrototype[JS_CLASS_ITERATOR], 
                              jsIteratorHelperPrototypeFunctions,
                              countof(jsIteratorHelperPrototypeFunctions));
    if (JS_IsException(context->classPrototype[JS_CLASS_ITERATOR_HELPER]))
        return -1;
    context->classPrototype[JS_CLASS_ITERATOR_CONCAT] =
        context->DupValue(context->classPrototype[JS_CLASS_ITERATOR_HELPER]);
    /* the zip iterators share the iterator helper prototype */
    context->classPrototype[JS_CLASS_ITERATOR_ZIP] =
        context->DupValue(context->classPrototype[JS_CLASS_ITERATOR_HELPER]);
                       
    context->classPrototype[JS_CLASS_ITERATOR_WRAP] =
        JS_NewObjectProtoList(context, context->classPrototype[JS_CLASS_ITERATOR], 
                              jsIteratorWrapPrototypeFunctions,
                              countof(jsIteratorWrapPrototypeFunctions));
    if (JS_IsException(context->classPrototype[JS_CLASS_ITERATOR_WRAP]))
        return -1;

    /* needed to initialize arguments[Symbol.iterator] */
    context->arrayPrototypeValues =
        context->GetProperty(context->classPrototype[JS_CLASS_ARRAY], JS_ATOM_values);
    if (JS_IsException(context->arrayPrototypeValues))
        return -1;

    context->classPrototype[JS_CLASS_ARRAY_ITERATOR] =
        JS_NewObjectProtoList(context, context->classPrototype[JS_CLASS_ITERATOR], 
                              jsArrayIteratorPrototypeFunctions,
                              countof(jsArrayIteratorPrototypeFunctions));
    if (JS_IsException(context->classPrototype[JS_CLASS_ARRAY_ITERATOR]))
        return -1;

    /* parseFloat and parseInteger must be defined before Number
       because of the Number.parseFloat and Number.parseInteger
       aliases */
    if (context->SetPropertyFunctionList(context->globalObject, jsGlobalFunctions,
                                   countof(jsGlobalFunctions)))
        return -1;

    /* Number */
    obj1 = context->NewCConstructor(JS_CLASS_NUMBER, CSTR("Number"),
                                     jsNumberConstructor, 1, JS_CFUNC_constructor_or_func, 0,
                                     JS_UNDEFINED,
                                     jsNumberFunctions, countof(jsNumberFunctions),
                                     jsNumberPrototypeFunctions, countof(jsNumberPrototypeFunctions),
                                     JS_NEW_CTOR_PROTO_CLASS);
    if (JS_IsException(obj1))
        return -1;
    context->FreeValue(obj1);
    if (JS_SetObjectData(context, context->classPrototype[JS_CLASS_NUMBER], context->NewInt32(0)))
        return -1;
    
    /* Boolean */
    obj1 = context->NewCConstructor(JS_CLASS_BOOLEAN, CSTR("Boolean"),
                                     jsBooleanConstructor, 1, JS_CFUNC_constructor_or_func, 0,
                                     JS_UNDEFINED,
                                     NULL, 0,
                                     jsBooleanPrototypeFunctions, countof(jsBooleanPrototypeFunctions),
                                     JS_NEW_CTOR_PROTO_CLASS);
    if (JS_IsException(obj1))
        return -1;
    context->FreeValue(obj1);
    if (JS_SetObjectData(context, context->classPrototype[JS_CLASS_BOOLEAN], context->NewBool(FALSE)))
        return -1;

    /* String */
    obj1 = context->NewCConstructor(JS_CLASS_STRING, CSTR("String"),
                                     jsStringConstructor, 1, JS_CFUNC_constructor_or_func, 0,
                                     JS_UNDEFINED,
                                     jsStringFunctions, countof(jsStringFunctions),
                                     jsStringPrototypeFunctions, countof(jsStringPrototypeFunctions),
                                     JS_NEW_CTOR_PROTO_CLASS);
    if (JS_IsException(obj1))
        return -1;
    context->FreeValue(obj1);
    if (JS_SetObjectData(context, context->classPrototype[JS_CLASS_STRING], context->AtomToString(JS_ATOM_empty_string)))
        return -1;

    context->classPrototype[JS_CLASS_STRING_ITERATOR] =
        JS_NewObjectProtoList(context, context->classPrototype[JS_CLASS_ITERATOR], 
                              jsStringIteratorPrototypeFunctions,
                              countof(jsStringIteratorPrototypeFunctions));
    if (JS_IsException(context->classPrototype[JS_CLASS_STRING_ITERATOR]))
        return -1;

    /* Math: create as autoinit object */
    jsRandomInitialize(context);
    if (context->SetPropertyFunctionList(context->globalObject, jsMathObject, countof(jsMathObject)))
        return -1;

    /* ES6 Reflect: create as autoinit object */
    if (context->SetPropertyFunctionList(context->globalObject, jsReflectObject, countof(jsReflectObject)))
        return -1;

    /* ES6 Symbol */
    obj1 = context->NewCConstructor(JS_CLASS_SYMBOL, CSTR("Symbol"),
                                     jsSymbolConstructor, 0, JS_CFUNC_constructor_or_func, 0,
                                     JS_UNDEFINED,
                                     jsSymbolFunctions, countof(jsSymbolFunctions),
                                     jsSymbolPrototypeFunctions, countof(jsSymbolPrototypeFunctions),
                                     0);
    if (JS_IsException(obj1))
        return -1;
    context->FreeValue(obj1);
    
    /* ES6 Generator */
    context->classPrototype[JS_CLASS_GENERATOR] =
        JS_NewObjectProtoList(context, context->classPrototype[JS_CLASS_ITERATOR],
                              jsGeneratorPrototypeFunctions,
                              countof(jsGeneratorPrototypeFunctions));
    if (JS_IsException(context->classPrototype[JS_CLASS_GENERATOR]))
        return -1;

    ft.generic_magic = jsFunctionConstructor;
    obj1 = context->NewCConstructor(JS_CLASS_GENERATOR_FUNCTION, CSTR("GeneratorFunction"),
                                     ft.generic, 1, JS_CFUNC_constructor_or_func_magic, JS_FUNC_GENERATOR,
                                     context->functionConstructor,
                                     NULL, 0,
                                     jsGeneratorFunctionPrototypeFunctions,
                                     countof(jsGeneratorFunctionPrototypeFunctions),
                                     JS_NEW_CTOR_NO_GLOBAL | JS_NEW_CTOR_READONLY);
    if (JS_IsException(obj1))
        return -1;
    context->FreeValue(obj1);
    if (JS_SetConstructor2(context, context->classPrototype[JS_CLASS_GENERATOR_FUNCTION],
                           context->classPrototype[JS_CLASS_GENERATOR],
                           JS_PROP_CONFIGURABLE, JS_PROP_CONFIGURABLE))
        return -1;
    
    ft.generic_magic = jsDisposableStackConstructor;
    obj1 = context->NewCConstructor(JS_CLASS_DISPOSABLE_STACK, CSTR("DisposableStack"),
                              ft.generic, 0, JS_CFUNC_constructor_or_func_magic, JS_CLASS_DISPOSABLE_STACK,
                              JS_UNDEFINED,
                              NULL, 0,
                              jsDisposableStackPrototypeFunctions,
                              countof(jsDisposableStackPrototypeFunctions),
                              0);
    if (JS_IsException(obj1))
        return -1;
    context->FreeValue(obj1);

    /* global properties */
    context->evalObject = context->GetProperty(context->globalObject, JS_ATOM_eval);
    if (JS_IsException(context->evalObject))
        return -1;
    
    if (JS_DefinePropertyValueC(context, context->globalObject, JS_ATOM_globalThis,
                                context->globalObject,
                                JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE) < 0)
        return -1;

    /* BigInt */
    if (JS_AddIntrinsicBigInt(context))
        return -1;
    return 0;
}
