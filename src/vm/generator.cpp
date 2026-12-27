/*
 * QuickJS Javascript Engine
 *
 * generators and async functions
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* JSAsyncFunctionState (used by generator and async functions) */
static JSAsyncFunctionState *asyncFunctionInitializeRegister(JSContext *context,
                                                 JSValueConst functionObject, JSValueConst this_obj,
                                                 int argumentCount, JSValueConst *argumentValues)
{
    JSAsyncFunctionState *s;
    JSObject *p = JS_VALUE_GET_OBJ(functionObject);
    JSFunctionBytecode *b = p->u.func.functionBytecode;
    JSVMCode *registerCode = b->vmCode;
    JSStackFrame *frame;
    size_t nvals = (size_t)registerCode->registerCount + (size_t)argumentCount + 2;
    int i;

    s = (JSAsyncFunctionState *)context->Malloc(sizeof(*s) + sizeof(JSValue) * nvals + sizeof(JSVarRef *) * b->variableReferenceCount);
    if (!s)
        return NULL;
    memset(s, 0, sizeof(*s));
    jsRegisterCode(s)->ref_count = 1;
    addGcObject(context->runtime, &s->header, JS_GC_OBJ_TYPE_ASYNC_FUNCTION);

    frame = &s->frame;
    frame->jsMode = b->jsMode | JS_MODE_ASYNC;
    frame->currentProgramCounter = b->byteCodeBuffer;
    frame->argumentBuffer = (JSValue *)(s + 1);
    frame->currentFunction = context->DupValue(functionObject);
    s->thisValue = context->DupValue(this_obj);
    s->argumentCount = argumentCount;
    s->is_reg = 1;
    frame->arg_count = b->arg_count;
    frame->variableBuffer = frame->argumentBuffer + b->arg_count;
    frame->currentStackPointer = frame->argumentBuffer + nvals - 1; /* after the first mailbox value */
    frame->variableReferences = (JSVarRef **)(frame->argumentBuffer + nvals);
    for (i = 0; i < b->variableReferenceCount; i++)
        frame->variableReferences[i] = NULL;
    for (i = 0; i < (int)nvals; i++)
        frame->argumentBuffer[i] = JS_UNDEFINED;
    for (i = 0; i < argumentCount; i++) {
        frame->argumentBuffer[registerCode->registerCount + i] = context->DupValue(argumentValues[i]);
        if (i < b->arg_count)
            frame->argumentBuffer[i] = context->DupValue(argumentValues[i]);
    }
    s->resolvingFunctions[0] = JS_UNDEFINED;
    s->resolvingFunctions[1] = JS_UNDEFINED;
    s->isCompleted = FALSE;
    return s;
}

static JSAsyncFunctionState *asyncFunctionInitialize(JSContext *context,
                                             JSValueConst functionObject, JSValueConst this_obj,
                                             int argumentCount, JSValueConst *argumentValues)
{
    JSFunctionBytecode *b = JS_VALUE_GET_OBJ(functionObject)->u.func.functionBytecode;

    if (jsVmReady(context, b))
        return asyncFunctionInitializeRegister(context, functionObject, this_obj, argumentCount, argumentValues);
    context->ThrowInternalError("the function cannot run on the register VM");
    return NULL;
}

static void asyncFunctionFreeFrame(JSRuntime *runtime, JSAsyncFunctionState *s)
{
    JSStackFrame *frame = &s->frame;
    JSValue *stackPointer;

    /* cannot free the function if it is running */
    assert(frame->currentStackPointer != NULL);
    for(stackPointer = frame->argumentBuffer; stackPointer < frame->currentStackPointer; stackPointer++) {
        runtime->FreeValue(*stackPointer);
    }
    runtime->FreeValue(frame->currentFunction);
    runtime->FreeValue(s->thisValue);
}

