/*
 * QuickJS Javascript Engine
 *
 * Promise and async iteration
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* forward declarations */
static void jsPromiseFinalizer(JSRuntime *runtime, JSValue value);
static void jsPromiseMark(JSRuntime *runtime, JSValueConst value,
                                JS_MarkFunc *markFunction);
static void jsPromiseResolveFunctionFinalizer(JSRuntime *runtime, JSValue value);
static void jsPromiseResolveFunctionMark(JSRuntime *runtime, JSValueConst value,
                                JS_MarkFunc *markFunction);
static JSValue jsNewPromiseCapability(JSContext *context,
                                         JSValue *resolvingFunctions,
                                         JSValueConst constructor);

/* Promise */

typedef struct JSPromiseReactionData {
    struct listHead link; /* not used in promise_reaction_job */
    JSValue resolvingFunctions[2];
    JSValue handler;
} JSPromiseReactionData;

JSPromiseStateEnum JSContext::PromiseState(JSValue promise)
{
    JSPromiseData *s = (JSPromiseData *)JS_GetOpaque(promise, JS_CLASS_PROMISE);
    if (!s)
        return (JSPromiseStateEnum)-1;
    return s->promiseState;
}

JSValue JSContext::PromiseResult(JSValue promise)
{
    JSContext *context = this;
    JSPromiseData *s = (JSPromiseData *)JS_GetOpaque(promise, JS_CLASS_PROMISE);
    if (!s)
        return JS_UNDEFINED;
    return context->DupValue(s->promiseResult);
}

static int jsCreateResolvingFunctions(JSContext *context, JSValue *arguments,
                                         JSValueConst promise);

static void promiseReactionDataFree(JSRuntime *runtime,
                                       JSPromiseReactionData *rd)
{
    runtime->FreeValue(rd->resolvingFunctions[0]);
    runtime->FreeValue(rd->resolvingFunctions[1]);
    runtime->FreeValue(rd->handler);
    runtime->Free(rd);
}

static JSValue promiseReactionJob(JSContext *context, int argumentCount,
                                    JSValueConst *argumentValues)
{
    JSValueConst handler, argument, func;
    JSValue result, res2;
    BOOL isReject;

    assert(argumentCount == 5);
    handler = argumentValues[2];
    isReject = context->ToBool(argumentValues[3]);
    argument = argumentValues[4];
#ifdef DUMP_PROMISE
    printf("promise_reaction_job: is_reject=%d\n", isReject);
#endif

    if (JS_IsUndefined(handler)) {
        if (isReject) {
            result = context->Throw(context->DupValue(argument));
        } else {
            result = context->DupValue(argument);
        }
    } else {
        result = context->Call(handler, JS_UNDEFINED, 1, &argument);
    }
    isReject = JS_IsException(result);
    if (isReject)
        result = context->GetException();
    func = argumentValues[isReject];
    /* as an extension, we support undefined as value to avoid
       creating a dummy promise in the 'await' implementation of async
       functions */
    if (!JS_IsUndefined(func)) {
        res2 = context->Call(func, JS_UNDEFINED,
                       1, (JSValueConst *)&result);
    } else {
        res2 = JS_UNDEFINED;
    }
    context->FreeValue(result);

    return res2;
}

void JSRuntime::SetHostPromiseRejectionTracker(JSHostPromiseRejectionTracker *cb, void *opaque)
{
    JSRuntime *runtime = this;
    runtime->hostPromiseRejectionTracker = cb;
    runtime->hostPromiseRejectionTrackerOpaque = opaque;
}

static void fulfillOrRejectPromise(JSContext *context, JSValueConst promise,
                                      JSValueConst value, BOOL isReject)
{
    JSPromiseData *s = (JSPromiseData *)JS_GetOpaque(promise, JS_CLASS_PROMISE);
    struct listHead *el, *el1;
    JSPromiseReactionData *rd;
    JSValueConst arguments[5];

    if (!s || s->promiseState != JS_PROMISE_PENDING)
        return; /* should never happen */
    set_value(context, &s->promiseResult, context->DupValue(value));
    s->promiseState = (JSPromiseStateEnum)(JS_PROMISE_FULFILLED + isReject);
#ifdef DUMP_PROMISE
    printf("fulfill_or_reject_promise: is_reject=%d\n", isReject);
#endif
    if (s->promiseState == JS_PROMISE_REJECTED && !s->isHandled) {
        JSRuntime *runtime = context->runtime;
        if (runtime->hostPromiseRejectionTracker) {
            runtime->hostPromiseRejectionTracker(context, promise, value, FALSE,
                                               runtime->hostPromiseRejectionTrackerOpaque);
        }
    }

    listForEachSafe(el, el1, &s->promiseReactions[isReject]) {
        rd = listEntry(el, JSPromiseReactionData, link);
        arguments[0] = rd->resolvingFunctions[0];
        arguments[1] = rd->resolvingFunctions[1];
        arguments[2] = rd->handler;
        arguments[3] = context->NewBool(isReject);
        arguments[4] = value;
        JS_EnqueueJob(context, promiseReactionJob, 5, arguments);
        listDel(&rd->link);
        promiseReactionDataFree(context->runtime, rd);
    }

    listForEachSafe(el, el1, &s->promiseReactions[1 - isReject]) {
        rd = listEntry(el, JSPromiseReactionData, link);
        listDel(&rd->link);
        promiseReactionDataFree(context->runtime, rd);
    }
}

static void rejectPromise(JSContext *context, JSValueConst promise,
                           JSValueConst value)
{
    fulfillOrRejectPromise(context, promise, value, TRUE);
}

static JSValue jsPromiseResolveThenableJob(JSContext *context,
                                               int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst promise, thenable, then;
    JSValue arguments[2], result;

#ifdef DUMP_PROMISE
    printf("js_promise_resolve_thenable_job\n");
#endif
    assert(argumentCount == 3);
    promise = argumentValues[0];
    thenable = argumentValues[1];
    then = argumentValues[2];
    if (jsCreateResolvingFunctions(context, arguments, promise) < 0)
        return JS_EXCEPTION;
    result = context->Call(then, thenable, 2, (JSValueConst *)arguments);
    if (JS_IsException(result)) {
        JSValue error = context->GetException();
        result = context->Call(arguments[1], JS_UNDEFINED, 1, (JSValueConst *)&error);
        context->FreeValue(error);
    }
    context->FreeValue(arguments[0]);
    context->FreeValue(arguments[1]);
    return result;
}

void JSRuntime::PromiseResolveFunctionFreeResolved(JSPromiseFunctionDataResolved *sr)
{
    JSRuntime *runtime = this;
    if (--sr->ref_count == 0) {
        runtime->Free(sr);
    }
}

static int jsCreateResolvingFunctions(JSContext *context,
                                         JSValue *resolvingFunctions,
                                         JSValueConst promise)

{
    JSValue object;
    JSPromiseFunctionData *s;
    JSPromiseFunctionDataResolved *sr;
    int i, returnValue;

    sr = (JSPromiseFunctionDataResolved *)context->Malloc(sizeof(*sr));
    if (!sr)
        return -1;
    sr->ref_count = 1;
    sr->alreadyResolved = FALSE; /* must be shared between the two functions */
    returnValue = 0;
    for(i = 0; i < 2; i++) {
        object = context->NewObjectProtoClass(context->functionPrototype,
                                     JS_CLASS_PROMISE_RESOLVE_FUNCTION + i);
        if (JS_IsException(object))
            goto fail;
        s = (JSPromiseFunctionData *)context->Malloc(sizeof(*s));
        if (!s) {
            context->FreeValue(object);
        fail:

            if (i != 0)
                context->FreeValue(resolvingFunctions[0]);
            returnValue = -1;
            break;
        }
        sr->ref_count++;
        s->presolved = sr;
        s->promise = context->DupValue(promise);
        JS_SetOpaque(object, s);
        jsFunctionSetProperties(context, object, JS_ATOM_empty_string, 1);
        resolvingFunctions[i] = object;
    }
    context->runtime->PromiseResolveFunctionFreeResolved(sr);
    return returnValue;
}

static void jsPromiseResolveFunctionFinalizer(JSRuntime *runtime, JSValue value)
{
    JSPromiseFunctionData *s = JS_VALUE_GET_OBJ(value)->u.promiseFunctionData;
    if (s) {
        runtime->PromiseResolveFunctionFreeResolved(s->presolved);
        runtime->FreeValue(s->promise);
        runtime->Free(s);
    }
}

