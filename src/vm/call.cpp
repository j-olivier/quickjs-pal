/*
 * QuickJS Javascript Engine
 *
 * function calls and bytecode interpreter
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

static JSValue jsCallCFunction(JSContext *context, JSValueConst functionObject,
                                  JSValueConst this_obj,
                                  int argumentCount, JSValueConst *argumentValues, int flags)
{
    JSRuntime *runtime = context->runtime;
    JSCFunctionType func;
    JSObject *p;
    JSStackFrame frameS, *frame = &frameS, *previousFrame;
    JSValue ret_val;
    JSValueConst *argumentBuffer;
    uint8_t *stackMark;
    int arg_count, i;
    JSCFunctionEnum cproto;

    p = JS_VALUE_GET_OBJ(functionObject);
    cproto = (JSCFunctionEnum)p->u.cfunc.cproto;
    arg_count = p->u.cfunc.length;

    /* better to always check stack overflow */
    if (runtime->CheckStackOverflow(JS_CALL_STACK_OVERHEAD))
        return context->ThrowStackOverflow();

    previousFrame = runtime->currentStackFrame;
    frame->previousFrame = previousFrame;
    runtime->currentStackFrame = frame;
    context = p->u.cfunc.realm; /* change the current realm */
    frame->jsMode = 0;
    frame->currentFunction = (JSValue)functionObject;
    frame->arg_count = argumentCount;
    argumentBuffer = argumentValues;
    stackMark = runtime->callStackTop;

    if (unlikely(argumentCount < arg_count)) {
        /* ensure that at least argc_count arguments are readable */
        argumentBuffer = (JSValueConst *)runtime->CallStackAlloc(sizeof(argumentBuffer[0]) * arg_count);
        if (!argumentBuffer) {
            runtime->currentStackFrame = previousFrame;
            return context->ThrowStackOverflow();
        }
        for(i = 0; i < argumentCount; i++)
            argumentBuffer[i] = argumentValues[i];
        for(i = argumentCount; i < arg_count; i++)
            argumentBuffer[i] = JS_UNDEFINED;
        frame->arg_count = arg_count;
    }
    frame->argumentBuffer = (JSValue*)argumentBuffer;

    func = p->u.cfunc.cFunction;
    switch(cproto) {
    case JS_CFUNC_constructor:
    case JS_CFUNC_constructor_or_func:
        if (!(flags & JS_CALL_FLAG_CONSTRUCTOR)) {
            if (cproto == JS_CFUNC_constructor) {
            notAConstructor:
                ret_val = context->ThrowTypeError("must be called with new");
                break;
            } else {
                this_obj = JS_UNDEFINED;
            }
        }
        /* here this_obj is new_target */
        /* fall thru */
    case JS_CFUNC_generic:
        ret_val = func.generic(context, this_obj, argumentCount, argumentBuffer);
        break;
    case JS_CFUNC_constructor_or_func_flags:
        ret_val = func.constructor_or_func_flags(context, functionObject, this_obj, argumentCount, argumentBuffer, flags);
        break;
    case JS_CFUNC_constructor_magic:
    case JS_CFUNC_constructor_or_func_magic:
        if (!(flags & JS_CALL_FLAG_CONSTRUCTOR)) {
            if (cproto == JS_CFUNC_constructor_magic) {
                goto notAConstructor;
            } else {
                this_obj = JS_UNDEFINED;
            }
        }
        /* fall thru */
    case JS_CFUNC_generic_magic:
        ret_val = func.generic_magic(context, this_obj, argumentCount, argumentBuffer,
                                     p->u.cfunc.magic);
        break;
    case JS_CFUNC_getter:
        ret_val = func.getter(context, this_obj);
        break;
    case JS_CFUNC_setter:
        ret_val = func.setter(context, this_obj, argumentBuffer[0]);
        break;
    case JS_CFUNC_getter_magic:
        ret_val = func.getter_magic(context, this_obj, p->u.cfunc.magic);
        break;
    case JS_CFUNC_setter_magic:
        ret_val = func.setter_magic(context, this_obj, argumentBuffer[0], p->u.cfunc.magic);
        break;
    case JS_CFUNC_f_f:
        {
            double d1;

            if (unlikely(context->ToFloat64(&d1, argumentBuffer[0]))) {
                ret_val = JS_EXCEPTION;
                break;
            }
            ret_val = context->NewFloat64(func.f_f(d1));
        }
        break;
    case JS_CFUNC_f_f_f:
        {
            double d1, d2;

            if (unlikely(context->ToFloat64(&d1, argumentBuffer[0]))) {
                ret_val = JS_EXCEPTION;
                break;
            }
            if (unlikely(context->ToFloat64(&d2, argumentBuffer[1]))) {
                ret_val = JS_EXCEPTION;
                break;
            }
            ret_val = context->NewFloat64(func.f_f_f(d1, d2));
        }
        break;
    case JS_CFUNC_iterator_next:
        {
            int done;
            ret_val = func.iterator_next(context, this_obj, argumentCount, argumentBuffer,
                                         &done, p->u.cfunc.magic);
            if (!JS_IsException(ret_val) && done != 2) {
                ret_val = jsCreateIteratorResult(context, ret_val, done);
            }
        }
        break;
    default:
        ret_val = context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_call_c_function: unhandled cproto");
        break;
    }

    runtime->callStackTop = stackMark;
    runtime->currentStackFrame = frame->previousFrame;
    return ret_val;
}