static JSValue asyncFunctionResume(JSContext *context, JSAsyncFunctionState *s)
{
    JSRuntime *runtime = context->runtime;
    JSStackFrame *frame = &s->frame;
    JSValue functionObject, returnValue;

    assert(!s->isCompleted);
    if (context->runtime->CheckStackOverflow(0)) {
        returnValue = context->ThrowStackOverflow();
    } else {
        /* the tag does not matter provided it is not an object */
        functionObject = JS_MKPTR(JS_TAG_INT, s);
        returnValue = JS_CallInternal(context, functionObject, s->thisValue, JS_UNDEFINED,
                              s->argumentCount, frame->argumentBuffer, JS_CALL_FLAG_GENERATOR);
    }
    if (JS_IsException(returnValue) || JS_IsUndefined(returnValue)) {
        JSObject *p;
        JSFunctionBytecode *b;
        
        p = JS_VALUE_GET_OBJ(frame->currentFunction);
        b = p->u.func.functionBytecode;
        
        if (JS_IsUndefined(returnValue)) {
            returnValue = frame->currentStackPointer[-1];
            frame->currentStackPointer[-1] = JS_UNDEFINED;
        }
        /* end of execution */
        s->isCompleted = TRUE;

        /* close the closure variables. */
        closeVariableReferences(runtime, b, frame);
        
        asyncFunctionFreeFrame(runtime, s);
    }
    return returnValue;
}

static void __async_func_free(JSRuntime *runtime, JSAsyncFunctionState *s)
{
    /* cannot close the closure variables here because it would
       potentially modify the object graph */
    if (!s->isCompleted) {
        asyncFunctionFreeFrame(runtime, s);
    }

    runtime->FreeValue(s->resolvingFunctions[0]);
    runtime->FreeValue(s->resolvingFunctions[1]);

    removeGcObject(&s->header);
    if (runtime->gcPhase == JSGCPhaseEnum::JS_GC_PHASE_REMOVE_CYCLES && jsRegisterCode(s)->ref_count != 0) {
        listAddTail(&s->header.link, &runtime->gcZeroReferenceCountList);
    } else {
        runtime->Free(s);
    }
}

static void asyncFunctionFree(JSRuntime *runtime, JSAsyncFunctionState *s)
{
    if (--jsRegisterCode(s)->ref_count == 0) {
        if (runtime->gcPhase != JSGCPhaseEnum::JS_GC_PHASE_REMOVE_CYCLES) {
            listDel(&s->header.link);
            listAdd(&s->header.link, &runtime->gcZeroReferenceCountList);
            if (runtime->gcPhase == JSGCPhaseEnum::JS_GC_PHASE_NONE) {
                freeZeroRefcount(runtime);
            }
        }
    }
}

/* Generators */

static void freeGeneratorStackRuntime(JSRuntime *runtime, JSGeneratorData *s)
{
    if (s->state == JSGeneratorStateEnum::JS_GENERATOR_STATE_COMPLETED)
        return;
    if (s->functionState) {
        asyncFunctionFree(runtime, s->functionState);
        s->functionState = NULL;
    }
    s->state = JSGeneratorStateEnum::JS_GENERATOR_STATE_COMPLETED;
}

static void jsGeneratorFinalizer(JSRuntime *runtime, JSValue object)
{
    JSGeneratorData *s = (JSGeneratorData *)JS_GetOpaque(object, JS_CLASS_GENERATOR);

    if (s) {
        freeGeneratorStackRuntime(runtime, s);
        runtime->Free(s);
    }
}

static void freeGeneratorStack(JSContext *context, JSGeneratorData *s)
{
    freeGeneratorStackRuntime(context->runtime, s);
}

static void jsGeneratorMark(JSRuntime *runtime, JSValueConst value,
                              JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSGeneratorData *s = p->u.generatorData;

    if (!s || !s->functionState)
        return;
    markFunction(runtime, &s->functionState->header);
}