static void jsPromiseResolveFunctionMark(JSRuntime *runtime, JSValueConst value,
                                             JS_MarkFunc *markFunction)
{
    JSPromiseFunctionData *s = JS_VALUE_GET_OBJ(value)->u.promiseFunctionData;
    if (s) {
        runtime->MarkValue(s->promise, markFunction);
    }
}

static JSValue jsPromiseResolveFunctionCall(JSContext *context,
                                                JSValueConst functionObject,
                                                JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues,
                                                int flags)
{
    JSObject *p = JS_VALUE_GET_OBJ(functionObject);
    JSPromiseFunctionData *s;
    JSValueConst resolution, arguments[3];
    JSValue then;
    BOOL isReject;

    s = p->u.promiseFunctionData;
    if (!s || s->presolved->alreadyResolved)
        return JS_UNDEFINED;
    s->presolved->alreadyResolved = TRUE;
    isReject = p->class_id - JS_CLASS_PROMISE_RESOLVE_FUNCTION;
    if (argumentCount > 0)
        resolution = argumentValues[0];
    else
        resolution = JS_UNDEFINED;
#ifdef DUMP_PROMISE
    printf("js_promise_resolving_function_call: is_reject=%d ", isReject);
    JS_DumpValue(context, "resolution", resolution);
    printf("\n");
#endif
    if (isReject || !JS_IsObject(resolution)) {
        goto done;
    } else if (jsSameValue(context, resolution, s->promise)) {
        context->ThrowTypeError("promise self resolution");
        goto failReject;
    }
    then = context->GetProperty(resolution, JS_ATOM_then);
    if (JS_IsException(then)) {
        JSValue error;
    failReject:
        error = context->GetException();
        rejectPromise(context, s->promise, error);
        context->FreeValue(error);
    } else if (!JS_IsFunction(context, then)) {
        context->FreeValue(then);
    done:
        fulfillOrRejectPromise(context, s->promise, resolution, isReject);
    } else {
        arguments[0] = s->promise;
        arguments[1] = resolution;
        arguments[2] = then;
        JS_EnqueueJob(context, jsPromiseResolveThenableJob, 3, arguments);
        context->FreeValue(then);
    }
    return JS_UNDEFINED;
}

static void jsPromiseFinalizer(JSRuntime *runtime, JSValue value)
{
    JSPromiseData *s = (JSPromiseData *)JS_GetOpaque(value, JS_CLASS_PROMISE);
    struct listHead *el, *el1;
    int i;

    if (!s)
        return;
    for(i = 0; i < 2; i++) {
        listForEachSafe(el, el1, &s->promiseReactions[i]) {
            JSPromiseReactionData *rd =
                listEntry(el, JSPromiseReactionData, link);
            promiseReactionDataFree(runtime, rd);
        }
    }
    runtime->FreeValue(s->promiseResult);
    runtime->Free(s);
}

static void jsPromiseMark(JSRuntime *runtime, JSValueConst value,
                            JS_MarkFunc *markFunction)
{
    JSPromiseData *s = (JSPromiseData *)JS_GetOpaque(value, JS_CLASS_PROMISE);
    struct listHead *el;
    int i;

    if (!s)
        return;
    for(i = 0; i < 2; i++) {
        listForEach(el, &s->promiseReactions[i]) {
            JSPromiseReactionData *rd =
                listEntry(el, JSPromiseReactionData, link);
            runtime->MarkValue(rd->resolvingFunctions[0], markFunction);
            runtime->MarkValue(rd->resolvingFunctions[1], markFunction);
            runtime->MarkValue(rd->handler, markFunction);
        }
    }
    runtime->MarkValue(s->promiseResult, markFunction);
}

