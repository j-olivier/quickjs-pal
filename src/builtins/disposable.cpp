/*
 * QuickJS Javascript Engine
 *
 * explicit resource management
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* Explicit resource management */

enum {
    JS_DISPOSE_HINT_SYNC,   /* use: Call(method, value) */
    JS_DISPOSE_HINT_ADOPT,  /* adopt: Call(method, undefined, [value]) */
    JS_DISPOSE_HINT_DEFER,  /* defer: Call(method, undefined) */
};

typedef struct JSDisposableResource {
    JSValue value;
    JSValue method; /* dispose method */
    uint8_t hint;
} JSDisposableResource;

typedef struct JSDisposableStack {
    BOOL disposed;
    int resource_count;
    int resourceCapacity;
    JSDisposableResource *resources;
} JSDisposableStack;

JSValue jsNewSuppressedError(JSContext *context, JSValueConst error,
                                       JSValueConst suppressed)
{
    JSValue object;

    /* Construct via the intrinsic prototype rather than going through
       SuppressedError.prototype.constructor, which is user-writable. */
    object = context->NewObjectProtoClass(context->nativeErrorPrototype[JS_SUPPRESSED_ERROR],
                                 JS_CLASS_ERROR);
    if (JS_IsException(object))
        return JS_EXCEPTION;
    if (JS_DefinePropertyValueC(context, object, JS_ATOM_error, error,
                               JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0 ||
        JS_DefinePropertyValueC(context, object, JS_ATOM_suppressed, suppressed,
                               JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    buildBacktrace(context, object, NULL, 0, 0,
                    JS_BACKTRACE_FLAG_SKIP_FIRST_LEVEL);
    return object;
}

/* Perform DisposeResources. Returns 0 on success, -1 on exception.
   completion_error is the pending error (JS_UNDEFINED if none).
   It is consumed (freed) by this function. */
static int jsDisposeResources(JSContext *context, JSDisposableStack *ds,
                                JSValue completionError)
{
    JSValue error = completionError;
    BOOL hasError = !JS_IsUndefined(error);
    int i;

    ds->disposed = TRUE;
    /* dispose in LIFO order */
    for (i = ds->resource_count - 1; i >= 0; i--) {
        JSDisposableResource *result = &ds->resources[i];
        JSValue returnValue;
        if (JS_IsUndefined(result->method)) {
            /* null/undefined resource, skip */
            context->FreeValue(result->value);
            result->value = JS_UNDEFINED;
            continue;
        }
        switch (result->hint) {
        case JS_DISPOSE_HINT_ADOPT:
            returnValue = context->Call(result->method, JS_UNDEFINED, 1, vc(&result->value));
            break;
        case JS_DISPOSE_HINT_DEFER:
            returnValue = context->Call(result->method, JS_UNDEFINED, 0, NULL);
            break;
        default: /* JS_DISPOSE_HINT_SYNC */
            returnValue = context->Call(result->method, result->value, 0, NULL);
            break;
        }
        context->FreeValue(result->value);
        context->FreeValue(result->method);
        result->value = JS_UNDEFINED;
        result->method = JS_UNDEFINED;
        if (JS_IsException(returnValue)) {
            JSValue newError = context->GetException();
            if (hasError) {
                JSValue suppressed = jsNewSuppressedError(context, newError, error);
                context->FreeValue(newError);
                context->FreeValue(error);
                if (JS_IsException(suppressed)) {
                    error = context->GetException();
                } else {
                    error = suppressed;
                }
            } else {
                error = newError;
                hasError = TRUE;
            }
        } else {
            context->FreeValue(returnValue);
        }
    }
    ds->resource_count = 0;
    if (hasError) {
        context->Throw(error);
        return -1;
    }
    return 0;
}

void JSRuntime::DisposableStackClear(JSDisposableStack *ds)
{
    JSRuntime *runtime = this;
    int i;
    for (i = 0; i < ds->resource_count; i++) {
        runtime->FreeValue(ds->resources[i].value);
        runtime->FreeValue(ds->resources[i].method);
    }
    runtime->Free(ds->resources);
}

static int jsDisposableStackAdd(JSContext *context, JSDisposableStack *ds,
                                   JSValueConst value, JSValueConst method,
                                   int hint)
{
    if (jsExpandArrayMinimum(context, &ds->resources, &ds->resourceCapacity,
                            ds->resource_count + 1, 4)) {
            return -1;
    }
    ds->resources[ds->resource_count].value = context->DupValue(value);
    ds->resources[ds->resource_count].method = context->DupValue(method);
    ds->resources[ds->resource_count].hint = hint;
    ds->resource_count++;
    return 0;
}

JSValue jsSyncDisposeWrapper(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues,
                                       int magic, JSValue *functionData)
{
    JSValueConst method = functionData[0];
    JSValue returnValue = context->Call(method, thisValue, 0, NULL);
    if (JS_IsException(returnValue))
        return JS_EXCEPTION;
    context->FreeValue(returnValue);
    return JS_UNDEFINED;
}

static JSValue jsGetDisposeMethod(JSContext *context, JSValueConst value, int hint)
{
    JSValue method;

    if (hint == 1) {
        /* async: try Symbol.asyncDispose first */
        method = context->GetProperty(value, JS_ATOM_Symbol_asyncDispose);
        if (JS_IsException(method))
            return JS_EXCEPTION;
        if (!JS_IsUndefined(method) && !JS_IsNull(method)) {
            if (!JS_IsFunction(context, method)) {
                context->FreeValue(method);
                return context->ThrowTypeError("property is not a function");
            }
            return method;
        }
        context->FreeValue(method);
        /* Fall back to Symbol.dispose, but wrap it so its return value is
           NOT awaited (per spec GetDisposeMethod). */
        method = context->GetProperty(value, JS_ATOM_Symbol_dispose);
        if (JS_IsException(method))
            return JS_EXCEPTION;
        if (JS_IsUndefined(method) || JS_IsNull(method))
            return context->ThrowTypeError("property is not a function");
        if (!JS_IsFunction(context, method)) {
            context->FreeValue(method);
            return context->ThrowTypeError("property is not a function");
        }

        {
            JSValue data[1], wrapped;
            data[0] = method;
            wrapped = context->NewCFunctionData(jsSyncDisposeWrapper, 0, 0,
                                          1, vc(data));
            context->FreeValue(method);
            return wrapped;
        }
    }

    /* sync dispose */
    method = context->GetProperty(value, JS_ATOM_Symbol_dispose);
    if (JS_IsException(method))
        return JS_EXCEPTION;
    if (JS_IsUndefined(method) || JS_IsNull(method))
        return context->ThrowTypeError("property is not a function");
    if (!JS_IsFunction(context, method)) {
        context->FreeValue(method);
        return context->ThrowTypeError("property is not a function");
    }
    return method;
}

JSValue jsDisposableStackConstructor(JSContext *context,
                                               JSValueConst new_target,
                                               int argumentCount, JSValueConst *argumentValues,
                                               int class_id)
{
    JSDisposableStack *s;
    JSValue object;

    if (JS_IsUndefined(new_target))
        return context->ThrowTypeError("Constructor requires 'new'");
    object = context->CreateFromConstructor(new_target, class_id);
    if (JS_IsException(object))
        return JS_EXCEPTION;
    s = (JSDisposableStack *)context->Mallocz(sizeof(*s));
    if (!s) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(object, s);
    return object;
}

void jsDisposableStackFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p;
    JSDisposableStack *s;

    p = JS_VALUE_GET_OBJ(value);
    s = (JSDisposableStack *)p->u.opaque;
    if (s) {
        runtime->DisposableStackClear(s);
        runtime->Free(s);
    }
}

void jsDisposableStackMark(JSRuntime *runtime, JSValueConst value,
                                     JS_MarkFunc *markFunction)
{
    JSObject *p;
    JSDisposableStack *s;
    int i;

    p = JS_VALUE_GET_OBJ(value);
    s = (JSDisposableStack *)p->u.opaque;
    if (s) {
        for (i = 0; i < s->resource_count; i++) {
            runtime->MarkValue(s->resources[i].value, markFunction);
            runtime->MarkValue(s->resources[i].method, markFunction);
        }
    }
}

static JSDisposableStack *jsDisposableStackGet(JSContext *context,
                                                  JSValueConst thisValue,
                                                  int class_id)
{
    JSDisposableStack *s;
    s = (JSDisposableStack *)context->GetOpaque2(thisValue, class_id);
    if (!s)
        return NULL;
    if (s->disposed) {
        context->ThrowReferenceError("DisposableStack has been disposed");
        return NULL;
    }
    return s;
}

static JSValue jsDisposableStackUse(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues, int class_id)
{
    JSDisposableStack *s;
    JSValueConst value;
    JSValue method;
    int hint = (class_id == JS_CLASS_ASYNC_DISPOSABLE_STACK) ? 1 : 0;

    s = jsDisposableStackGet(context, thisValue, class_id);
    if (!s)
        return JS_EXCEPTION;
    value = argumentValues[0];
    if (JS_IsNull(value) || JS_IsUndefined(value)) {
        /* For async stacks, a null/undefined resource still needs a record
           so disposeAsync performs the required Await(undefined). */
        if (class_id == JS_CLASS_ASYNC_DISPOSABLE_STACK) {
            if (jsDisposableStackAdd(context, s, JS_UNDEFINED, JS_UNDEFINED,
                                        JS_DISPOSE_HINT_SYNC) < 0)
                return JS_EXCEPTION;
        }
        return context->DupValue(value);
    }
    if (!JS_IsObject(value))
        return context->ThrowTypeError("not an object");
    method = jsGetDisposeMethod(context, value, hint);
    if (JS_IsException(method))
        return JS_EXCEPTION;
    if (jsDisposableStackAdd(context, s, value, method, JS_DISPOSE_HINT_SYNC) < 0) {
        context->FreeValue(method);
        return JS_EXCEPTION;
    }
    context->FreeValue(method);
    return context->DupValue(value);
}

static JSValue jsDisposableStackAdopt(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues, int class_id)
{
    JSDisposableStack *s;
    JSValueConst value, onDispose;

    s = jsDisposableStackGet(context, thisValue, class_id);
    if (!s)
        return JS_EXCEPTION;
    value = argumentValues[0];
    onDispose = argumentValues[1];
    if (!JS_IsFunction(context, onDispose))
        return context->ThrowTypeError("not a function");
    if (jsDisposableStackAdd(context, s, value, onDispose, JS_DISPOSE_HINT_ADOPT) < 0)
        return JS_EXCEPTION;
    return context->DupValue(value);
}

static JSValue jsDisposableStackDefer(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues, int class_id)
{
    JSDisposableStack *s;
    JSValueConst onDispose;

    s = jsDisposableStackGet(context, thisValue, class_id);
    if (!s)
        return JS_EXCEPTION;
    onDispose = argumentValues[0];
    if (!JS_IsFunction(context, onDispose))
        return context->ThrowTypeError("not a function");
    if (jsDisposableStackAdd(context, s, JS_UNDEFINED, onDispose, JS_DISPOSE_HINT_DEFER) < 0)
        return JS_EXCEPTION;
    return JS_UNDEFINED;
}

/* Simple .then handler that discards its argument and returns undefined;
   used to normalize the chain's resolved value after all disposals. */
JSValue jsAsyncDisposeToUndef(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues,
                                         int magic, JSValue *functionData)
{
    return JS_UNDEFINED;
}

static JSValue jsAsyncDisposeRethrow(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues,
                                        int magic, JSValue *functionData)
{
    JSValue previousError = context->DupValue(functionData[0]);
    if (magic == 0) {
        return context->Throw(previousError);
    } else {
        JSValue se = jsNewSuppressedError(context, argumentValues[0], previousError);
        context->FreeValue(previousError);
        if (JS_IsException(se))
            return JS_EXCEPTION;
        return context->Throw(se);
    }
}

static JSValue jsAsyncDisposeStep(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues,
                                     int magic, JSValue *functionData)
{
    JSValueConst value = functionData[0];
    JSValueConst method = functionData[1];
    int hint = functionData[2].as_int();
    BOOL hasPreviousError = (magic == 1);
    JSValue returnValue;

    if (JS_IsUndefined(method)) {
        /* null/undefined resource on async stack: Await(undefined) */
        if (hasPreviousError)
            return context->Throw(context->DupValue(argumentValues[0]));
        return JS_UNDEFINED;
    }

    switch (hint) {
    case JS_DISPOSE_HINT_ADOPT:
        returnValue = context->Call(method, JS_UNDEFINED, 1, &value);
        break;
    case JS_DISPOSE_HINT_DEFER:
        returnValue = context->Call(method, JS_UNDEFINED, 0, NULL);
        break;
    default:
        returnValue = context->Call(method, value, 0, NULL);
        break;
    }

    if (JS_IsException(returnValue)) {
        JSValue newError = context->GetException();
        if (hasPreviousError) {
            JSValue se = jsNewSuppressedError(context, newError, argumentValues[0]);
            context->FreeValue(newError);
            if (JS_IsException(se))
                return JS_EXCEPTION;
            return context->Throw(se);
        }
        return context->Throw(newError);
    }

    if (!hasPreviousError) {
        /* Propagate method result; next .then awaits it */
        return returnValue;
    }

    /* Await ret, then rethrow the stored error (possibly wrapped) */
    {
        JSValueConst previousError = argumentValues[0];
        JSValue returnValuePromise, resolveFunction, rejectFunction, thenArguments[2], result;
        returnValuePromise = jsPromiseResolve(context, context->promiseConstructor, 1, vc(&returnValue), 0);
        context->FreeValue(returnValue);
        if (JS_IsException(returnValuePromise))
            return JS_EXCEPTION;
        resolveFunction = context->NewCFunctionData(jsAsyncDisposeRethrow, 0, 0,
                                         1, &previousError);
        rejectFunction = context->NewCFunctionData(jsAsyncDisposeRethrow, 1, 1,
                                        1, &previousError);
        thenArguments[0] = resolveFunction;
        thenArguments[1] = rejectFunction;
        result = context->Invoke(returnValuePromise, JS_ATOM_then, 2, vc(thenArguments));
        context->FreeValue(resolveFunction);
        context->FreeValue(rejectFunction);
        context->FreeValue(returnValuePromise);
        return result;
    }
}

static JSValue jsDisposableStackDispose(JSContext *context,
                                           JSValueConst thisValue,
                                           int argumentCount,
                                           JSValueConst *argumentValues,
                                           int class_id)
{
    JSDisposableStack *s;

    s = (JSDisposableStack *)context->GetOpaque2(thisValue, class_id);
    if (!s) {
        if (class_id == JS_CLASS_ASYNC_DISPOSABLE_STACK) {
            JSValue exc = context->GetException();
            JSValue p = jsPromiseResolve(context, context->promiseConstructor, 1, vc(&exc),
                                           /*is_reject*/1);
            context->FreeValue(exc);
            return p;
        }
        return JS_EXCEPTION;
    }
    if (s->disposed) {
        if (class_id == JS_CLASS_ASYNC_DISPOSABLE_STACK) {
            JSValue undef = JS_UNDEFINED;
            return jsPromiseResolve(context, context->promiseConstructor, 1, vc(&undef),
                                      /*is_reject*/0);
        }
        return JS_UNDEFINED;
    }
    if (class_id == JS_CLASS_ASYNC_DISPOSABLE_STACK) {
        /* Per spec DisposeResources: iterate resources in LIFO order and
           for each do Call + Await. The first Call happens synchronously
           inside disposeAsync(); subsequent Calls fire in microtasks via a
           Promise.then() chain so that each call sees the previous
           dispose's promise already settled. */
        int i, count = s->resource_count;
        JSValue chain, undef, returnValue;

        s->disposed = TRUE;

        /* First (top-of-stack) resource: synchronous Call. */
        undef = JS_UNDEFINED;
        i = count - 1;
        if (i < 0) {
            chain = jsPromiseResolve(context, context->promiseConstructor, 1, vc(&undef),
                                       /*is_reject*/0);
            if (JS_IsException(chain))
                goto asyncDisposeFail;
        } else {
            JSDisposableResource *result = &s->resources[i];
            if (JS_IsUndefined(result->method)) {
                /* null/undefined resource: Await(undefined) */
                chain = jsPromiseResolve(context, context->promiseConstructor, 1,
                                           vc(&undef), /*is_reject*/0);
            } else {
                switch (result->hint) {
                case JS_DISPOSE_HINT_ADOPT:
                    returnValue = context->Call(result->method, JS_UNDEFINED, 1,
                                  vc(&result->value));
                    break;
                case JS_DISPOSE_HINT_DEFER:
                    returnValue = context->Call(result->method, JS_UNDEFINED, 0, NULL);
                    break;
                default:
                    returnValue = context->Call(result->method, result->value, 0, NULL);
                    break;
                }
                if (JS_IsException(returnValue)) {
                    JSValue error = context->GetException();
                    chain = jsPromiseResolve(context, context->promiseConstructor, 1,
                                               vc(&error), /*is_reject*/1);
                    context->FreeValue(error);
                } else {
                    chain = jsPromiseResolve(context, context->promiseConstructor, 1,
                                               vc(&returnValue), /*is_reject*/0);
                    context->FreeValue(returnValue);
                }
            }
            context->FreeValue(result->value);
            context->FreeValue(result->method);
            result->value = JS_UNDEFINED;
            result->method = JS_UNDEFINED;
            if (JS_IsException(chain)) {
                i--;
                goto asyncDisposeFail;
            }
            i--;
        }

        /* Remaining resources: chain lazy steps. */
        for (; i >= 0; i--) {
            JSDisposableResource *result = &s->resources[i];
            JSValueConst data[3];
            JSValue hintValue, resolveFunction, rejectFunction, thenArguments[2], newChain;

            hintValue = context->NewInt32(result->hint);
            data[0] = result->value;
            data[1] = result->method;
            data[2] = hintValue;
            resolveFunction = context->NewCFunctionData(jsAsyncDisposeStep, 0, 0,
                                             3, data);
            rejectFunction = context->NewCFunctionData(jsAsyncDisposeStep, 1, 1,
                                            3, data);
            context->FreeValue(hintValue);
            context->FreeValue(result->value);
            context->FreeValue(result->method);
            result->value = JS_UNDEFINED;
            result->method = JS_UNDEFINED;
            if (JS_IsException(resolveFunction) || JS_IsException(rejectFunction)) {
                context->FreeValue(resolveFunction);
                context->FreeValue(rejectFunction);
                context->FreeValue(chain);
                chain = JS_EXCEPTION;
                goto asyncDisposeFail;
            }
            thenArguments[0] = resolveFunction;
            thenArguments[1] = rejectFunction;
            newChain = context->Invoke(chain, JS_ATOM_then, 2, vc(thenArguments));
            context->FreeValue(resolveFunction);
            context->FreeValue(rejectFunction);
            context->FreeValue(chain);
            if (JS_IsException(newChain)) {
                chain = JS_EXCEPTION;
                goto asyncDisposeFail;
            }
            chain = newChain;
        }
        s->resource_count = 0;

        if (count > 0) {
            JSValue undefFunction, thenArguments[1], newChain;
            undefFunction = context->NewCFunctionData(jsAsyncDisposeToUndef,
                                           0, 0, 0, NULL);
            if (JS_IsException(undefFunction)) {
                context->FreeValue(chain);
                return JS_EXCEPTION;
            }
            thenArguments[0] = undefFunction;
            newChain = context->Invoke(chain, JS_ATOM_then, 1, vc(thenArguments));
            context->FreeValue(undefFunction);
            context->FreeValue(chain);
            return newChain;
        }
        return chain;

    asyncDisposeFail:
        for (; i >= 0; i--) {
            JSDisposableResource *result = &s->resources[i];
            context->FreeValue(result->value);
            context->FreeValue(result->method);
            result->value = JS_UNDEFINED;
            result->method = JS_UNDEFINED;
        }
        s->resource_count = 0;
        return JS_EXCEPTION;
    }
    if (jsDisposeResources(context, s, JS_UNDEFINED) < 0)
        return JS_EXCEPTION;
    return JS_UNDEFINED;
}

static JSValue jsDisposableStackMove(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues, int class_id)
{
    JSDisposableStack *s, *ns;
    JSValue newObject;

    s = jsDisposableStackGet(context, thisValue, class_id);
    if (!s)
        return JS_EXCEPTION;
    /* Use the intrinsic prototype directly so tampering with the global
       binding or subclassing cannot redirect move(). */
    newObject = context->NewObjectProtoClass(context->classPrototype[class_id],
                                     class_id);
    if (JS_IsException(newObject))
        return JS_EXCEPTION;
    ns = (JSDisposableStack *)context->Mallocz(sizeof(*ns));
    if (!ns) {
        context->FreeValue(newObject);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(newObject, ns);
    /* Transfer resources to new stack */
    ns->resources = s->resources;
    ns->resource_count = s->resource_count;
    ns->resourceCapacity = s->resourceCapacity;
    /* Reset original stack */
    s->resources = NULL;
    s->resource_count = 0;
    s->resourceCapacity = 0;
    s->disposed = TRUE;
    return newObject;
}

static JSValue jsDisposableStackGetDisposed(JSContext *context,
                                                JSValueConst thisValue, int class_id)
{
    JSDisposableStack *s;

    s = (JSDisposableStack *)context->GetOpaque2(thisValue, class_id);
    if (!s)
        return JS_EXCEPTION;
    return context->NewBool(s->disposed);
}

const JSCFunctionListEntry jsDisposableStackPrototypeFunctions[] = {
    JS_CFUNC_MAGIC_DEF("adopt", 2, jsDisposableStackAdopt, JS_CLASS_DISPOSABLE_STACK ),
    JS_CFUNC_MAGIC_DEF("defer", 1, jsDisposableStackDefer, JS_CLASS_DISPOSABLE_STACK ),
    JS_CFUNC_MAGIC_DEF("dispose", 0, jsDisposableStackDispose, JS_CLASS_DISPOSABLE_STACK ),
    JS_CFUNC_MAGIC_DEF("move", 0, jsDisposableStackMove, JS_CLASS_DISPOSABLE_STACK ),
    JS_CFUNC_MAGIC_DEF("use", 1, jsDisposableStackUse, JS_CLASS_DISPOSABLE_STACK ),
    JS_CGETSET_MAGIC_DEF("disposed", jsDisposableStackGetDisposed, NULL, JS_CLASS_DISPOSABLE_STACK ),
    JS_ALIAS_DEF("[Symbol.dispose]", "dispose" ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "DisposableStack", JS_PROP_CONFIGURABLE ),
};

const JSCFunctionListEntry jsAsyncDisposableStackPrototypeFunctions[] = {
    JS_CFUNC_MAGIC_DEF("adopt", 2, jsDisposableStackAdopt, JS_CLASS_ASYNC_DISPOSABLE_STACK ),
    JS_CFUNC_MAGIC_DEF("defer", 1, jsDisposableStackDefer, JS_CLASS_ASYNC_DISPOSABLE_STACK ),
    JS_CFUNC_MAGIC_DEF("disposeAsync", 0, jsDisposableStackDispose, JS_CLASS_ASYNC_DISPOSABLE_STACK ),
    JS_CFUNC_MAGIC_DEF("move", 0, jsDisposableStackMove, JS_CLASS_ASYNC_DISPOSABLE_STACK ),
    JS_CFUNC_MAGIC_DEF("use", 1, jsDisposableStackUse, JS_CLASS_ASYNC_DISPOSABLE_STACK ),
    JS_CGETSET_MAGIC_DEF("disposed", jsDisposableStackGetDisposed, NULL, JS_CLASS_ASYNC_DISPOSABLE_STACK ),
    JS_ALIAS_DEF("[Symbol.asyncDispose]", "disposeAsync" ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "AsyncDisposableStack", JS_PROP_CONFIGURABLE),
};