JSValue jsGeneratorNext(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues,
                                 BOOL *pdone, int magic)
{
    JSGeneratorData *s = (JSGeneratorData *)JS_GetOpaque(thisValue, JS_CLASS_GENERATOR);
    JSStackFrame *frame;
    JSValue returnValue, functionReturnValue;

    *pdone = TRUE;
    if (!s)
        return context->ThrowTypeError("not a generator");
    switch(s->state) {
    default:
    case JSGeneratorStateEnum::JS_GENERATOR_STATE_SUSPENDED_START:
        frame = &s->functionState->frame;
        if (magic == GEN_MAGIC_NEXT) {
            goto execNoArgument;
        } else {
            freeGeneratorStack(context, s);
            goto done;
        }
        break;
    case JSGeneratorStateEnum::JS_GENERATOR_STATE_SUSPENDED_YIELD_STAR:
    case JSGeneratorStateEnum::JS_GENERATOR_STATE_SUSPENDED_YIELD:
        frame = &s->functionState->frame;
        /* cur_sp[-1] was set to JS_UNDEFINED in the previous call */
        returnValue = context->DupValue(argumentValues[0]);
        if (magic == GEN_MAGIC_THROW &&
            s->state == JSGeneratorStateEnum::JS_GENERATOR_STATE_SUSPENDED_YIELD) {
            context->Throw(returnValue);
            s->functionState->throwFlag = TRUE;
        } else {
            frame->currentStackPointer[-1] = returnValue;
            frame->currentStackPointer[0] = context->NewInt32(magic);
            frame->currentStackPointer++;
        execNoArgument:
            s->functionState->throwFlag = FALSE;
        }
        s->state = JSGeneratorStateEnum::JS_GENERATOR_STATE_EXECUTING;
        functionReturnValue = asyncFunctionResume(context, s->functionState);
        s->state = JSGeneratorStateEnum::JS_GENERATOR_STATE_SUSPENDED_YIELD;
        if (s->functionState->isCompleted) {
            /* finalize the execution in case of exception or normal return */
            freeGeneratorStack(context, s);
            return functionReturnValue;
        } else {
            assert(functionReturnValue.tag() == JS_TAG_INT);
            /* get the returned yield value at the top of the stack */
            returnValue = frame->currentStackPointer[-1];
            frame->currentStackPointer[-1] = JS_UNDEFINED;
            if (functionReturnValue.as_int() == FUNC_RET_YIELD_STAR) {
                s->state = JSGeneratorStateEnum::JS_GENERATOR_STATE_SUSPENDED_YIELD_STAR;
                /* return (value, done) object */
                *pdone = 2;
            } else {
                *pdone = FALSE;
            }
        }
        break;
    case JSGeneratorStateEnum::JS_GENERATOR_STATE_COMPLETED:
    done:
        /* execution is finished */
        switch(magic) {
        default:
        case GEN_MAGIC_NEXT:
            returnValue = JS_UNDEFINED;
            break;
        case GEN_MAGIC_RETURN:
            returnValue = context->DupValue(argumentValues[0]);
            break;
        case GEN_MAGIC_THROW:
            returnValue = context->Throw(context->DupValue(argumentValues[0]));
            break;
        }
        break;
    case JSGeneratorStateEnum::JS_GENERATOR_STATE_EXECUTING:
        returnValue = context->ThrowTypeError("cannot invoke a running generator");
        break;
    }
    return returnValue;
}

static JSValue jsGeneratorFunctionCall(JSContext *context, JSValueConst functionObject,
                                          JSValueConst this_obj,
                                          int argumentCount, JSValueConst *argumentValues,
                                          int flags)
{
    JSValue object, functionReturnValue;
    JSGeneratorData *s;

    s = (JSGeneratorData *)context->Mallocz(sizeof(*s));
    if (!s)
        return JS_EXCEPTION;
    s->state = JSGeneratorStateEnum::JS_GENERATOR_STATE_SUSPENDED_START;
    s->functionState = asyncFunctionInitialize(context, functionObject, this_obj, argumentCount, argumentValues);
    if (!s->functionState) {
        s->state = JSGeneratorStateEnum::JS_GENERATOR_STATE_COMPLETED;
        goto fail;
    }

    /* execute the function up to 'OP_initial_yield' */
    functionReturnValue = asyncFunctionResume(context, s->functionState);
    if (JS_IsException(functionReturnValue))
        goto fail;
    context->FreeValue(functionReturnValue);

    object = context->CreateFromConstructor(functionObject, JS_CLASS_GENERATOR);
    if (JS_IsException(object))
        goto fail;
    JS_SetOpaque(object, s);
    return object;
 fail:
    freeGeneratorStackRuntime(context->runtime, s);
    context->Free(s);
    return JS_EXCEPTION;
}

/* AsyncFunction */

void jsAsyncFunctionResolveFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSAsyncFunctionState *s = p->u.asyncFunctionData;
    if (s) {
        asyncFunctionFree(runtime, s);
    }
}