static JSValue jsPromiseConstructor(JSContext *context, JSValueConst new_target,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst executor;
    JSValue object;
    JSPromiseData *s;
    JSValue arguments[2], returnValue;
    int i;

    executor = argumentValues[0];
    if (checkFunction(context, executor))
        return JS_EXCEPTION;
    object = context->CreateFromConstructor(new_target, JS_CLASS_PROMISE);
    if (JS_IsException(object))
        return JS_EXCEPTION;
    s = (JSPromiseData *)context->Mallocz(sizeof(*s));
    if (!s)
        goto fail;
    s->promiseState = JS_PROMISE_PENDING;
    s->isHandled = FALSE;
    for(i = 0; i < 2; i++)
        initializeListHead(&s->promiseReactions[i]);
    s->promiseResult = JS_UNDEFINED;
    JS_SetOpaque(object, s);
    if (jsCreateResolvingFunctions(context, arguments, object))
        goto fail;
    returnValue = context->Call(executor, JS_UNDEFINED, 2, (JSValueConst *)arguments);
    if (JS_IsException(returnValue)) {
        JSValue ret2, error;
        error = context->GetException();
        ret2 = context->Call(arguments[1], JS_UNDEFINED, 1, (JSValueConst *)&error);
        context->FreeValue(error);
        if (JS_IsException(ret2))
            goto fail1;
        context->FreeValue(ret2);
    }
    context->FreeValue(returnValue);
    context->FreeValue(arguments[0]);
    context->FreeValue(arguments[1]);
    return object;
 fail1:
    context->FreeValue(arguments[0]);
    context->FreeValue(arguments[1]);
 fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue jsPromiseExecutor(JSContext *context,
                                   JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues,
                                   int magic, JSValue *functionData)
{
    int i;

    for(i = 0; i < 2; i++) {
        if (!JS_IsUndefined(functionData[i]))
            return context->ThrowTypeError("resolving function already set");
        functionData[i] = context->DupValue(argumentValues[i]);
    }
    return JS_UNDEFINED;
}

static JSValue jsPromiseExecutorNew(JSContext *context)
{
    JSValueConst functionData[2];

    functionData[0] = JS_UNDEFINED;
    functionData[1] = JS_UNDEFINED;
    return context->NewCFunctionData(jsPromiseExecutor, 2,
                               0, 2, functionData);
}

static JSValue jsNewPromiseCapability(JSContext *context,
                                         JSValue *resolvingFunctions,
                                         JSValueConst constructor)
{
    JSValue executor, resultPromise;
    JSCFunctionDataRecord *s;
    int i;

    executor = jsPromiseExecutorNew(context);
    if (JS_IsException(executor))
        return executor;

    if (JS_IsUndefined(constructor)) {
        resultPromise = jsPromiseConstructor(context, constructor, 1,
                                                (JSValueConst *)&executor);
    } else {
        resultPromise = context->CallConstructor(constructor, 1,
                                            (JSValueConst *)&executor);
    }
    if (JS_IsException(resultPromise))
        goto fail;
    s = (JSCFunctionDataRecord *)JS_GetOpaque(executor, JS_CLASS_C_FUNCTION_DATA);
    for(i = 0; i < 2; i++) {
        if (checkFunction(context, s->data[i]))
            goto fail;
    }
    for(i = 0; i < 2; i++)
        resolvingFunctions[i] = context->DupValue(s->data[i]);
    context->FreeValue(executor);
    return resultPromise;
 fail:
    context->FreeValue(executor);
    context->FreeValue(resultPromise);
    return JS_EXCEPTION;
}

JSValue JSContext::NewPromiseCapability(JSValue *resolvingFunctions)
{
    JSContext *context = this;
    return jsNewPromiseCapability(context, resolvingFunctions, JS_UNDEFINED);
}

JSValue jsPromiseResolve(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValue resultPromise, resolvingFunctions[2], returnValue;
    BOOL isReject = magic;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    if (!isReject && JS_GetOpaque(argumentValues[0], JS_CLASS_PROMISE)) {
        JSValue constructor;
        BOOL is_same;
        constructor = context->GetProperty(argumentValues[0], JS_ATOM_constructor);
        if (JS_IsException(constructor))
            return constructor;
        is_same = jsSameValue(context, constructor, thisValue);
        context->FreeValue(constructor);
        if (is_same)
            return context->DupValue(argumentValues[0]);
    }
    resultPromise = jsNewPromiseCapability(context, resolvingFunctions, thisValue);
    if (JS_IsException(resultPromise))
        return resultPromise;
    returnValue = context->Call(resolvingFunctions[isReject], JS_UNDEFINED, 1, argumentValues);
    context->FreeValue(resolvingFunctions[0]);
    context->FreeValue(resolvingFunctions[1]);
    if (JS_IsException(returnValue)) {
        context->FreeValue(resultPromise);
        return returnValue;
    }
    context->FreeValue(returnValue);
    return resultPromise;
}

static JSValue js_promise_withResolvers(JSContext *context,
                                        JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    JSValue resultPromise, resolvingFunctions[2], object;
    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    resultPromise = jsNewPromiseCapability(context, resolvingFunctions, thisValue);
    if (JS_IsException(resultPromise))
        return resultPromise;
    object = context->NewObject();
    if (JS_IsException(object))
        goto exception;
    if (JS_DefinePropertyValueC(context, object, JS_ATOM_promise, resultPromise,
                               JS_PROP_C_W_E) < 0 ||
        JS_DefinePropertyValueC(context, object, JS_ATOM_resolve, resolvingFunctions[0],
                               JS_PROP_C_W_E) < 0 ||
        JS_DefinePropertyValueC(context, object, JS_ATOM_reject, resolvingFunctions[1],
                               JS_PROP_C_W_E) < 0) {
    exception:
        context->FreeValue(object);
        object = JS_EXCEPTION;
    }
    context->FreeValue(resolvingFunctions[0]);
    context->FreeValue(resolvingFunctions[1]);
    context->FreeValue(resultPromise);
    return object;
}

static JSValue jsPromiseTry(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    JSValue resultPromise, returnValue;
    int isReject;
    
    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    returnValue = context->Call(argumentValues[0], JS_UNDEFINED, argumentCount - 1, argumentValues + 1);
    if (JS_IsException(returnValue)) {
        isReject = 1;
        returnValue = context->GetException();
    } else {
        isReject = 0;
    }
    resultPromise = jsPromiseResolve(context, thisValue, 1, (JSValueConst *)&returnValue, isReject);
    context->FreeValue(returnValue);
    return resultPromise;
}

static __exception int remainingElementsCount_add(JSContext *context,
                                                  JSValueConst resolveElementEnv,
                                                  int addend)
{
    JSValue value;
    int remainingElementsCount;

    value = context->GetPropertyUint32(resolveElementEnv, 0);
    if (JS_IsException(value))
        return -1;
    if (JS_ToInt32Free(context, &remainingElementsCount, value))
        return -1;
    remainingElementsCount += addend;
    if (context->SetPropertyUint32(resolveElementEnv, 0,
                             context->NewInt32(remainingElementsCount)) < 0)
        return -1;
    return (remainingElementsCount == 0);
}

#define PROMISE_MAGIC_all        0
#define PROMISE_MAGIC_allSettled 1
#define PROMISE_MAGIC_any        2

static JSValue jsPromiseAllResolveElement(JSContext *context,
                                              JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues,
                                              int magic,
                                              JSValue *functionData)
{
    int resolveType = magic & 3;
    int isReject = magic & 4;
    BOOL alreadyCalled = context->ToBool(functionData[0]);
    JSValueConst values = functionData[2];
    JSValueConst resolve = functionData[3];
    JSValueConst resolveElementEnv = functionData[4];
    JSValue returnValue, object;
    int is_zero, index;

    if (context->ToInt32(&index, functionData[1]))
        return JS_EXCEPTION;
    if (alreadyCalled)
        return JS_UNDEFINED;
    functionData[0] = context->NewBool(TRUE);

    if (resolveType == PROMISE_MAGIC_allSettled) {
        JSValue str;

        object = context->NewObject();
        if (JS_IsException(object))
            return JS_EXCEPTION;
        str = isReject ? jsNewString8(context, CSTR("rejected")) : jsNewString8(context, CSTR("fulfilled"));
        if (JS_IsException(str))
            goto fail1;
        if (context->DefinePropertyValue(object, JS_ATOM_status,
                                   str,
                                   JS_PROP_C_W_E) < 0)
            goto fail1;
        if (JS_DefinePropertyValueC(context, object,
                                    isReject ? JS_ATOM_reason : JS_ATOM_value,
                                    argumentValues[0],
                                    JS_PROP_C_W_E) < 0) {
        fail1:
            context->FreeValue(object);
            return JS_EXCEPTION;
        }
    } else {
        object = context->DupValue(argumentValues[0]);
    }
    if (context->DefinePropertyValueUint32(values, index,
                                     object, JS_PROP_C_W_E) < 0)
        return JS_EXCEPTION;

    is_zero = remainingElementsCount_add(context, resolveElementEnv, -1);
    if (is_zero < 0)
        return JS_EXCEPTION;
    if (is_zero) {
        if (resolveType == PROMISE_MAGIC_any) {
            JSValue error;
            error = jsAggregateErrorConstructor(context, values);
            if (JS_IsException(error))
                return JS_EXCEPTION;
            returnValue = context->Call(resolve, JS_UNDEFINED, 1, (JSValueConst *)&error);
            context->FreeValue(error);
        } else {
            returnValue = context->Call(resolve, JS_UNDEFINED, 1, (JSValueConst *)&values);
        }
        if (JS_IsException(returnValue))
            return returnValue;
        context->FreeValue(returnValue);
    }
    return JS_UNDEFINED;
}

/* magic = 0: Promise.all 1: Promise.allSettled */
static JSValue jsPromiseAll(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValue resultPromise, resolvingFunctions[2], item, nextPromise, returnValue;
    JSValue nextMethod = JS_UNDEFINED, values = JS_UNDEFINED;
    JSValue resolveElementEnv = JS_UNDEFINED, resolveElement, rejectElement;
    JSValue promiseResolve = JS_UNDEFINED, iterator = JS_UNDEFINED;
    JSValueConst thenArguments[2], resolveElementData[5];
    BOOL done;
    int index, is_zero, isPromiseAny = (magic == PROMISE_MAGIC_any);

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    resultPromise = jsNewPromiseCapability(context, resolvingFunctions, thisValue);
    if (JS_IsException(resultPromise))
        return resultPromise;
    promiseResolve = context->GetProperty(thisValue, JS_ATOM_resolve);
    if (JS_IsException(promiseResolve) ||
        checkFunction(context, promiseResolve))
        goto failReject;
    iterator = context->GetIterator(argumentValues[0], FALSE);
    if (JS_IsException(iterator))
        goto failReject;
    nextMethod = context->GetProperty(iterator, JS_ATOM_next);
    if (JS_IsException(nextMethod))
        goto failReject;
    values = context->NewArray();
    if (JS_IsException(values))
        goto failReject;
    resolveElementEnv = context->NewArray();
    if (JS_IsException(resolveElementEnv))
        goto failReject;
    /* remainingElementsCount field */
    if (context->DefinePropertyValueUint32(resolveElementEnv, 0,
                                     context->NewInt32(1),
                                     JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE | JS_PROP_WRITABLE) < 0)
        goto failReject;

    index = 0;
    for(;;) {
        /* XXX: conformance: should close the iterator if error on 'done'
           access, but not on 'value' access */
        item = context->IteratorNext(iterator, nextMethod, &done);
        if (JS_IsException(item))
            goto failReject;
        if (done)
            break;
        nextPromise = context->Call(promiseResolve,
                               thisValue, 1, (JSValueConst *)&item);
        context->FreeValue(item);
        if (JS_IsException(nextPromise))
            goto failReject1;
        resolveElementData[0] = context->NewBool(FALSE);
        resolveElementData[1] = (JSValueConst)context->NewInt32(index);
        resolveElementData[2] = values;
        resolveElementData[3] = resolvingFunctions[isPromiseAny];
        resolveElementData[4] = resolveElementEnv;
        resolveElement =
            context->NewCFunctionData(jsPromiseAllResolveElement, 1,
                                magic, 5, resolveElementData);
        if (JS_IsException(resolveElement)) {
            context->FreeValue(nextPromise);
            goto failReject1;
        }

        if (magic == PROMISE_MAGIC_allSettled) {
            rejectElement =
                context->NewCFunctionData(jsPromiseAllResolveElement, 1,
                                    magic | 4, 5, resolveElementData);
            if (JS_IsException(rejectElement)) {
                context->FreeValue(nextPromise);
                context->FreeValue(resolveElement);
                goto failReject1;
            }
        } else if (magic == PROMISE_MAGIC_any) {
            if (context->DefinePropertyValueUint32(values, index,
                                             JS_UNDEFINED, JS_PROP_C_W_E) < 0) {
                context->FreeValue(nextPromise);
                context->FreeValue(resolveElement);
                goto failReject1;
            }
            rejectElement = resolveElement;
            resolveElement = context->DupValue(resolvingFunctions[0]);
        } else {
            rejectElement = context->DupValue(resolvingFunctions[1]);
        }

        if (remainingElementsCount_add(context, resolveElementEnv, 1) < 0) {
            context->FreeValue(nextPromise);
            context->FreeValue(resolveElement);
            context->FreeValue(rejectElement);
            goto failReject1;
        }

        thenArguments[0] = resolveElement;
        thenArguments[1] = rejectElement;
        returnValue = JS_InvokeFree(context, nextPromise, JS_ATOM_then, 2, thenArguments);
        context->FreeValue(resolveElement);
        context->FreeValue(rejectElement);
        if (checkExceptionFree(context, returnValue)) {
        failReject1:
            context->IteratorClose(iterator, TRUE);
            goto failReject;
        }
        index++;
    }

    is_zero = remainingElementsCount_add(context, resolveElementEnv, -1);
    if (is_zero < 0)
        goto failReject;
    if (is_zero) {
        if (magic == PROMISE_MAGIC_any) {
            JSValue error;
            error = jsAggregateErrorConstructor(context, values);
            if (JS_IsException(error))
                goto failReject;
            context->FreeValue(values);
            values = error;
        }
        returnValue = context->Call(resolvingFunctions[isPromiseAny], JS_UNDEFINED,
                      1, (JSValueConst *)&values);
        if (checkExceptionFree(context, returnValue)) {
            JSValue error;
        failReject:
            error = context->GetException();
            returnValue = context->Call(resolvingFunctions[1], JS_UNDEFINED, 1,
                          (JSValueConst *)&error);
            context->FreeValue(error);
            if (JS_IsException(returnValue))
                goto fail;
            context->FreeValue(returnValue);
        }
    }
 done:
    context->FreeValue(promiseResolve);
    context->FreeValue(resolveElementEnv);
    context->FreeValue(values);
    context->FreeValue(nextMethod);
    context->FreeValue(iterator);
    context->FreeValue(resolvingFunctions[0]);
    context->FreeValue(resolvingFunctions[1]);
    return resultPromise;
 fail:
    context->FreeValue(resultPromise);
    resultPromise = JS_EXCEPTION;
    goto done;
}

/* Promise.allKeyed and Promise.allSettledKeyed ("await dictionary"
   proposal).  magic = 0: Promise.allKeyed, magic = 1:
   Promise.allSettledKeyed.  The element functions use the same magic
   with PROMISE_KEYED_MAGIC_reject added for the rejection handlers of
   Promise.allSettledKeyed. */

#define PROMISE_KEYED_MAGIC_allSettled 1
#define PROMISE_KEYED_MAGIC_reject  2

/* CreateKeyedPromiseCombinatorResultObject: an ordinary object with a
   null prototype holding the collected entries in key order.  'keys'
   and 'values' are parallel arrays. */
static JSValue promiseKeyedResultObject(JSContext *context, JSValueConst keys,
                                           JSValueConst values)
{
    JSValue object, key, value;
    uint32_t length, i;
    JSAtom atom;
    int result;

    object = context->NewObjectProto(JS_NULL);
    if (JS_IsException(object))
        return object;
    if (jsGetLength32(context, &length, values) < 0)
        goto fail;
    for (i = 0; i < length; i++) {
        key = context->GetPropertyUint32(keys, i);
        if (JS_IsException(key))
            goto fail;
        atom = context->ValueToAtom(key);
        context->FreeValue(key);
        if (atom == JS_ATOM_NULL)
            goto fail;
        value = context->GetPropertyUint32(values, i);
        if (JS_IsException(value)) {
            context->FreeAtom(atom);
            goto fail;
        }
        result = context->DefinePropertyValue(object, atom, value,
                                     JS_PROP_C_W_E | JS_PROP_THROW);
        context->FreeAtom(atom);
        if (result < 0)
            goto fail;
    }
    return object;
 fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

/* func_data: [0] [[AlreadyCalled]] record, [1] index, [2] values,
   [3] keys, [4] resolve function, [5] remainingElementsCount */
static JSValue js_promise_allKeyed_resolve_element(JSContext *context,
                                                   JSValueConst thisValue,
                                                   int argumentCount, JSValueConst *argumentValues,
                                                   int magic, JSValue *functionData)
{
    JSValueConst calledBox, value, values, keys, handler, env;
    JSValue called, object, returnValue, result;
    BOOL alreadyCalled;
    BOOL isReject = (magic & PROMISE_KEYED_MAGIC_reject) != 0;
    int index, is_zero;

    /* func_data[0] holds the [[AlreadyCalled]] record which is shared
       with the other handler of the same key */
    calledBox = functionData[0];
    called = context->GetPropertyUint32(calledBox, 0);
    if (JS_IsException(called))
        return JS_EXCEPTION;
    alreadyCalled = context->ToBool(called);
    context->FreeValue(called);
    if (alreadyCalled < 0)
        return JS_EXCEPTION;
    if (alreadyCalled)
        return JS_UNDEFINED;
    if (context->SetPropertyUint32(calledBox, 0, JS_TRUE) < 0)
        return JS_EXCEPTION;
    if (context->ToInt32(&index, functionData[1]))
        return JS_EXCEPTION;
    value = (argumentCount > 0) ? argumentValues[0] : JS_UNDEFINED;
    values = functionData[2];
    keys = functionData[3];
    handler = functionData[4];
    env = functionData[5];

    if (magic & PROMISE_KEYED_MAGIC_allSettled) {
        JSValue str;

        object = context->NewObject();
        if (JS_IsException(object))
            return JS_EXCEPTION;
        str = isReject ? jsNewString8(context, CSTR("rejected")) : jsNewString8(context, CSTR("fulfilled"));
        if (JS_IsException(str))
            goto failObject;
        if (context->DefinePropertyValue(object, JS_ATOM_status, str,
                                   JS_PROP_C_W_E) < 0)
            goto failObject;
        if (JS_DefinePropertyValueC(context, object,
                                    isReject ? JS_ATOM_reason : JS_ATOM_value,
                                    value,
                                    JS_PROP_C_W_E) < 0)
            goto failObject;
    } else {
        object = context->DupValue(value);
    }
    if (context->DefinePropertyValueUint32(values, index, object,
                                     JS_PROP_C_W_E) < 0)
        return JS_EXCEPTION;

    is_zero = remainingElementsCount_add(context, env, -1);
    if (is_zero < 0)
        return JS_EXCEPTION;
    if (is_zero) {
        result = promiseKeyedResultObject(context, keys, values);
        if (JS_IsException(result))
            return JS_EXCEPTION;
        returnValue = context->Call(handler, JS_UNDEFINED, 1, (JSValueConst *)&result);
        context->FreeValue(result);
        if (JS_IsException(returnValue))
            return returnValue;
        context->FreeValue(returnValue);
    }
    return JS_UNDEFINED;

 failObject:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue js_promise_allKeyed(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValueConst promises = argumentValues[0];
    JSValue resultPromise, resolvingFunctions[2];
    JSValue promiseResolve = JS_UNDEFINED;
    JSValue keys = JS_UNDEFINED, values = JS_UNDEFINED, env = JS_UNDEFINED;
    JSValue propertyValue, nextPromise, returnValue, error;
    JSValue resolveElement = JS_UNDEFINED, rejectElement = JS_UNDEFINED;
    JSValue calledBox = JS_UNDEFINED;
    JSValueConst thenArguments[2], data[6];
    JSPropertyEnum *ptab = NULL;
    JSPropertyDescriptor descriptor;
    uint32_t plen = 0, i;
    int index, is_zero, result;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    resultPromise = jsNewPromiseCapability(context, resolvingFunctions, thisValue);
    if (JS_IsException(resultPromise))
        return resultPromise;

    promiseResolve = context->GetProperty(thisValue, JS_ATOM_resolve);
    if (JS_IsException(promiseResolve) ||
        checkFunction(context, promiseResolve))
        goto failReject;
    if (!JS_IsObject(promises)) {
        context->ThrowTypeErrorNotAnObject();
        goto failReject;
    }
    keys = context->NewArray();
    if (JS_IsException(keys))
        goto failReject;
    values = context->NewArray();
    if (JS_IsException(values))
        goto failReject;
    env = context->NewArray();
    if (JS_IsException(env))
        goto failReject;
    /* remainingElementsCount field */
    if (context->DefinePropertyValueUint32(env, 0, context->NewInt32(1),
                                     JS_PROP_C_W_E) < 0)
        goto failReject;

    if (context->GetOwnPropertyNames(&ptab, &plen, promises,
                               JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK) < 0)
        goto failReject;

    index = 0;
    for (i = 0; i < plen; i++) {
        JSAtom key = ptab[i].atom;

        memset(&descriptor, 0, sizeof(descriptor));
        result = context->GetOwnProperty(&descriptor, promises, key);
        if (result < 0)
            goto failReject;
        if (result == 0 || !(descriptor.flags & JS_PROP_ENUMERABLE)) {
            if (result > 0)
                jsFreeDescriptor(context, &descriptor);
            continue;
        }
        jsFreeDescriptor(context, &descriptor);

        propertyValue = context->GetProperty(promises, key);
        if (JS_IsException(propertyValue))
            goto failReject;
        /* entries.append(Record { [[Key]]: key, [[Value]]: undefined }) */
        returnValue = context->AtomToValue(key);
        if (JS_IsException(returnValue)) {
            context->FreeValue(propertyValue);
            goto failReject;
        }
        if (context->DefinePropertyValueUint32(keys, index, returnValue,
                                         JS_PROP_C_W_E) < 0) {
            context->FreeValue(propertyValue);
            goto failReject;
        }
        if (context->DefinePropertyValueUint32(values, index, JS_UNDEFINED,
                                         JS_PROP_C_W_E) < 0) {
            context->FreeValue(propertyValue);
            goto failReject;
        }

        nextPromise = context->Call(promiseResolve, thisValue, 1,
                               (JSValueConst *)&propertyValue);
        context->FreeValue(propertyValue);
        if (JS_IsException(nextPromise))
            goto failReject;

        /* the [[AlreadyCalled]] record shared by both handlers */
        calledBox = context->NewArray();
        if (JS_IsException(calledBox)) {
            context->FreeValue(nextPromise);
            goto failReject;
        }
        if (context->DefinePropertyValueUint32(calledBox, 0, JS_FALSE,
                                         JS_PROP_C_W_E) < 0) {
            context->FreeValue(nextPromise);
            goto failReject;
        }
        data[0] = calledBox;
        data[1] = context->NewInt32(index);
        data[2] = values;
        data[3] = keys;
        data[4] = resolvingFunctions[0];
        data[5] = env;
        resolveElement =
            context->NewCFunctionData(js_promise_allKeyed_resolve_element, 1,
                                magic, 6, data);
        if (JS_IsException(resolveElement)) {
            context->FreeValue(nextPromise);
            goto failReject;
        }
        if (magic & PROMISE_KEYED_MAGIC_allSettled) {
            rejectElement =
                context->NewCFunctionData(js_promise_allKeyed_resolve_element,
                                    1, magic | PROMISE_KEYED_MAGIC_reject,
                                    6, data);
            if (JS_IsException(rejectElement)) {
                context->FreeValue(resolveElement);
                context->FreeValue(nextPromise);
                goto failReject;
            }
        } else {
            rejectElement = context->DupValue(resolvingFunctions[1]);
        }

        context->FreeValue(calledBox);
        calledBox = JS_UNDEFINED;

        if (remainingElementsCount_add(context, env, 1) < 0) {
            context->FreeValue(resolveElement);
            context->FreeValue(rejectElement);
            context->FreeValue(nextPromise);
            goto failReject;
        }

        thenArguments[0] = resolveElement;
        thenArguments[1] = rejectElement;
        returnValue = JS_InvokeFree(context, nextPromise, JS_ATOM_then, 2, thenArguments);
        context->FreeValue(resolveElement);
        context->FreeValue(rejectElement);
        if (checkExceptionFree(context, returnValue))
            goto failReject;
        index++;
    }

    is_zero = remainingElementsCount_add(context, env, -1);
    if (is_zero < 0)
        goto failReject;
    if (is_zero) {
        returnValue = promiseKeyedResultObject(context, keys, values);
        if (JS_IsException(returnValue))
            goto failReject;
        error = context->Call(resolvingFunctions[0], JS_UNDEFINED, 1,
                        (JSValueConst *)&returnValue);
        context->FreeValue(returnValue);
        if (checkExceptionFree(context, error))
            goto failReject;
    }
 done:
    context->FreeValue(calledBox);
    context->FreePropertyEnum(ptab, plen);
    context->FreeValue(promiseResolve);
    context->FreeValue(env);
    context->FreeValue(values);
    context->FreeValue(keys);
    context->FreeValue(resolvingFunctions[0]);
    context->FreeValue(resolvingFunctions[1]);
    return resultPromise;

 failReject:
    error = context->GetException();
    returnValue = context->Call(resolvingFunctions[1], JS_UNDEFINED, 1,
                  (JSValueConst *)&error);
    context->FreeValue(error);
    if (JS_IsException(returnValue))
        goto fail;
    context->FreeValue(returnValue);
    goto done;
 fail:
    context->FreeValue(resultPromise);
    resultPromise = JS_EXCEPTION;
    goto done;
}

static JSValue jsPromiseRace(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    JSValue resultPromise, resolvingFunctions[2], item, nextPromise, returnValue;
    JSValue nextMethod = JS_UNDEFINED, iterator = JS_UNDEFINED;
    JSValue promiseResolve = JS_UNDEFINED;
    BOOL done;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    resultPromise = jsNewPromiseCapability(context, resolvingFunctions, thisValue);
    if (JS_IsException(resultPromise))
        return resultPromise;
    promiseResolve = context->GetProperty(thisValue, JS_ATOM_resolve);
    if (JS_IsException(promiseResolve) ||
        checkFunction(context, promiseResolve))
        goto failReject;
    iterator = context->GetIterator(argumentValues[0], FALSE);
    if (JS_IsException(iterator)) {
        JSValue error;
    failReject:
        error = context->GetException();
        returnValue = context->Call(resolvingFunctions[1], JS_UNDEFINED, 1,
                       (JSValueConst *)&error);
        context->FreeValue(error);
        if (JS_IsException(returnValue))
            goto fail;
        context->FreeValue(returnValue);
    } else {
        nextMethod = context->GetProperty(iterator, JS_ATOM_next);
        if (JS_IsException(nextMethod))
            goto failReject;

        for(;;) {
            /* XXX: conformance: should close the iterator if error on 'done'
               access, but not on 'value' access */
            item = context->IteratorNext(iterator, nextMethod, &done);
            if (JS_IsException(item))
                goto failReject;
            if (done)
                break;
            nextPromise = context->Call(promiseResolve,
                                   thisValue, 1, (JSValueConst *)&item);
            context->FreeValue(item);
            if (JS_IsException(nextPromise)) {
            failReject1:
                context->IteratorClose(iterator, TRUE);
                goto failReject;
            }
            returnValue = JS_InvokeFree(context, nextPromise, JS_ATOM_then, 2,
                                (JSValueConst *)resolvingFunctions);
            if (checkExceptionFree(context, returnValue))
                goto failReject1;
        }
    }
 done:
    context->FreeValue(promiseResolve);
    context->FreeValue(nextMethod);
    context->FreeValue(iterator);
    context->FreeValue(resolvingFunctions[0]);
    context->FreeValue(resolvingFunctions[1]);
    return resultPromise;
 fail:
    //ctx->FreeValue(next_method); // why not???
    context->FreeValue(resultPromise);
    resultPromise = JS_EXCEPTION;
    goto done;
}

__exception int performPromiseThen(JSContext *context,
                                            JSValueConst promise,
                                            JSValueConst *resolveReject,
                                            JSValueConst *capResolvingFunctions)
{
    JSPromiseData *s = (JSPromiseData *)JS_GetOpaque(promise, JS_CLASS_PROMISE);
    JSPromiseReactionData *rdArray[2], *rd;
    int i, j;

    rdArray[0] = NULL;
    rdArray[1] = NULL;
    for(i = 0; i < 2; i++) {
        JSValueConst handler;
        rd = (JSPromiseReactionData *)context->Mallocz(sizeof(*rd));
        if (!rd) {
            if (i == 1)
                promiseReactionDataFree(context->runtime, rdArray[0]);
            return -1;
        }
        for(j = 0; j < 2; j++)
            rd->resolvingFunctions[j] = context->DupValue(capResolvingFunctions[j]);
        handler = resolveReject[i];
        if (!JS_IsFunction(context, handler))
            handler = JS_UNDEFINED;
        rd->handler = context->DupValue(handler);
        rdArray[i] = rd;
    }

    if (s->promiseState == JS_PROMISE_PENDING) {
        for(i = 0; i < 2; i++)
            listAddTail(&rdArray[i]->link, &s->promiseReactions[i]);
    } else {
        JSValueConst arguments[5];
        if (s->promiseState == JS_PROMISE_REJECTED && !s->isHandled) {
            JSRuntime *runtime = context->runtime;
            if (runtime->hostPromiseRejectionTracker) {
                runtime->hostPromiseRejectionTracker(context, promise, s->promiseResult,
                                                   TRUE, runtime->hostPromiseRejectionTrackerOpaque);
            }
        }
        i = s->promiseState - JS_PROMISE_FULFILLED;
        rd = rdArray[i];
        arguments[0] = rd->resolvingFunctions[0];
        arguments[1] = rd->resolvingFunctions[1];
        arguments[2] = rd->handler;
        arguments[3] = context->NewBool(i);
        arguments[4] = s->promiseResult;
        JS_EnqueueJob(context, promiseReactionJob, 5, arguments);
        for(i = 0; i < 2; i++)
            promiseReactionDataFree(context->runtime, rdArray[i]);
    }
    s->isHandled = TRUE;
    return 0;
}

JSValue jsPromiseThen(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    JSValue constructor, resultPromise, resolvingFunctions[2];
    JSPromiseData *s;
    int i, returnValue;

    s = (JSPromiseData *)context->GetOpaque2(thisValue, JS_CLASS_PROMISE);
    if (!s)
        return JS_EXCEPTION;

    constructor = JS_SpeciesConstructor(context, thisValue, JS_UNDEFINED);
    if (JS_IsException(constructor))
        return constructor;
    resultPromise = jsNewPromiseCapability(context, resolvingFunctions, constructor);
    context->FreeValue(constructor);
    if (JS_IsException(resultPromise))
        return resultPromise;
    returnValue = performPromiseThen(context, thisValue, argumentValues,
                               (JSValueConst *)resolvingFunctions);
    for(i = 0; i < 2; i++)
        context->FreeValue(resolvingFunctions[i]);
    if (returnValue) {
        context->FreeValue(resultPromise);
        return JS_EXCEPTION;
    }
    return resultPromise;
}

static JSValue jsPromiseCatch(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst arguments[2];
    arguments[0] = JS_UNDEFINED;
    arguments[1] = argumentValues[0];
    return context->Invoke(thisValue, JS_ATOM_then, 2, arguments);
}

static JSValue jsPromiseFinallyValueThunk(JSContext *context, JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues,
                                              int magic, JSValue *functionData)
{
    return context->DupValue(functionData[0]);
}

static JSValue jsPromiseFinallyThrower(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues,
                                          int magic, JSValue *functionData)
{
    return context->Throw(context->DupValue(functionData[0]));
}

static JSValue jsPromiseThenFinallyFunction(JSContext *context, JSValueConst thisValue,
                                            int argumentCount, JSValueConst *argumentValues,
                                            int magic, JSValue *functionData)
{
    JSValueConst constructor = functionData[0];
    JSValueConst onFinally = functionData[1];
    JSValue result, promise, returnValue, thenFunction;

    result = context->Call(onFinally, JS_UNDEFINED, 0, NULL);
    if (JS_IsException(result))
        return result;
    promise = jsPromiseResolve(context, constructor, 1, (JSValueConst *)&result, 0);
    context->FreeValue(result);
    if (JS_IsException(promise))
        return promise;
    if (magic == 0) {
        thenFunction = context->NewCFunctionData(jsPromiseFinallyValueThunk, 0,
                                        0, 1, argumentValues);
    } else {
        thenFunction = context->NewCFunctionData(jsPromiseFinallyThrower, 0,
                                        0, 1, argumentValues);
    }
    if (JS_IsException(thenFunction)) {
        context->FreeValue(promise);
        return thenFunction;
    }
    returnValue = JS_InvokeFree(context, promise, JS_ATOM_then, 1, (JSValueConst *)&thenFunction);
    context->FreeValue(thenFunction);
    return returnValue;
}

static JSValue jsPromiseFinally(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst onFinally = argumentValues[0];
    JSValue constructor, returnValue;
    JSValue thenFunctions[2];
    JSValueConst functionData[2];
    int i;

    constructor = JS_SpeciesConstructor(context, thisValue, JS_UNDEFINED);
    if (JS_IsException(constructor))
        return constructor;
    if (!JS_IsFunction(context, onFinally)) {
        thenFunctions[0] = context->DupValue(onFinally);
        thenFunctions[1] = context->DupValue(onFinally);
    } else {
        functionData[0] = constructor;
        functionData[1] = onFinally;
        for(i = 0; i < 2; i++) {
            thenFunctions[i] = context->NewCFunctionData(jsPromiseThenFinallyFunction, 1, i, 2, functionData);
            if (JS_IsException(thenFunctions[i])) {
                if (i == 1)
                    context->FreeValue(thenFunctions[0]);
                context->FreeValue(constructor);
                return JS_EXCEPTION;
            }
        }
    }
    context->FreeValue(constructor);
    returnValue = context->Invoke(thisValue, JS_ATOM_then, 2, (JSValueConst *)thenFunctions);
    context->FreeValue(thenFunctions[0]);
    context->FreeValue(thenFunctions[1]);
    return returnValue;
}

static const JSCFunctionListEntry jsPromiseFunctions[] = {
    JS_CFUNC_MAGIC_DEF("resolve", 1, jsPromiseResolve, 0 ),
    JS_CFUNC_MAGIC_DEF("reject", 1, jsPromiseResolve, 1 ),
    JS_CFUNC_MAGIC_DEF("all", 1, jsPromiseAll, PROMISE_MAGIC_all ),
    JS_CFUNC_MAGIC_DEF("allSettled", 1, jsPromiseAll, PROMISE_MAGIC_allSettled ),
    JS_CFUNC_MAGIC_DEF("allKeyed", 1, js_promise_allKeyed, 0 ),
    JS_CFUNC_MAGIC_DEF("allSettledKeyed", 1, js_promise_allKeyed, PROMISE_KEYED_MAGIC_allSettled ),
    JS_CFUNC_MAGIC_DEF("any", 1, jsPromiseAll, PROMISE_MAGIC_any ),
    JS_CFUNC_DEF("try", 1, jsPromiseTry ),
    JS_CFUNC_DEF("race", 1, jsPromiseRace ),
    JS_CFUNC_DEF("withResolvers", 0, js_promise_withResolvers ),
    JS_CGETSET_DEF("[Symbol.species]", jsGetThis, NULL),
};

static const JSCFunctionListEntry jsPromisePrototypeFunctions[] = {
    JS_CFUNC_DEF("then", 2, jsPromiseThen ),
    JS_CFUNC_DEF("catch", 1, jsPromiseCatch ),
    JS_CFUNC_DEF("finally", 1, jsPromiseFinally ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Promise", JS_PROP_CONFIGURABLE ),
};

/* AsyncFunction */
static const JSCFunctionListEntry jsAsyncFunctionPrototypeFunctions[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "AsyncFunction", JS_PROP_CONFIGURABLE ),
};

/* AsyncIteratorPrototype */

static const JSCFunctionListEntry jsAsyncIteratorPrototypeFunctions[] = {
    JS_CFUNC_DEF("[Symbol.asyncIterator]", 0, jsIteratorPrototypeIterator ),
    JS_CFUNC_DEF("[Symbol.asyncDispose]", 0, jsAsyncIteratorPrototypeDispose ),
};

/* AsyncFromSyncIteratorPrototype */

static void jsAsyncFromSyncIteratorFinalizer(JSRuntime *runtime, JSValue value)
{
    JSAsyncFromSyncIteratorData *s =
(JSAsyncFromSyncIteratorData *)        JS_GetOpaque(value, JS_CLASS_ASYNC_FROM_SYNC_ITERATOR);
    if (s) {
        runtime->FreeValue(s->syncIterator);
        runtime->FreeValue(s->nextMethod);
        runtime->Free(s);
    }
}

static void jsAsyncFromSyncIteratorMark(JSRuntime *runtime, JSValueConst value,
                                             JS_MarkFunc *markFunction)
{
    JSAsyncFromSyncIteratorData *s =
(JSAsyncFromSyncIteratorData *)        JS_GetOpaque(value, JS_CLASS_ASYNC_FROM_SYNC_ITERATOR);
    if (s) {
        runtime->MarkValue(s->syncIterator, markFunction);
        runtime->MarkValue(s->nextMethod, markFunction);
    }
}

JSValue JS_CreateAsyncFromSyncIterator(JSContext *context,
                                              JSValueConst syncIterator)
{
    JSValue asyncIterator, nextMethod;
    JSAsyncFromSyncIteratorData *s;

    nextMethod = context->GetProperty(syncIterator, JS_ATOM_next);
    if (JS_IsException(nextMethod))
        return JS_EXCEPTION;
    asyncIterator = context->NewObjectClass(JS_CLASS_ASYNC_FROM_SYNC_ITERATOR);
    if (JS_IsException(asyncIterator)) {
        context->FreeValue(nextMethod);
        return asyncIterator;
    }
    s = (JSAsyncFromSyncIteratorData *)context->Mallocz(sizeof(*s));
    if (!s) {
        context->FreeValue(asyncIterator);
        context->FreeValue(nextMethod);
        return JS_EXCEPTION;
    }
    s->syncIterator = context->DupValue(syncIterator);
    s->nextMethod = nextMethod;
    JS_SetOpaque(asyncIterator, s);
    return asyncIterator;
}

static JSValue jsAsyncFromSyncIteratorUnwrap(JSContext *context,
                                                  JSValueConst thisValue,
                                                  int argumentCount, JSValueConst *argumentValues,
                                                  int magic, JSValue *functionData)
{
    return jsCreateIteratorResult(context, context->DupValue(argumentValues[0]),
                                     context->ToBool(functionData[0]));
}

static JSValue jsAsyncFromSyncIteratorUnwrapFunctionCreate(JSContext *context,
                                                              BOOL done)
{
    JSValueConst functionData[1];

    functionData[0] = (JSValueConst)context->NewBool(done);
    return context->NewCFunctionData(jsAsyncFromSyncIteratorUnwrap,
                               1, 0, 1, functionData);
}

static JSValue jsAsyncFromSyncIteratorCloseWrap(JSContext *context,
                                                      JSValueConst thisValue,
                                                      int argumentCount, JSValueConst *argumentValues,
                                                      int magic, JSValue *functionData)
{
    context->Throw(context->DupValue(argumentValues[0]));
    context->IteratorClose(functionData[0], TRUE);
    return JS_EXCEPTION;
}

static JSValue jsAsyncFromSyncIteratorCloseWrapFunctionCreate(JSContext *context, JSValueConst syncIterator)
{
    return context->NewCFunctionData(jsAsyncFromSyncIteratorCloseWrap,
                               1, 0, 1, &syncIterator);
}

static JSValue jsAsyncFromSyncIteratorNext(JSContext *context, JSValueConst thisValue,
                                                int argumentCount, JSValueConst *argumentValues,
                                                int magic)
{
    JSValue promise, resolvingFunctions[2], value, error, method;
    JSAsyncFromSyncIteratorData *s;
    int done;
    int isReject;

    promise = context->NewPromiseCapability(resolvingFunctions);
    if (JS_IsException(promise))
        return JS_EXCEPTION;
    s = (JSAsyncFromSyncIteratorData *)JS_GetOpaque(thisValue, JS_CLASS_ASYNC_FROM_SYNC_ITERATOR);
    if (!s) {
        context->ThrowTypeError("not an Async-from-Sync Iterator");
        goto reject;
    }

    if (magic == GEN_MAGIC_NEXT) {
        method = context->DupValue(s->nextMethod);
    } else {
        method = context->GetProperty(s->syncIterator,
                                magic == GEN_MAGIC_RETURN ? JS_ATOM_return :
                                JS_ATOM_throw);
        if (JS_IsException(method))
            goto reject;
        if (JS_IsUndefined(method) || JS_IsNull(method)) {
            if (magic == GEN_MAGIC_RETURN) {
                error = jsCreateIteratorResult(context, context->DupValue(argumentValues[0]), TRUE);
                isReject = 0;
                goto doneResolve;
            } else {
                if (context->IteratorClose(s->syncIterator, FALSE))
                    goto reject;
                context->ThrowTypeError("throw is not a method");
                goto reject;
            }
        }
    }
    value = JS_IteratorNext2(context, s->syncIterator, method,
                             argumentCount >= 1 ? 1 : 0, argumentValues, &done);
    context->FreeValue(method);
    if (JS_IsException(value))
        goto reject;
    if (done == 2) {
        JSValue object = value;
        value = JS_IteratorGetCompleteValue(context, object, &done);
        context->FreeValue(object);
        if (JS_IsException(value))
            goto reject;
    }
    
    if (JS_IsException(value))
        goto reject;
    {
        JSValue valueWrapperPromise, resolveReject[2];
        int result;

        valueWrapperPromise = jsPromiseResolve(context, context->promiseConstructor,
                                                   1, (JSValueConst *)&value, 0);
        if (JS_IsException(valueWrapperPromise)) {
            JSValue res2;
            context->FreeValue(value);
            if (magic != GEN_MAGIC_RETURN && !done) {
                context->IteratorClose(s->syncIterator, TRUE);
            }
        reject:
            error = context->GetException();
            isReject = 1;
        doneResolve:
            res2 = context->Call(resolvingFunctions[isReject], JS_UNDEFINED,
                           1, (JSValueConst *)&error);
            context->FreeValue(error);
            context->FreeValue(res2);
            context->FreeValue(resolvingFunctions[0]);
            context->FreeValue(resolvingFunctions[1]);
            return promise;
        }

        resolveReject[0] =
            jsAsyncFromSyncIteratorUnwrapFunctionCreate(context, done);
        if (JS_IsException(resolveReject[0])) {
            context->FreeValue(valueWrapperPromise);
            goto fail;
        }
        if (done || magic == GEN_MAGIC_RETURN) {
            resolveReject[1] = JS_UNDEFINED;
        } else {
            resolveReject[1] =
                jsAsyncFromSyncIteratorCloseWrapFunctionCreate(context, s->syncIterator);
            if (JS_IsException(resolveReject[1])) {
                context->FreeValue(valueWrapperPromise);
                context->FreeValue(resolveReject[0]);
                goto fail;
            }
        }
        context->FreeValue(value);
        result = performPromiseThen(context, valueWrapperPromise,
                                   (JSValueConst *)resolveReject,
                                   (JSValueConst *)resolvingFunctions);
        context->FreeValue(resolveReject[0]);
        context->FreeValue(resolveReject[1]);
        context->FreeValue(valueWrapperPromise);
        context->FreeValue(resolvingFunctions[0]);
        context->FreeValue(resolvingFunctions[1]);
        if (result) {
            context->FreeValue(promise);
            return JS_EXCEPTION;
        }
    }
    return promise;
 fail:
    context->FreeValue(value);
    context->FreeValue(resolvingFunctions[0]);
    context->FreeValue(resolvingFunctions[1]);
    context->FreeValue(promise);
    return JS_EXCEPTION;
}

static const JSCFunctionListEntry jsAsyncFromSyncIteratorPrototypeFunctions[] = {
    JS_CFUNC_MAGIC_DEF("next", 1, jsAsyncFromSyncIteratorNext, GEN_MAGIC_NEXT ),
    JS_CFUNC_MAGIC_DEF("return", 1, jsAsyncFromSyncIteratorNext, GEN_MAGIC_RETURN ),
    JS_CFUNC_MAGIC_DEF("throw", 1, jsAsyncFromSyncIteratorNext, GEN_MAGIC_THROW ),
};

/* AsyncGeneratorFunction */

static const JSCFunctionListEntry jsAsyncGeneratorFunctionPrototypeFunctions[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "AsyncGeneratorFunction", JS_PROP_CONFIGURABLE ),
};

/* AsyncGenerator prototype */

static const JSCFunctionListEntry jsAsyncGeneratorPrototypeFunctions[] = {
    JS_CFUNC_MAGIC_DEF("next", 1, jsAsyncGeneratorNext, GEN_MAGIC_NEXT ),
    JS_CFUNC_MAGIC_DEF("return", 1, jsAsyncGeneratorNext, GEN_MAGIC_RETURN ),
    JS_CFUNC_MAGIC_DEF("throw", 1, jsAsyncGeneratorNext, GEN_MAGIC_THROW ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "AsyncGenerator", JS_PROP_CONFIGURABLE ),
};

static JSClassShortDef const jsAsyncClassDefinition[] = {
    { JS_ATOM_Promise, jsPromiseFinalizer, jsPromiseMark },                      /* JS_CLASS_PROMISE */
    { JS_ATOM_PromiseResolveFunction, jsPromiseResolveFunctionFinalizer, jsPromiseResolveFunctionMark }, /* JS_CLASS_PROMISE_RESOLVE_FUNCTION */
    { JS_ATOM_PromiseRejectFunction, jsPromiseResolveFunctionFinalizer, jsPromiseResolveFunctionMark }, /* JS_CLASS_PROMISE_REJECT_FUNCTION */
    { JS_ATOM_AsyncFunction, jsBytecodeFunctionFinalizer, jsBytecodeFunctionMark },  /* JS_CLASS_ASYNC_FUNCTION */
    { JS_ATOM_AsyncFunctionResolve, jsAsyncFunctionResolveFinalizer, jsAsyncFunctionResolveMark }, /* JS_CLASS_ASYNC_FUNCTION_RESOLVE */
    { JS_ATOM_AsyncFunctionReject, jsAsyncFunctionResolveFinalizer, jsAsyncFunctionResolveMark }, /* JS_CLASS_ASYNC_FUNCTION_REJECT */
    { JS_ATOM_empty_string, jsAsyncFromSyncIteratorFinalizer, jsAsyncFromSyncIteratorMark }, /* JS_CLASS_ASYNC_FROM_SYNC_ITERATOR */
    { JS_ATOM_AsyncGeneratorFunction, jsBytecodeFunctionFinalizer, jsBytecodeFunctionMark },  /* JS_CLASS_ASYNC_GENERATOR_FUNCTION */
    { JS_ATOM_AsyncGenerator, jsAsyncGeneratorFinalizer, jsAsyncGeneratorMark },  /* JS_CLASS_ASYNC_GENERATOR */
    { JS_ATOM_AsyncDisposableStack, jsDisposableStackFinalizer, jsDisposableStackMark }, /* JS_CLASS_ASYNC_DISPOSABLE_STACK */};

int JSContext::AddIntrinsicPromise()
{
    JSContext *context = this;
    JSRuntime *runtime = context->runtime;
    JSValue obj1;
    JSCFunctionType ft;

    if (!runtime->IsRegisteredClass(JS_CLASS_PROMISE)) {
        if (initializeClassRange(runtime, jsAsyncClassDefinition, JS_CLASS_PROMISE,
                             countof(jsAsyncClassDefinition)))
            return -1;
        runtime->classArray[JS_CLASS_PROMISE_RESOLVE_FUNCTION].call = jsPromiseResolveFunctionCall;
        runtime->classArray[JS_CLASS_PROMISE_REJECT_FUNCTION].call = jsPromiseResolveFunctionCall;
        runtime->classArray[JS_CLASS_ASYNC_FUNCTION].call = jsAsyncFunctionCall;
        runtime->classArray[JS_CLASS_ASYNC_FUNCTION_RESOLVE].call = jsAsyncFunctionResolveCall;
        runtime->classArray[JS_CLASS_ASYNC_FUNCTION_REJECT].call = jsAsyncFunctionResolveCall;
        runtime->classArray[JS_CLASS_ASYNC_GENERATOR_FUNCTION].call = jsAsyncGeneratorFunctionCall;
    }

    /* Promise */
    obj1 = context->NewCConstructor(JS_CLASS_PROMISE, CSTR("Promise"),
                                     jsPromiseConstructor, 1, JS_CFUNC_constructor, 0,
                                     JS_UNDEFINED,
                                     jsPromiseFunctions, countof(jsPromiseFunctions),
                                     jsPromisePrototypeFunctions, countof(jsPromisePrototypeFunctions),
                                     0);
    if (JS_IsException(obj1))
        return -1;
    context->promiseConstructor = obj1;
    
    /* AsyncFunction */
    ft.generic_magic = jsFunctionConstructor;
    obj1 = context->NewCConstructor(JS_CLASS_ASYNC_FUNCTION, CSTR("AsyncFunction"),
                                     ft.generic, 1, JS_CFUNC_constructor_or_func_magic, JS_FUNC_ASYNC,
                                     context->functionConstructor,
                                     NULL, 0,
                                     jsAsyncFunctionPrototypeFunctions, countof(jsAsyncFunctionPrototypeFunctions),
                                     JS_NEW_CTOR_NO_GLOBAL | JS_NEW_CTOR_READONLY);
    if (JS_IsException(obj1))
        return -1;
    context->FreeValue(obj1);
    
    /* AsyncIteratorPrototype */
    context->asyncIteratorPrototype =
        JS_NewObjectProtoList(context,  context->classPrototype[JS_CLASS_OBJECT],
                              jsAsyncIteratorPrototypeFunctions,
                              countof(jsAsyncIteratorPrototypeFunctions));
    if (JS_IsException(context->asyncIteratorPrototype))
        return -1;

    /* AsyncFromSyncIteratorPrototype */
    context->classPrototype[JS_CLASS_ASYNC_FROM_SYNC_ITERATOR] =
        JS_NewObjectProtoList(context, context->asyncIteratorPrototype,
                              jsAsyncFromSyncIteratorPrototypeFunctions,
                              countof(jsAsyncFromSyncIteratorPrototypeFunctions));
    if (JS_IsException(context->classPrototype[JS_CLASS_ASYNC_FROM_SYNC_ITERATOR]))
        return -1;
    
    /* AsyncGeneratorPrototype */
    context->classPrototype[JS_CLASS_ASYNC_GENERATOR] =
        JS_NewObjectProtoList(context, context->asyncIteratorPrototype, 
                              jsAsyncGeneratorPrototypeFunctions,
                              countof(jsAsyncGeneratorPrototypeFunctions));
    if (JS_IsException(context->classPrototype[JS_CLASS_ASYNC_GENERATOR]))
        return -1;

    /* AsyncGeneratorFunction */
    ft.generic_magic = jsFunctionConstructor;
    obj1 = context->NewCConstructor(JS_CLASS_ASYNC_GENERATOR_FUNCTION, CSTR("AsyncGeneratorFunction"),
                                     ft.generic, 1, JS_CFUNC_constructor_or_func_magic, JS_FUNC_ASYNC_GENERATOR,
                                     context->functionConstructor,
                                     NULL, 0,
                                     jsAsyncGeneratorFunctionPrototypeFunctions, countof(jsAsyncGeneratorFunctionPrototypeFunctions),
                                     JS_NEW_CTOR_NO_GLOBAL | JS_NEW_CTOR_READONLY);
    if (JS_IsException(obj1))
        return -1;
    context->FreeValue(obj1);

    if (JS_SetConstructor2(context, context->classPrototype[JS_CLASS_ASYNC_GENERATOR_FUNCTION],
                           context->classPrototype[JS_CLASS_ASYNC_GENERATOR],
                           JS_PROP_CONFIGURABLE, JS_PROP_CONFIGURABLE))
        return -1;

    ft.generic_magic = jsDisposableStackConstructor;
    obj1 = context->NewCConstructor(JS_CLASS_ASYNC_DISPOSABLE_STACK, CSTR("AsyncDisposableStack"),
                              ft.generic, 0, JS_CFUNC_constructor_or_func_magic, JS_CLASS_ASYNC_DISPOSABLE_STACK,
                              JS_UNDEFINED,
                              NULL, 0,
                              jsAsyncDisposableStackPrototypeFunctions,
                              countof(jsAsyncDisposableStackPrototypeFunctions),
                              0);
    if (JS_IsException(obj1))
        return -1;
    context->FreeValue(obj1);
    return 0;
}