static JSValue jsCallBoundFunction(JSContext *context, JSValueConst functionObject,
                                      JSValueConst this_obj,
                                      int argumentCount, JSValueConst *argumentValues, int flags)
{
    JSRuntime *runtime = context->runtime;
    JSObject *p;
    JSBoundFunction *bf;
    JSValueConst *argumentBuffer, new_target;
    uint8_t *stackMark;
    JSValue ret_val;
    int arg_count, i;

    p = JS_VALUE_GET_OBJ(functionObject);
    bf = p->u.boundFunction;
    arg_count = bf->argumentCount + argumentCount;
    if (runtime->CheckStackOverflow(JS_CALL_STACK_OVERHEAD))
        return context->ThrowStackOverflow();
    stackMark = runtime->callStackTop;
    argumentBuffer = (JSValueConst *)runtime->CallStackAlloc(sizeof(JSValue) * arg_count);
    if (!argumentBuffer)
        return context->ThrowStackOverflow();
    for(i = 0; i < bf->argumentCount; i++) {
        argumentBuffer[i] = bf->argumentValues[i];
    }
    for(i = 0; i < argumentCount; i++) {
        argumentBuffer[bf->argumentCount + i] = argumentValues[i];
    }
    if (flags & JS_CALL_FLAG_CONSTRUCTOR) {
        new_target = this_obj;
        if (jsSameValue(context, functionObject, new_target))
            new_target = bf->functionObject;
        ret_val = context->CallConstructor2(bf->functionObject, new_target,
                                      arg_count, argumentBuffer);
    } else {
        ret_val = context->Call(bf->functionObject, bf->thisValue,
                          arg_count, argumentBuffer);
    }
    runtime->callStackTop = stackMark;
    return ret_val;
}

/* argument of OP_special_object */
enum class OPSpecialObjectEnum : uint8_t {
    OP_SPECIAL_OBJECT_ARGUMENTS,
    OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS,
    OP_SPECIAL_OBJECT_THIS_FUNC,
    OP_SPECIAL_OBJECT_NEW_TARGET,
    OP_SPECIAL_OBJECT_HOME_OBJECT,
    OP_SPECIAL_OBJECT_VAR_OBJECT,
    OP_SPECIAL_OBJECT_IMPORT_META,
};

#define FUNC_RET_AWAIT         0
#define FUNC_RET_YIELD         1
#define FUNC_RET_YIELD_STAR    2
#define FUNC_RET_INITIAL_YIELD 3

/* codes of the throw_error operation and flags of the define_method operation: shared with
   the compiler */
#define JS_THROW_VAR_RO             0
#define JS_THROW_VAR_REDECL         1
#define JS_THROW_VAR_UNINITIALIZED  2
#define JS_THROW_ERROR_DELETE_SUPER   3
#define JS_THROW_ERROR_ITERATOR_THROW 4
#define JS_THROW_ERROR_INVALID_LVALUE_CALL 5
#define OP_DEFINE_METHOD_METHOD 0
#define OP_DEFINE_METHOD_GETTER 1
#define OP_DEFINE_METHOD_SETTER 2
#define OP_DEFINE_METHOD_ENUMERABLE 4