void jsAsyncFunctionResolveMark(JSRuntime *runtime, JSValueConst value,
                                           JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSAsyncFunctionState *s = p->u.asyncFunctionData;
    if (s) {
        markFunction(runtime, &s->header);
    }
}

static int jsAsyncFunctionResolveCreate(JSContext *context,
                                            JSAsyncFunctionState *s,
                                            JSValue *resolvingFunctions)
{
    int i;
    JSObject *p;

    for(i = 0; i < 2; i++) {
        resolvingFunctions[i] =
            context->NewObjectProtoClass(context->functionPrototype,
                                   JS_CLASS_ASYNC_FUNCTION_RESOLVE + i);
        if (JS_IsException(resolvingFunctions[i])) {
            if (i == 1)
                context->FreeValue(resolvingFunctions[0]);
            return -1;
        }
        p = JS_VALUE_GET_OBJ(resolvingFunctions[i]);
        jsRegisterCode(s)->ref_count++;
        p->u.asyncFunctionData = s;
    }
    return 0;
}

static void jsAsyncFunctionResume(JSContext *context, JSAsyncFunctionState *s)
{
    JSValue functionReturnValue, ret2;

    functionReturnValue = asyncFunctionResume(context, s);
    if (s->isCompleted) {
        if (JS_IsException(functionReturnValue)) {
            JSValue error;
        fail:
            error = context->GetException();
            ret2 = context->Call(s->resolvingFunctions[1], JS_UNDEFINED,
                           1, (JSValueConst *)&error);
            context->FreeValue(error);
            context->FreeValue(ret2); /* XXX: what to do if exception ? */
        } else {
            /* normal return */
            ret2 = context->Call(s->resolvingFunctions[0], JS_UNDEFINED,
                           1, (JSValueConst *)&functionReturnValue);
            context->FreeValue(functionReturnValue);
            context->FreeValue(ret2); /* XXX: what to do if exception ? */
        }
    } else {
        JSValue value, promise, resolvingFunctions[2], resolvingFuncs1[2];
        int i, result;

        value = s->frame.currentStackPointer[-1];
        s->frame.currentStackPointer[-1] = JS_UNDEFINED;

        /* await */
        context->FreeValue(functionReturnValue); /* not used */
        promise = jsPromiseResolve(context, context->promiseConstructor,
                                     1, (JSValueConst *)&value, 0);
        context->FreeValue(value);
        if (JS_IsException(promise))
            goto fail;
        if (jsAsyncFunctionResolveCreate(context, s, resolvingFunctions)) {
            context->FreeValue(promise);
            goto fail;
        }

        /* Note: no need to create 'thrownawayCapability' as in
           the spec */
        for(i = 0; i < 2; i++)
            resolvingFuncs1[i] = JS_UNDEFINED;
        result = performPromiseThen(context, promise,
                                   (JSValueConst *)resolvingFunctions,
                                   (JSValueConst *)resolvingFuncs1);
        context->FreeValue(promise);
        for(i = 0; i < 2; i++)
            context->FreeValue(resolvingFunctions[i]);
        if (result)
            goto fail;
    }
}

JSValue jsAsyncFunctionResolveCall(JSContext *context,
                                              JSValueConst functionObject,
                                              JSValueConst this_obj,
                                              int argumentCount, JSValueConst *argumentValues,
                                              int flags)
{
    JSObject *p = JS_VALUE_GET_OBJ(functionObject);
    JSAsyncFunctionState *s = p->u.asyncFunctionData;
    BOOL isReject = p->class_id - JS_CLASS_ASYNC_FUNCTION_RESOLVE;
    JSValueConst argument;

    if (argumentCount > 0)
        argument = argumentValues[0];
    else
        argument = JS_UNDEFINED;
    s->throwFlag = isReject;
    if (isReject) {
        context->Throw(context->DupValue(argument));
    } else {
        /* return value of await */
        s->frame.currentStackPointer[-1] = context->DupValue(argument);
    }
    jsAsyncFunctionResume(context, s);
    return JS_UNDEFINED;
}

/* Run the part of a module function that initializes its variables and hoisted functions
   (it is called with this = true, and returns before the module body runs). */
static JSValue jsModuleInitializeCall(JSContext *context, JSValueConst functionObject)
{
    JSAsyncFunctionState *s = asyncFunctionInitialize(context, functionObject, JS_TRUE, 0, NULL);
    JSValue returnValue;

    if (!s)
        return JS_EXCEPTION;
    returnValue = asyncFunctionResume(context, s);
    asyncFunctionFree(context->runtime, s);
    return JS_IsException(returnValue) ? returnValue : JS_UNDEFINED;
}

JSValue jsAsyncFunctionCall(JSContext *context, JSValueConst functionObject,
                                      JSValueConst this_obj,
                                      int argumentCount, JSValueConst *argumentValues, int flags)
{
    JSValue promise;
    JSAsyncFunctionState *s;

    s = asyncFunctionInitialize(context, functionObject, this_obj, argumentCount, argumentValues);
    if (!s)
        return JS_EXCEPTION;

    promise = context->NewPromiseCapability(s->resolvingFunctions);
    if (JS_IsException(promise)) {
        asyncFunctionFree(context->runtime, s);
        return JS_EXCEPTION;
    }

    jsAsyncFunctionResume(context, s);

    asyncFunctionFree(context->runtime, s);

    return promise;
}

/* AsyncGenerator */

typedef struct JSAsyncGeneratorRequest {
    struct listHead link;
    /* completion */
    int completionType; /* GEN_MAGIC_x */
    JSValue result;
    /* promise capability */
    JSValue promise;
    JSValue resolvingFunctions[2];
} JSAsyncGeneratorRequest;

void JSRuntime::AsyncGeneratorFree(JSAsyncGeneratorData *s)
{
    JSRuntime *runtime = this;
    struct listHead *el, *el1;
    JSAsyncGeneratorRequest *req;

    listForEachSafe(el, el1, &s->queue) {
        req = listEntry(el, JSAsyncGeneratorRequest, link);
        runtime->FreeValue(req->result);
        runtime->FreeValue(req->promise);
        runtime->FreeValue(req->resolvingFunctions[0]);
        runtime->FreeValue(req->resolvingFunctions[1]);
        runtime->Free(req);
    }
    if (s->functionState)
        asyncFunctionFree(runtime, s->functionState);
    runtime->Free(s);
}

void jsAsyncGeneratorFinalizer(JSRuntime *runtime, JSValue object)
{
    JSAsyncGeneratorData *s = (JSAsyncGeneratorData *)JS_GetOpaque(object, JS_CLASS_ASYNC_GENERATOR);

    if (s) {
        runtime->AsyncGeneratorFree(s);
    }
}

void jsAsyncGeneratorMark(JSRuntime *runtime, JSValueConst value,
                                    JS_MarkFunc *markFunction)
{
    JSAsyncGeneratorData *s = (JSAsyncGeneratorData *)JS_GetOpaque(value, JS_CLASS_ASYNC_GENERATOR);
    struct listHead *el;
    JSAsyncGeneratorRequest *req;
    if (s) {
        listForEach(el, &s->queue) {
            req = listEntry(el, JSAsyncGeneratorRequest, link);
            runtime->MarkValue(req->result, markFunction);
            runtime->MarkValue(req->promise, markFunction);
            runtime->MarkValue(req->resolvingFunctions[0], markFunction);
            runtime->MarkValue(req->resolvingFunctions[1], markFunction);
        }
        if (s->functionState) {
            markFunction(runtime, &s->functionState->header);
        }
    }
}

static JSValue jsAsyncGeneratorResolveFunction(JSContext *context,
                                          JSValueConst this_obj,
                                          int argumentCount, JSValueConst *argumentValues,
                                          int magic, JSValue *functionData);

static int jsAsyncGeneratorResolveFunctionCreate(JSContext *context,
                                                      JSValueConst generator,
                                                      JSValue *resolvingFunctions,
                                                      BOOL isResumeNext)
{
    int i;
    JSValue func;

    for(i = 0; i < 2; i++) {
        func = context->NewCFunctionData(jsAsyncGeneratorResolveFunction, 1,
                                   i + isResumeNext * 2, 1, &generator);
        if (JS_IsException(func)) {
            if (i == 1)
                context->FreeValue(resolvingFunctions[0]);
            return -1;
        }
        resolvingFunctions[i] = func;
    }
    return 0;
}