/* Every function runs on the register VM. A function whose bytecode cannot be converted
   (malformed code or a converter limit) fails with an InternalError instead of running. */
static JSValue JS_CallInternal(JSContext *callerContext, JSValueConst functionObject,
                               JSValueConst this_obj, JSValueConst new_target,
                               int argumentCount, JSValue *argumentValues, int flags)
{
    JSRuntime *runtime = callerContext->runtime;
    JSObject *p;
    JSFunctionBytecode *b;

    if (jsPollInterrupts(callerContext))
        return JS_EXCEPTION;
    if (unlikely(functionObject.tag() != JS_TAG_OBJECT)) {
        if (flags & JS_CALL_FLAG_GENERATOR) {
            JSAsyncFunctionState *s = (JSAsyncFunctionState *)functionObject.asPointer();
            if (s->is_reg)
                return jsVmResume(callerContext, s);
        }
        return callerContext->ThrowTypeError("not a function");
    }
    p = JS_VALUE_GET_OBJ(functionObject);
    if (unlikely(p->class_id != JS_CLASS_BYTECODE_FUNCTION)) {
        JSClassCall *callFunction = runtime->classArray[p->class_id].call;
        if (!callFunction)
            return callerContext->ThrowTypeError("not a function");
        return callFunction(callerContext, functionObject, this_obj, argumentCount,
                         (JSValueConst *)argumentValues, flags);
    }
    b = p->u.func.functionBytecode;
    if (likely(b->functionKind == JS_FUNC_NORMAL) && jsVmReady(callerContext, b))
        return jsVmCall(callerContext, functionObject, p, b, this_obj, new_target,
                           argumentCount, argumentValues, 0);
    return callerContext->ThrowInternalError("the function cannot run on the register VM (kind %d state %d)", (int)b->functionKind, (int)b->vmState);
}

JSValue JSContext::Call(JSValueConst functionObject, JSValueConst this_obj, int argumentCount, JSValueConst *argumentValues)
{
    JSContext *context = this;
    return JS_CallInternal(context, functionObject, this_obj, JS_UNDEFINED,
                           argumentCount, (JSValue *)argumentValues, JS_CALL_FLAG_COPY_ARGV);
}

JSValue JS_CallFree(JSContext *context, JSValue functionObject, JSValueConst this_obj,
                           int argumentCount, JSValueConst *argumentValues)
{
    JSValue result = JS_CallInternal(context, functionObject, this_obj, JS_UNDEFINED,
                                  argumentCount, (JSValue *)argumentValues, JS_CALL_FLAG_COPY_ARGV);
    context->FreeValue(functionObject);
    return result;
}

/* warning: the refcount of the context is not incremented. Return
   NULL in case of exception (case of revoked proxy only) */
JSContext *JS_GetFunctionRealm(JSContext *context, JSValueConst functionObject)
{
    JSObject *p;
    JSContext *realm;

    if (functionObject.tag() != JS_TAG_OBJECT)
        return context;
    p = JS_VALUE_GET_OBJ(functionObject);
    switch(p->class_id) {
    case JS_CLASS_C_FUNCTION:
        realm = p->u.cfunc.realm;
        break;
    case JS_CLASS_BYTECODE_FUNCTION:
    case JS_CLASS_GENERATOR_FUNCTION:
    case JS_CLASS_ASYNC_FUNCTION:
    case JS_CLASS_ASYNC_GENERATOR_FUNCTION:
        {
            JSFunctionBytecode *b;
            b = p->u.func.functionBytecode;
            realm = b->realm;
        }
        break;
    case JS_CLASS_PROXY:
        {
            JSProxyData *s = (JSProxyData *)p->u.opaque;
            if (!s)
                return context;
            if (s->isRevoked) {
                context->ThrowTypeErrorRevokedProxy();
                return NULL;
            } else {
                realm = JS_GetFunctionRealm(context, s->target);
            }
        }
        break;
    case JS_CLASS_BOUND_FUNCTION:
        {
            JSBoundFunction *bf = p->u.boundFunction;
            realm = JS_GetFunctionRealm(context, bf->functionObject);
        }
        break;
    default:
        realm = context;
        break;
    }
    return realm;
}