static int jsAsyncGeneratorAwait(JSContext *context,
                                    JSAsyncGeneratorData *s,
                                    JSValueConst value)
{
    JSValue promise, resolvingFunctions[2], resolvingFuncs1[2];
    int i, result;

    promise = jsPromiseResolve(context, context->promiseConstructor,
                                 1, &value, 0);
    if (JS_IsException(promise))
        goto fail;

    if (jsAsyncGeneratorResolveFunctionCreate(context, JS_MKPTR(JS_TAG_OBJECT, s->generator),
                                                   resolvingFunctions, FALSE)) {
        context->FreeValue(promise);
        goto fail;
    }

    /* Note: no need to create 'thrownawayCapability' as in
       the spec */
    for(i = 0; i < 2; i++)
        resolvingFuncs1[i] = JS_UNDEFINED;
    result = performPromiseThen(context, promise,
                               (JSValueConst *)resolvingFunctions,
                               (JSValueConst *)resolvingFuncs1);
    context->FreeValue(promise);
    for(i = 0; i < 2; i++)
        context->FreeValue(resolvingFunctions[i]);
    if (result)
        goto fail;
    return 0;
 fail:
    return -1;
}

static void jsAsyncGeneratorResolveOrReject(JSContext *context,
                                                 JSAsyncGeneratorData *s,
                                                 JSValueConst result,
                                                 int isReject)
{
    JSAsyncGeneratorRequest *next;
    JSValue returnValue;

    next = listEntry(s->queue.next, JSAsyncGeneratorRequest, link);
    listDel(&next->link);
    returnValue = context->Call(next->resolvingFunctions[isReject], JS_UNDEFINED, 1,
                  &result);
    context->FreeValue(returnValue);
    context->FreeValue(next->result);
    context->FreeValue(next->promise);
    context->FreeValue(next->resolvingFunctions[0]);
    context->FreeValue(next->resolvingFunctions[1]);
    context->Free(next);
}

static void jsAsyncGeneratorResolve(JSContext *context,
                                       JSAsyncGeneratorData *s,
                                       JSValueConst value,
                                       BOOL done)
{
    JSValue result;
    result = jsCreateIteratorResult(context, context->DupValue(value), done);
    /* XXX: better exception handling ? */
    jsAsyncGeneratorResolveOrReject(context, s, result, 0);
    context->FreeValue(result);
 }

static void jsAsyncGeneratorReject(JSContext *context,
                                       JSAsyncGeneratorData *s,
                                       JSValueConst exception)
{
    jsAsyncGeneratorResolveOrReject(context, s, exception, 1);
}

static void jsAsyncGeneratorComplete(JSContext *context,
                                        JSAsyncGeneratorData *s)
{
    if (s->state != JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_COMPLETED) {
        s->state = JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_COMPLETED;
        asyncFunctionFree(context->runtime, s->functionState);
        s->functionState = NULL;
    }
}

static int jsAsyncGeneratorCompletedReturn(JSContext *context,
                                               JSAsyncGeneratorData *s,
                                               JSValueConst value)
{
    JSValue promise, resolvingFunctions[2], resolvingFuncs1[2];
    int result;

    // Can fail looking up JS_ATOM_constructor when is_reject==0.
    promise = jsPromiseResolve(context, context->promiseConstructor, 1, &value,
                                 /*is_reject*/0);
    // A poisoned .constructor property is observable and the resulting
    // exception should be delivered to the catch handler.
    if (JS_IsException(promise)) {
        JSValue error = context->GetException();
        promise = jsPromiseResolve(context, context->promiseConstructor, 1, (JSValueConst *)&error,
                                     /*is_reject*/1);
        context->FreeValue(error);
        if (JS_IsException(promise))
            return -1;
    }
    if (jsAsyncGeneratorResolveFunctionCreate(context,
                                                   JS_MKPTR(JS_TAG_OBJECT, s->generator),
                                                   resolvingFuncs1,
                                                   TRUE)) {
        context->FreeValue(promise);
        return -1;
    }
    resolvingFunctions[0] = JS_UNDEFINED;
    resolvingFunctions[1] = JS_UNDEFINED;
    result = performPromiseThen(context, promise,
                               (JSValueConst *)resolvingFuncs1,
                               (JSValueConst *)resolvingFunctions);
    context->FreeValue(resolvingFuncs1[0]);
    context->FreeValue(resolvingFuncs1[1]);
    context->FreeValue(promise);
    return result;
}

static void jsAsyncGeneratorResumeNext(JSContext *context,
                                           JSAsyncGeneratorData *s)
{
    JSAsyncGeneratorRequest *next;
    JSValue functionReturnValue, value;

    for(;;) {
        if (listEmpty(&s->queue))
            break;
        next = listEntry(s->queue.next, JSAsyncGeneratorRequest, link);
        switch(s->state) {
        case JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_EXECUTING:
            /* only happens when restarting execution after await() */
            goto resumeExec;
        case JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_AWAITING_RETURN:
            goto done;
        case JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_SUSPENDED_START:
            if (next->completionType == GEN_MAGIC_NEXT) {
                goto execNoArgument;
            } else {
                jsAsyncGeneratorComplete(context, s);
            }
            break;
        case JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_COMPLETED:
            if (next->completionType == GEN_MAGIC_NEXT) {
                jsAsyncGeneratorResolve(context, s, JS_UNDEFINED, TRUE);
            } else if (next->completionType == GEN_MAGIC_RETURN) {
                s->state = JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_AWAITING_RETURN;
                jsAsyncGeneratorCompletedReturn(context, s, next->result);
            } else {
                jsAsyncGeneratorReject(context, s, next->result);
            }
            goto done;
        case JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD:
        case JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD_STAR:
            value = context->DupValue(next->result);
            if (next->completionType == GEN_MAGIC_THROW &&
                s->state == JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD) {
                context->Throw(value);
                s->functionState->throwFlag = TRUE;
            } else {
                /* 'yield' returns a value. 'yield *' also returns a value
                   in case the 'throw' method is called */
                s->functionState->frame.currentStackPointer[-1] = value;
                s->functionState->frame.currentStackPointer[0] =
                    context->NewInt32(next->completionType);
                s->functionState->frame.currentStackPointer++;
            execNoArgument:
                s->functionState->throwFlag = FALSE;
            }
            s->state = JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_EXECUTING;
        resumeExec:
            functionReturnValue = asyncFunctionResume(context, s->functionState);
            if (s->functionState->isCompleted) {
                if (JS_IsException(functionReturnValue)) {
                    value = context->GetException();
                    jsAsyncGeneratorComplete(context, s);
                    jsAsyncGeneratorReject(context, s, value);
                    context->FreeValue(value);
                } else {
                    /* end of function */
                    jsAsyncGeneratorComplete(context, s);
                    jsAsyncGeneratorResolve(context, s, functionReturnValue, TRUE);
                    context->FreeValue(functionReturnValue);
                }
            } else {
                int functionReturnValueCode, returnValue;
                assert(functionReturnValue.tag() == JS_TAG_INT);
                functionReturnValueCode = functionReturnValue.as_int();
                value = s->functionState->frame.currentStackPointer[-1];
                s->functionState->frame.currentStackPointer[-1] = JS_UNDEFINED;
                switch(functionReturnValueCode) {
                case FUNC_RET_YIELD:
                case FUNC_RET_YIELD_STAR:
                    if (functionReturnValueCode == FUNC_RET_YIELD_STAR)
                        s->state = JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD_STAR;
                    else
                        s->state = JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD;
                    jsAsyncGeneratorResolve(context, s, value, FALSE);
                    context->FreeValue(value);
                    break;
                case FUNC_RET_AWAIT:
                    returnValue = jsAsyncGeneratorAwait(context, s, value);
                    context->FreeValue(value);
                    if (returnValue < 0) {
                        /* exception: throw it */
                        s->functionState->throwFlag = TRUE;
                        goto resumeExec;
                    }
                    goto done;
                default:
                    context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_async_generator_resume_next: unhandled func_ret_code");
                    context->FreeValue(value);
                    goto done;
                }
            }
            break;
        default:
            context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_async_generator_resume_next: unhandled state");
            goto done;
        }
    }
 done: ;
}