JSValue JSContext::CreateFromConstructor(JSValueConst constructor, int class_id)
{
    JSContext *context = this;
    JSValue prototype, object;
    JSContext *realm;

    if (JS_IsUndefined(constructor)) {
        prototype = context->DupValue(context->classPrototype[class_id]);
    } else {
        prototype = context->GetProperty(constructor, JS_ATOM_prototype);
        if (JS_IsException(prototype))
            return prototype;
        if (!JS_IsObject(prototype)) {
            context->FreeValue(prototype);
            realm = JS_GetFunctionRealm(context, constructor);
            if (!realm)
                return JS_EXCEPTION;
            prototype = context->DupValue(realm->classPrototype[class_id]);
        }
    }
    object = context->NewObjectProtoClass(prototype, class_id);
    context->FreeValue(prototype);
    return object;
}

/* argv[] is modified if (flags & JS_CALL_FLAG_COPY_ARGV) = 0. */
static JSValue JS_CallConstructorInternal(JSContext *context,
                                          JSValueConst functionObject,
                                          JSValueConst new_target,
                                          int argumentCount, JSValue *argumentValues, int flags)
{
    JSObject *p;
    JSFunctionBytecode *b;

    if (jsPollInterrupts(context))
        return JS_EXCEPTION;
    flags |= JS_CALL_FLAG_CONSTRUCTOR;
    if (unlikely(functionObject.tag() != JS_TAG_OBJECT))
        goto notAFunction;
    p = JS_VALUE_GET_OBJ(functionObject);
    if (unlikely(!p->is_constructor))
        return context->ThrowTypeErrorNotAConstructor(functionObject);
    if (unlikely(p->class_id != JS_CLASS_BYTECODE_FUNCTION)) {
        JSClassCall *callFunction;
        callFunction = context->runtime->classArray[p->class_id].call;
        if (!callFunction) {
        notAFunction:
            return context->ThrowTypeError("not a function");
        }
        return callFunction(context, functionObject, new_target, argumentCount,
                         (JSValueConst *)argumentValues, flags);
    }

    b = p->u.func.functionBytecode;
    if (b->isDerivedClassConstructor) {
        return JS_CallInternal(context, functionObject, JS_UNDEFINED, new_target, argumentCount, argumentValues, flags);
    } else {
        JSValue object, returnValue;
        /* legacy constructor behavior */
        object = context->CreateFromConstructor(new_target, JS_CLASS_OBJECT);
        if (JS_IsException(object))
            return JS_EXCEPTION;
        returnValue = JS_CallInternal(context, functionObject, object, new_target, argumentCount, argumentValues, flags);
        if (returnValue.tag() == JS_TAG_OBJECT ||
            JS_IsException(returnValue)) {
            context->FreeValue(object);
            return returnValue;
        } else {
            context->FreeValue(returnValue);
            return object;
        }
    }
}

JSValue JSContext::CallConstructor2(JSValueConst functionObject, JSValueConst new_target, int argumentCount, JSValueConst *argumentValues)
{
    JSContext *context = this;
    return JS_CallConstructorInternal(context, functionObject, new_target,
                                      argumentCount, (JSValue *)argumentValues,
                                      JS_CALL_FLAG_COPY_ARGV);
}

JSValue JSContext::CallConstructor(JSValueConst functionObject, int argumentCount, JSValueConst *argumentValues)
{
    JSContext *context = this;
    return JS_CallConstructorInternal(context, functionObject, functionObject,
                                      argumentCount, (JSValue *)argumentValues,
                                      JS_CALL_FLAG_COPY_ARGV);
}

JSValue JSContext::Invoke(JSValueConst thisValue, JSAtom atom, int argumentCount, JSValueConst *argumentValues)
{
    JSContext *context = this;
    JSValue functionObject;
    functionObject = context->GetProperty(thisValue, atom);
    if (JS_IsException(functionObject))
        return functionObject;
    return JS_CallFree(context, functionObject, thisValue, argumentCount, argumentValues);
}

JSValue JS_InvokeFree(JSContext *context, JSValue thisValue, JSAtom atom,
                             int argumentCount, JSValueConst *argumentValues)
{
    JSValue result = context->Invoke(thisValue, atom, argumentCount, argumentValues);
    context->FreeValue(thisValue);
    return result;
}