static JSValue jsAsyncGeneratorResolveFunction(JSContext *context,
                                                   JSValueConst this_obj,
                                                   int argumentCount, JSValueConst *argumentValues,
                                                   int magic, JSValue *functionData)
{
    BOOL isReject = magic & 1;
    JSAsyncGeneratorData *s = (JSAsyncGeneratorData *)JS_GetOpaque(functionData[0], JS_CLASS_ASYNC_GENERATOR);
    JSValueConst argument = argumentValues[0];

    /* XXX: what if s == NULL */

    if (magic >= 2) {
        /* resume next case in AWAITING_RETURN state */
        assert(s->state == JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_AWAITING_RETURN ||
               s->state == JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_COMPLETED);
        s->state = JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_COMPLETED;
        if (isReject) {
            jsAsyncGeneratorReject(context, s, argument);
        } else {
            jsAsyncGeneratorResolve(context, s, argument, TRUE);
        }
    } else if (s->state == JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_EXECUTING) {
        /* restart function execution after await() */
        s->functionState->throwFlag = isReject;
        if (isReject) {
            context->Throw(context->DupValue(argument));
        } else {
            /* return value of await */
            s->functionState->frame.currentStackPointer[-1] = context->DupValue(argument);
        }
        jsAsyncGeneratorResumeNext(context, s);
    }
    return JS_UNDEFINED;
}

/* magic = GEN_MAGIC_x */
JSValue jsAsyncGeneratorNext(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues,
                                       int magic)
{
    JSAsyncGeneratorData *s = (JSAsyncGeneratorData *)JS_GetOpaque(thisValue, JS_CLASS_ASYNC_GENERATOR);
    JSValue promise, resolvingFunctions[2];
    JSAsyncGeneratorRequest *req;

    promise = context->NewPromiseCapability(resolvingFunctions);
    if (JS_IsException(promise))
        return JS_EXCEPTION;
    if (!s) {
        JSValue error, res2;
        context->ThrowTypeError("not an AsyncGenerator object");
        error = context->GetException();
        res2 = context->Call(resolvingFunctions[1], JS_UNDEFINED,
                       1, (JSValueConst *)&error);
        context->FreeValue(error);
        context->FreeValue(res2);
        context->FreeValue(resolvingFunctions[0]);
        context->FreeValue(resolvingFunctions[1]);
        return promise;
    }
    req = (JSAsyncGeneratorRequest *)context->Mallocz(sizeof(*req));
    if (!req)
        goto fail;
    req->completionType = magic;
    req->result = context->DupValue(argumentValues[0]);
    req->promise = context->DupValue(promise);
    req->resolvingFunctions[0] = resolvingFunctions[0];
    req->resolvingFunctions[1] = resolvingFunctions[1];
    listAddTail(&req->link, &s->queue);
    if (s->state != JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_EXECUTING) {
        jsAsyncGeneratorResumeNext(context, s);
    }
    return promise;
 fail:
    context->FreeValue(resolvingFunctions[0]);
    context->FreeValue(resolvingFunctions[1]);
    context->FreeValue(promise);
    return JS_EXCEPTION;
}

JSValue jsAsyncGeneratorFunctionCall(JSContext *context, JSValueConst functionObject,
                                                JSValueConst this_obj,
                                                int argumentCount, JSValueConst *argumentValues,
                                                int flags)
{
    JSValue object, functionReturnValue;
    JSAsyncGeneratorData *s;

    s = (JSAsyncGeneratorData *)context->Mallocz(sizeof(*s));
    if (!s)
        return JS_EXCEPTION;
    s->state = JSAsyncGeneratorStateEnum::JS_ASYNC_GENERATOR_STATE_SUSPENDED_START;
    initializeListHead(&s->queue);
    s->functionState = asyncFunctionInitialize(context, functionObject, this_obj, argumentCount, argumentValues);
    if (!s->functionState)
        goto fail;
    /* execute the function up to 'OP_initial_yield' (no yield nor
       await are possible) */
    functionReturnValue = asyncFunctionResume(context, s->functionState);
    if (JS_IsException(functionReturnValue))
        goto fail;
    context->FreeValue(functionReturnValue);

    object = context->CreateFromConstructor(functionObject, JS_CLASS_ASYNC_GENERATOR);
    if (JS_IsException(object))
        goto fail;
    s->generator = JS_VALUE_GET_OBJ(object);
    JS_SetOpaque(object, s);
    return object;
 fail:
    context->runtime->AsyncGeneratorFree(s);
    return JS_EXCEPTION;
}
