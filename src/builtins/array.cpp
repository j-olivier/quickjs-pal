/*
 * QuickJS Javascript Engine
 *
 * Array
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* Array */

static int JS_CopySubArray(JSContext *context,
                           JSValueConst object, int64_t toPosition,
                           int64_t fromPosition, int64_t count, int dir)
{
    JSObject *p;
    int64_t i, from, to, length;
    JSValue value;
    int fromPresent;

    p = NULL;
    if (object.tag() == JS_TAG_OBJECT) {
        p = JS_VALUE_GET_OBJ(object);
        if (p->class_id != JS_CLASS_ARRAY || !p->fastArray) {
            p = NULL;
        }
    }

    for (i = 0; i < count; ) {
        if (dir < 0) {
            from = fromPosition + count - i - 1;
            to = toPosition + count - i - 1;
        } else {
            from = fromPosition + i;
            to = toPosition + i;
        }
        if (p && p->fastArray &&
            from >= 0 && from < (length = p->u.array.count)  &&
            to >= 0 && to < length) {
            int64_t l, j;
            /* Fast path for fast arrays. Since we don't look at the
               prototype chain, we can optimize only the cases where
               all the elements are present in the array. */
            l = count - i;
            if (dir < 0) {
                l = minimumInt64(l, from + 1);
                l = minimumInt64(l, to + 1);
                for(j = 0; j < l; j++) {
                    set_value(context, &p->u.array.u.values[to - j],
                              context->DupValue(p->u.array.u.values[from - j]));
                }
            } else {
                l = minimumInt64(l, length - from);
                l = minimumInt64(l, length - to);
                for(j = 0; j < l; j++) {
                    set_value(context, &p->u.array.u.values[to + j],
                              context->DupValue(p->u.array.u.values[from + j]));
                }
            }
            i += l;
        } else {
            fromPresent = JS_TryGetPropertyInt64(context, object, from, &value);
            if (fromPresent < 0)
                goto exception;

            if (fromPresent) {
                if (context->SetPropertyInt64(object, to, value) < 0)
                    goto exception;
            } else {
                if (JS_DeletePropertyInt64(context, object, to, JS_PROP_THROW) < 0)
                    goto exception;
            }
            i++;
        }
    }
    return 0;

 exception:
    return -1;
}

JSValue jsArrayConstructor(JSContext *context, JSValueConst new_target,
                                    int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    int i;

    object = context->CreateFromConstructor(new_target, JS_CLASS_ARRAY);
    if (JS_IsException(object))
        return object;
    if (argumentCount == 1 && JS_IsNumber(argumentValues[0])) {
        uint32_t length;
        if (JS_ToArrayLengthFree(context, &length, context->DupValue(argumentValues[0]), TRUE))
            goto fail;
        if (context->SetProperty(object, JS_ATOM_length, context->NewUint32(length)) < 0)
            goto fail;
    } else {
        for(i = 0; i < argumentCount; i++) {
            if (JS_CreateDataPropertyUint32(context, object, i, context->DupValue(argumentValues[i]), JS_PROP_THROW) < 0)
                goto fail;
        }
    }
    return object;
fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue jsArrayFrom(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    // from(items, mapfn = void 0, this_arg = void 0)
    JSValueConst items = argumentValues[0], mapfn, thisArgument;
    JSValueConst arguments[2];
    JSValue iterator, r, v, v2, arrayLike, nextMethod, enum_obj;
    int64_t k, length;
    int done, mapping;

    mapping = FALSE;
    mapfn = JS_UNDEFINED;
    thisArgument = JS_UNDEFINED;
    r = JS_UNDEFINED;
    arrayLike = JS_UNDEFINED;
    iterator = JS_UNDEFINED;
    enum_obj = JS_UNDEFINED;
    nextMethod = JS_UNDEFINED;

    if (argumentCount > 1) {
        mapfn = argumentValues[1];
        if (!JS_IsUndefined(mapfn)) {
            if (checkFunction(context, mapfn))
                goto exception;
            mapping = 1;
            if (argumentCount > 2)
                thisArgument = argumentValues[2];
        }
    }
    iterator = context->GetProperty(items, JS_ATOM_Symbol_iterator);
    if (JS_IsException(iterator))
        goto exception;
    if (!JS_IsUndefined(iterator) && !JS_IsNull(iterator)) {
        if (!JS_IsFunction(context, iterator)) {
            context->ThrowTypeError("value is not iterable");
            goto exception;
        }
        if (JS_IsConstructor(context, thisValue))
            r = context->CallConstructor(thisValue, 0, NULL);
        else
            r = context->NewArray();
        if (JS_IsException(r))
            goto exception;
        enum_obj = JS_GetIterator2(context, items, iterator);
        if (JS_IsException(enum_obj))
            goto exception;
        nextMethod = context->GetProperty(enum_obj, JS_ATOM_next);
        if (JS_IsException(nextMethod))
            goto exception;
        for (k = 0;; k++) {
            v = context->IteratorNext(enum_obj, nextMethod, &done);
            if (JS_IsException(v))
                goto exception;
            if (done)
                break;
            if (mapping) {
                arguments[0] = v;
                arguments[1] = context->NewInt32(k);
                v2 = context->Call(mapfn, thisArgument, 2, arguments);
                context->FreeValue(v);
                v = v2;
                if (JS_IsException(v))
                    goto exceptionClose;
            }
            if (JS_DefinePropertyValueInt64(context, r, k, v,
                                            JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                goto exceptionClose;
        }
    } else {
        arrayLike = context->ToObject(items);
        if (JS_IsException(arrayLike))
            goto exception;
        if (jsGetLength64(context, &length, arrayLike) < 0)
            goto exception;
        v = context->NewInt64(length);
        arguments[0] = v;
        if (JS_IsConstructor(context, thisValue)) {
            r = context->CallConstructor(thisValue, 1, arguments);
        } else {
            r = jsArrayConstructor(context, JS_UNDEFINED, 1, arguments);
        }
        context->FreeValue(v);
        if (JS_IsException(r))
            goto exception;
        for(k = 0; k < length; k++) {
            v = JS_GetPropertyInt64(context, arrayLike, k);
            if (JS_IsException(v))
                goto exception;
            if (mapping) {
                arguments[0] = v;
                arguments[1] = context->NewInt32(k);
                v2 = context->Call(mapfn, thisArgument, 2, arguments);
                context->FreeValue(v);
                v = v2;
                if (JS_IsException(v))
                    goto exception;
            }
            if (JS_DefinePropertyValueInt64(context, r, k, v,
                                            JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                goto exception;
        }
    }
    if (context->SetProperty(r, JS_ATOM_length, context->NewUint32(k)) < 0)
        goto exception;
    goto done;

 exceptionClose:
    context->IteratorClose(enum_obj, TRUE);
 exception:
    context->FreeValue(r);
    r = JS_EXCEPTION;
 done:
    context->FreeValue(arrayLike);
    context->FreeValue(iterator);
    context->FreeValue(enum_obj);
    context->FreeValue(nextMethod);
    return r;
}

/* Array.fromAsync: the iteration is performed by a state machine:
   each Await suspends the machine and the promise reaction functions
   resume it.
*/

enum {
    AFS_STATE_START = 0,   /* get the iterator and create the array */
    AFS_STATE_CALL_NEXT,   /* call the next method and await the result */
    AFS_STATE_NEXT_RESULT, /* resumed with the awaited next result */
    AFS_STATE_MAPPED,      /* resumed with the awaited mapped value */
    AFS_STATE_KVALUE_CALL, /* read the property and await it */
    AFS_STATE_KVALUE,      /* resumed with the awaited property value */
    AFS_STATE_MAPPED_LIKE, /* resumed with the awaited mapped value */
    AFS_STATE_CLOSE,       /* resumed after closing the iterator */
};

void jsArrayFromAsyncFinalizer(JSRuntime *runtime, JSValue value)
{
    JSArrayFromAsyncData *s = JS_VALUE_GET_OBJ(value)->u.arrayFromAsyncData;
    int i;

    if (!s)
        return;
    runtime->FreeValue(s->promise);
    for (i = 0; i < 2; i++)
        runtime->FreeValue(s->resolvingFunctions[i]);
    runtime->FreeValue(s->items);
    runtime->FreeValue(s->constructor);
    runtime->FreeValue(s->mapper);
    runtime->FreeValue(s->thisArgument);
    runtime->FreeValue(s->iterator);
    runtime->FreeValue(s->nextMethod);
    runtime->FreeValue(s->array);
    runtime->FreeValue(s->arrayLike);
    runtime->FreeValue(s->value);
    runtime->FreeValue(s->error);
    runtime->Free(s);
}

void jsArrayFromAsyncMark(JSRuntime *runtime, JSValueConst value,
                                     JS_MarkFunc *markFunction)
{
    JSArrayFromAsyncData *s = JS_VALUE_GET_OBJ(value)->u.arrayFromAsyncData;
    int i;

    if (!s)
        return;
    runtime->MarkValue(s->promise, markFunction);
    for (i = 0; i < 2; i++)
        runtime->MarkValue(s->resolvingFunctions[i], markFunction);
    runtime->MarkValue(s->items, markFunction);
    runtime->MarkValue(s->constructor, markFunction);
    runtime->MarkValue(s->mapper, markFunction);
    runtime->MarkValue(s->thisArgument, markFunction);
    runtime->MarkValue(s->iterator, markFunction);
    runtime->MarkValue(s->nextMethod, markFunction);
    runtime->MarkValue(s->array, markFunction);
    runtime->MarkValue(s->arrayLike, markFunction);
    runtime->MarkValue(s->value, markFunction);
    runtime->MarkValue(s->error, markFunction);
}

static void arrayFromAsyncResolve(JSContext *context, JSArrayFromAsyncData *s,
                                     JSValueConst value)
{
    JSValue returnValue;

    returnValue = context->Call(s->resolvingFunctions[0], JS_UNDEFINED, 1, &value);
    context->FreeValue(returnValue);
}

static void arrayFromAsyncReject(JSContext *context, JSArrayFromAsyncData *s,
                                    JSValueConst error)
{
    JSValue returnValue;

    returnValue = context->Call(s->resolvingFunctions[1], JS_UNDEFINED, 1, &error);
    context->FreeValue(returnValue);
}

static void jsArrayFromAsyncResume(JSContext *context, JSValueConst object,
                                       JSArrayFromAsyncData *s);

static JSValue arrayFromAsyncHandler(JSContext *context,
                                        JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues,
                                        int magic, JSValue *functionData);

/* Await(value): resume the state machine with the awaited value. */
static int arrayFromAsyncAwait(JSContext *context, JSValueConst object,
                                  JSValueConst value, int nextState)
{
    JSArrayFromAsyncData *s =
(JSArrayFromAsyncData *)        context->GetOpaque2(object, JS_CLASS_ARRAY_FROM_ASYNC);
    JSValue promise, funcs[2], undef[2];
    int i, result;

    promise = jsPromiseResolve(context, context->promiseConstructor, 1, &value, 0);
    if (JS_IsException(promise))
        return -1;
    s->state = nextState;
    for (i = 0; i < 2; i++) {
        funcs[i] = context->NewCFunctionData(arrayFromAsyncHandler, 1,
                                       i, 1, (JSValueConst *)&object);
        if (JS_IsException(funcs[i])) {
            context->FreeValue(promise);
            while (--i >= 0)
                context->FreeValue(funcs[i]);
            return -1;
        }
        undef[i] = JS_UNDEFINED;
    }
    result = performPromiseThen(context, promise, (JSValueConst *)funcs,
                               (JSValueConst *)undef);
    context->FreeValue(promise);
    for (i = 0; i < 2; i++)
        context->FreeValue(funcs[i]);
    return result;
}

/* An abrupt completion occurred: close the iterator if there is one
   (AsyncIteratorClose) and reject the promise. The original error is
   not replaced by the errors of the closing. */
static void arrayFromAsyncFail(JSContext *context, JSValueConst object,
                                  JSValueConst error)
{
    JSArrayFromAsyncData *s =
(JSArrayFromAsyncData *)        context->GetOpaque2(object, JS_CLASS_ARRAY_FROM_ASYNC);
    JSValue method, returnValue;
    int result;

    if (!s->hasIterator) {
        arrayFromAsyncReject(context, s, error);
        return;
    }
    context->FreeValue(s->error);
    s->error = context->DupValue(error);
    method = context->GetProperty(s->iterator, JS_ATOM_return);
    if (JS_IsException(method))
        method = JS_UNDEFINED;
    if (JS_IsUndefined(method) || JS_IsNull(method)) {
        context->FreeValue(method);
        arrayFromAsyncReject(context, s, error);
        return;
    }
    returnValue = context->Call(method, s->iterator, 0, NULL);
    context->FreeValue(method);
    if (JS_IsException(returnValue) || !JS_IsObject(returnValue)) {
        context->FreeValue(returnValue);
        arrayFromAsyncReject(context, s, error);
        return;
    }
    /* Await(returnResult), then reject with the original error */
    result = arrayFromAsyncAwait(context, object, returnValue, AFS_STATE_CLOSE);
    context->FreeValue(returnValue);
    if (result < 0)
        arrayFromAsyncReject(context, s, error);
}

/* an exception is pending: close the iterator if needed and reject */
static void arrayFromAsyncThrow(JSContext *context, JSValueConst object)
{
    JSArrayFromAsyncData *s =
(JSArrayFromAsyncData *)        context->GetOpaque2(object, JS_CLASS_ARRAY_FROM_ASYNC);
    JSValue error;

    error = context->GetException();
    if (s->hasIterator)
        arrayFromAsyncFail(context, object, error);
    else
        arrayFromAsyncReject(context, s, error);
    context->FreeValue(error);
}

/* an exception is pending: reject without closing (no iterator) */
static void arrayFromAsyncThrowPlain(JSContext *context,
                                         JSArrayFromAsyncData *s)
{
    JSValue error;

    error = context->GetException();
    arrayFromAsyncReject(context, s, error);
    context->FreeValue(error);
}

static void jsArrayFromAsyncResume(JSContext *context, JSValueConst object,
                                       JSArrayFromAsyncData *s)
{
    JSValue value, method, arguments[2], returnValue;
    int64_t length;
    int done;

    for (;;) {
        switch (s->state) {

        case AFS_STATE_START:
            method = context->GetProperty(s->items, JS_ATOM_Symbol_asyncIterator);
            if (JS_IsException(method))
                goto rejectStart;
            if (!JS_IsUndefined(method) && !JS_IsNull(method)) {
                s->iterator = JS_GetIterator2(context, s->items, method);
                context->FreeValue(method);
                if (JS_IsException(s->iterator)) {
                    s->iterator = JS_UNDEFINED;
                    goto rejectStart;
                }
                s->hasIterator = TRUE;
            } else {
                method = context->GetProperty(s->items, JS_ATOM_Symbol_iterator);
                if (JS_IsException(method))
                    goto rejectStart;
                if (!JS_IsUndefined(method) && !JS_IsNull(method)) {
                    JSValue syncIterator;
                    syncIterator = JS_GetIterator2(context, s->items, method);
                    context->FreeValue(method);
                    if (JS_IsException(syncIterator))
                        goto rejectStart;
                    s->iterator =
                        JS_CreateAsyncFromSyncIterator(context, syncIterator);
                    context->FreeValue(syncIterator);
                    if (JS_IsException(s->iterator)) {
                        s->iterator = JS_UNDEFINED;
                        goto rejectStart;
                    }
                    s->hasIterator = TRUE;
                }
            }
            if (s->hasIterator) {
                s->nextMethod = context->GetProperty(s->iterator,
                                                JS_ATOM_next);
                if (JS_IsException(s->nextMethod)) {
                    s->nextMethod = JS_UNDEFINED;
                    goto throwClose;
                }
                if (JS_IsConstructor(context, s->constructor)) {
                    value = context->CallConstructor(s->constructor, 0, NULL);
                } else {
                    value = context->NewArray();
                }
                if (JS_IsException(value))
                    goto throwClose;
                s->array = value;
                s->state = AFS_STATE_CALL_NEXT;
                continue;
            }
            /* neither an async nor a sync iterable: array like path */
            s->arrayLike = context->ToObject(s->items);
            if (JS_IsException(s->arrayLike)) {
                s->arrayLike = JS_UNDEFINED;
                goto rejectStart;
            }
            if (jsGetLength64(context, &length, s->arrayLike) < 0)
                goto rejectStart;
            s->length = length;
            arguments[0] = context->NewInt64(length);
            if (JS_IsConstructor(context, s->constructor)) {
                value = context->CallConstructor(s->constructor, 1, (JSValueConst *)arguments);
            } else {
                value = jsArrayConstructor(context, JS_UNDEFINED, 1, (JSValueConst *)arguments);
            }
            context->FreeValue(arguments[0]);
            if (JS_IsException(value))
                goto throwClose;
            s->array = value;
            s->k = 0;
            s->state = AFS_STATE_KVALUE_CALL;
            continue;

        case AFS_STATE_CALL_NEXT:
            returnValue = context->Call(s->nextMethod, s->iterator, 0, NULL);
            if (JS_IsException(returnValue))
                goto throwClose;
            done = arrayFromAsyncAwait(context, object, returnValue,
                                          AFS_STATE_NEXT_RESULT);
            context->FreeValue(returnValue);
            if (done < 0)
                goto throwClose;
            return;

        case AFS_STATE_NEXT_RESULT:
            value = s->value;
            s->value = JS_UNDEFINED;
            if (!JS_IsObject(value)) {
                context->FreeValue(value);
                context->ThrowTypeError("iterator result is not an object");
                goto throwClose;
            }
            returnValue = context->GetProperty(value, JS_ATOM_done);
            if (JS_IsException(returnValue)) {
                context->FreeValue(value);
                goto throwClose;
            }
            done = JS_ToBoolFree(context, returnValue);
            if (done) {
                context->FreeValue(value);
                if (context->SetProperty(s->array, JS_ATOM_length,
                                   context->NewInt64(s->k)) < 0)
                    goto throwClose;
                arrayFromAsyncResolve(context, s, s->array);
                return;
            }
            returnValue = context->GetProperty(value, JS_ATOM_value);
            context->FreeValue(value);
            if (JS_IsException(returnValue))
                goto throwClose;
            if (s->mapping) {
                arguments[0] = returnValue;
                arguments[1] = context->NewInt64(s->k);
                value = context->Call(s->mapper, s->thisArgument, 2, (JSValueConst *)arguments);
                context->FreeValue(returnValue);
                context->FreeValue(arguments[1]);
                if (JS_IsException(value))
                    goto throwClose;
                done = arrayFromAsyncAwait(context, object, value,
                                              AFS_STATE_MAPPED);
                context->FreeValue(value);
                if (done < 0)
                    goto throwClose;
                return;
            }
            done = JS_DefinePropertyValueInt64(context, s->array, s->k, returnValue,
                                               JS_PROP_C_W_E | JS_PROP_THROW);
            if (done < 0)
                goto throwClose;
            s->k++;
            s->state = AFS_STATE_CALL_NEXT;
            continue;

        case AFS_STATE_MAPPED:
            value = s->value;
            s->value = JS_UNDEFINED;
            done = JS_DefinePropertyValueInt64(context, s->array, s->k, value,
                                               JS_PROP_C_W_E | JS_PROP_THROW);
            if (done < 0)
                goto throwClose;
            s->k++;
            s->state = AFS_STATE_CALL_NEXT;
            continue;

        case AFS_STATE_KVALUE_CALL:
            if (s->k >= s->length) {
                if (context->SetProperty(s->array, JS_ATOM_length,
                                   context->NewInt64(s->length)) < 0)
                    goto throwClose;
                arrayFromAsyncResolve(context, s, s->array);
                return;
            }
            value = JS_GetPropertyInt64(context, s->arrayLike, s->k);
            if (JS_IsException(value))
                goto throwPlain;
            done = arrayFromAsyncAwait(context, object, value,
                                          AFS_STATE_KVALUE);
            context->FreeValue(value);
            if (done < 0)
                goto throwPlain;
            return;

        case AFS_STATE_KVALUE:
            value = s->value;
            s->value = JS_UNDEFINED;
            if (s->mapping) {
                arguments[0] = value;
                arguments[1] = context->NewInt64(s->k);
                returnValue = context->Call(s->mapper, s->thisArgument, 2, (JSValueConst *)arguments);
                context->FreeValue(value);
                context->FreeValue(arguments[1]);
                if (JS_IsException(returnValue))
                    goto throwPlain;
                done = arrayFromAsyncAwait(context, object, returnValue,
                                              AFS_STATE_MAPPED_LIKE);
                context->FreeValue(returnValue);
                if (done < 0)
                    goto throwPlain;
                return;
            }
            done = JS_DefinePropertyValueInt64(context, s->array, s->k, value,
                                               JS_PROP_C_W_E | JS_PROP_THROW);
            if (done < 0)
                goto throwPlain;
            s->k++;
            s->state = AFS_STATE_KVALUE_CALL;
            continue;

        case AFS_STATE_MAPPED_LIKE:
            value = s->value;
            s->value = JS_UNDEFINED;
            done = JS_DefinePropertyValueInt64(context, s->array, s->k, value,
                                               JS_PROP_C_W_E | JS_PROP_THROW);
            if (done < 0)
                goto throwPlain;
            s->k++;
            s->state = AFS_STATE_KVALUE_CALL;
            continue;

        case AFS_STATE_CLOSE:
            /* the iterator was closed: reject with the original error */
            arrayFromAsyncReject(context, s, s->error);
            return;

        default:
            context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "invalid Array.fromAsync state");
            goto throwPlain;
        }

    throwClose:
        arrayFromAsyncThrow(context, object);
        return;
    throwPlain:
    rejectStart:
        arrayFromAsyncThrowPlain(context, s);
        return;
    }
}

static JSValue arrayFromAsyncHandler(JSContext *context,
                                        JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues,
                                        int magic, JSValue *functionData)
{
    JSArrayFromAsyncData *s =
(JSArrayFromAsyncData *)        JS_GetOpaque(functionData[0], JS_CLASS_ARRAY_FROM_ASYNC);

    if (!s)
        return JS_UNDEFINED;
    if (magic & 1) {
        /* the Await was rejected */
        if (s->state == AFS_STATE_CLOSE) {
            arrayFromAsyncReject(context, s, s->error);
        } else {
            arrayFromAsyncFail(context, functionData[0],
                                  argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED);
        }
    } else {
        context->FreeValue(s->value);
        s->value = context->DupValue(argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED);
        jsArrayFromAsyncResume(context, functionData[0], s);
    }
    return JS_UNDEFINED;
}

static JSValue jsArrayFromAsync(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSArrayFromAsyncData *s;
    JSValue promise, resolvingFunctions[2], object;

    promise = context->NewPromiseCapability(resolvingFunctions);
    if (JS_IsException(promise))
        return JS_EXCEPTION;
    object = context->NewObjectClass(JS_CLASS_ARRAY_FROM_ASYNC);
    if (JS_IsException(object))
        goto failCapability;
    s = (JSArrayFromAsyncData *)context->Mallocz(sizeof(*s));
    if (!s) {
        context->FreeValue(object);
        goto failCapability;
    }
    s->promise = context->DupValue(promise);
    s->resolvingFunctions[0] = resolvingFunctions[0];
    s->resolvingFunctions[1] = resolvingFunctions[1];
    s->items = context->DupValue(argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED);
    s->constructor = context->DupValue(thisValue);
    s->mapper = JS_UNDEFINED;
    s->thisArgument = JS_UNDEFINED;
    s->iterator = JS_UNDEFINED;
    s->nextMethod = JS_UNDEFINED;
    s->array = JS_UNDEFINED;
    s->arrayLike = JS_UNDEFINED;
    s->value = JS_UNDEFINED;
    s->error = JS_UNDEFINED;
    s->state = AFS_STATE_START;
    JS_SetOpaque(object, s);

    if (argumentCount > 1 && !JS_IsUndefined(argumentValues[1])) {
        if (!JS_IsFunction(context, argumentValues[1])) {
            context->ThrowTypeError("mapfn is not callable");
            arrayFromAsyncThrowPlain(context, s);
            context->FreeValue(object);
            return promise;
        }
        s->mapping = TRUE;
        s->mapper = context->DupValue(argumentValues[1]);
        s->thisArgument = context->DupValue(argumentCount > 2 ? argumentValues[2] : JS_UNDEFINED);
    }
    /* run synchronously until the first Await */
    jsArrayFromAsyncResume(context, object, s);
    context->FreeValue(object);
    return promise;

 failCapability:
    context->FreeValue(promise);
    context->FreeValue(resolvingFunctions[0]);
    context->FreeValue(resolvingFunctions[1]);
    return JS_EXCEPTION;
}

static JSValue jsArrayOf(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues)
{
    JSValue object, arguments[1];
    int i;

    if (JS_IsConstructor(context, thisValue)) {
        arguments[0] = context->NewInt32(argumentCount);
        object = context->CallConstructor(thisValue, 1, (JSValueConst *)arguments);
    } else {
        object = context->NewArray();
    }
    if (JS_IsException(object))
        return JS_EXCEPTION;
    for(i = 0; i < argumentCount; i++) {
        if (JS_CreateDataPropertyUint32(context, object, i, context->DupValue(argumentValues[i]),
                                        JS_PROP_THROW) < 0) {
            goto fail;
        }
    }
    if (context->SetProperty(object, JS_ATOM_length, context->NewUint32(argumentCount)) < 0) {
    fail:
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    return object;
}

static JSValue js_array_isArray(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    int returnValue;
    returnValue = context->IsArray(argumentValues[0]);
    if (returnValue < 0)
        return JS_EXCEPTION;
    else
        return context->NewBool(returnValue);
}

JSValue jsGetThis(JSContext *context,
                           JSValueConst thisValue)
{
    return context->DupValue(thisValue);
}

/* XXX: optimize */
static JSValue JS_ArraySpeciesGetCtor(JSContext *context, JSValueConst object)
{
    JSValue constructor, species;
    int result;
    JSContext *realm;

    result = context->IsArray(object);
    if (result < 0)
        return JS_EXCEPTION;
    if (!result)
        return JS_UNDEFINED;
    constructor = context->GetProperty(object, JS_ATOM_constructor);
    if (JS_IsException(constructor))
        return constructor;
    if (JS_IsConstructor(context, constructor)) {
        /* legacy web compatibility */
        realm = JS_GetFunctionRealm(context, constructor);
        if (!realm) {
            context->FreeValue(constructor);
            return JS_EXCEPTION;
        }
        if (realm != context &&
            jsSameValue(context, constructor, realm->arrayConstructor)) {
            context->FreeValue(constructor);
            constructor = JS_UNDEFINED;
        }
    }
    if (JS_IsObject(constructor)) {
        species = context->GetProperty(constructor, JS_ATOM_Symbol_species);
        context->FreeValue(constructor);
        if (JS_IsException(species))
            return species;
        constructor = species;
        if (JS_IsNull(constructor))
            constructor = JS_UNDEFINED;
    }
    if (!JS_IsUndefined(constructor) &&
        jsSameValue(context, constructor, context->arrayConstructor)) {
        context->FreeValue(constructor);
        constructor = JS_UNDEFINED;
    }
    return constructor;
}

static JSValue JS_ArrayCreateFromCtor(JSContext *context, JSValueConst constructor, int64_t length)
{
    JSValue lengthValue, returnValue;

    lengthValue = context->NewInt64(length);
    if (JS_IsUndefined(constructor)) {
        returnValue = jsArrayConstructor(context, JS_UNDEFINED, 1, (JSValueConst *)&lengthValue);
    } else {
        returnValue = context->CallConstructor(constructor, 1, (JSValueConst *)&lengthValue);
    }
    context->FreeValue(lengthValue);
    return returnValue;
}

/* len must be >= 0 */
static JSValue JS_ArraySpeciesCreate(JSContext *context, JSValueConst object, int64_t length)
{
    JSValue constructor, returnValue;

    constructor = JS_ArraySpeciesGetCtor(context, object);
    if (JS_IsException(constructor))
        return constructor;
    returnValue = JS_ArrayCreateFromCtor(context, constructor, length);
    context->FreeValue(constructor);
    return returnValue;
}

const JSCFunctionListEntry jsArrayFunctions[] = {
    JS_CFUNC_DEF("isArray", 1, js_array_isArray ),
    JS_CFUNC_DEF("from", 1, jsArrayFrom ),
    JS_CFUNC_DEF("fromAsync", 1, jsArrayFromAsync ),
    JS_CFUNC_DEF("of", 0, jsArrayOf ),
    JS_CGETSET_DEF("[Symbol.species]", jsGetThis, NULL ),
};

static int JS_isConcatSpreadable(JSContext *context, JSValueConst object)
{
    JSValue value;

    if (!JS_IsObject(object))
        return FALSE;
    value = context->GetProperty(object, JS_ATOM_Symbol_isConcatSpreadable);
    if (JS_IsException(value))
        return -1;
    if (!JS_IsUndefined(value))
        return JS_ToBoolFree(context, value);
    return context->IsArray(object);
}

JSValue jsArrayAt(JSContext *context, JSValueConst thisValue,
                           int argumentCount, JSValueConst *argumentValues)
{
    JSValue object, returnValue;
    int64_t length, index;
    JSValue *arrp;
    uint32_t count;

    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    if (JS_ToInt64Sat(context, &index, argumentValues[0]))
        goto exception;

    if (index < 0)
        index = length + index;
    if (index < 0 || index >= length) {
        returnValue = JS_UNDEFINED;
    } else if (jsGetFastArray(context, object, &arrp, &count) && index < count) {
        returnValue = context->DupValue(arrp[index]);
    } else {
        returnValue = JS_GetPropertyInt64(context, object, index);
    }
    context->FreeValue(object);
    return returnValue;
 exception:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue jsArrayWith(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    JSValue array, object, returnValue, *arrp, *pval;
    JSObject *p;
    int64_t i, length, index;
    uint32_t count32;

    returnValue = JS_EXCEPTION;
    array = JS_UNDEFINED;
    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    if (JS_ToInt64Sat(context, &index, argumentValues[0]))
        goto exception;

    if (index < 0)
        index = length + index;

    if (index < 0 || index >= length) {
        context->ThrowRangeError("invalid array index: %" PRId64, index);
        goto exception;
    }

    array = jsAllocateFastArray(context, length);
    if (JS_IsException(array))
        goto exception;

    p = JS_VALUE_GET_OBJ(array);
    i = 0;
    pval = p->u.array.u.values;
    if (jsGetFastArray(context, object, &arrp, &count32) && count32 == length) {
        for (; i < index; i++, pval++)
            *pval = context->DupValue(arrp[i]);
        *pval = context->DupValue(argumentValues[1]);
        for (i++, pval++; i < length; i++, pval++)
            *pval = context->DupValue(arrp[i]);
    } else {
        JSValue value;
        for (; i < index; i++, pval++) {
            value = JS_GetPropertyInt64(context, object, i);
            if (JS_IsException(value))
                goto exception;
            *pval = value;
        }
        *pval = context->DupValue(argumentValues[1]);
        for (i++, pval++; i < length; i++, pval++) {
            value = JS_GetPropertyInt64(context, object, i);
            if (JS_IsException(value))
                goto exception;
            *pval = value;
        }
    }

    returnValue = array;
    array = JS_UNDEFINED;

exception:
    context->FreeValue(array);
    context->FreeValue(object);
    return returnValue;
}

JSValue jsArrayConcat(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    JSValue object, array, value;
    JSValueConst e;
    int64_t length, k, n;
    int i, result;

    array = JS_UNDEFINED;
    object = context->ToObject(thisValue);
    if (JS_IsException(object))
        goto exception;

    array = JS_ArraySpeciesCreate(context, object, 0);
    if (JS_IsException(array))
        goto exception;
    n = 0;
    for (i = -1; i < argumentCount; i++) {
        if (i < 0)
            e = object;
        else
            e = argumentValues[i];

        result = JS_isConcatSpreadable(context, e);
        if (result < 0)
            goto exception;
        if (result) {
            if (jsGetLength64(context, &length, e))
                goto exception;
            if (n + length > MAX_SAFE_INTEGER) {
                context->ThrowTypeError("Array loo long");
                goto exception;
            }
            for (k = 0; k < length; k++, n++) {
                result = JS_TryGetPropertyInt64(context, e, k, &value);
                if (result < 0)
                    goto exception;
                if (result) {
                    if (JS_DefinePropertyValueInt64(context, array, n, value,
                                                    JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                        goto exception;
                }
            }
        } else {
            if (n >= MAX_SAFE_INTEGER) {
                context->ThrowTypeError("Array loo long");
                goto exception;
            }
            if (JS_DefinePropertyValueInt64(context, array, n, context->DupValue(e),
                                            JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                goto exception;
            n++;
        }
    }
    if (context->SetProperty(array, JS_ATOM_length, context->NewInt64(n)) < 0)
        goto exception;

    context->FreeValue(object);
    return array;

exception:
    context->FreeValue(array);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue jsArrayEvery(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues, int special)
{
    JSValue object, value, indexValue, result, returnValue;
    JSValueConst arguments[3];
    JSValueConst func, thisArgument;
    int64_t length, k, n;
    int present;

    returnValue = JS_UNDEFINED;
    value = JS_UNDEFINED;
    if (special & special_TA) {
        object = context->DupValue(thisValue);
        length = jsTypedArrayGetLengthUnsafe(context, object);
        if (length < 0)
            goto exception;
    } else {
        object = context->ToObject(thisValue);
        if (jsGetLength64(context, &length, object))
            goto exception;
    }
    func = argumentValues[0];
    thisArgument = JS_UNDEFINED;
    if (argumentCount > 1)
        thisArgument = argumentValues[1];

    if (checkFunction(context, func))
        goto exception;

    switch (special) {
    case specialEvery:
    case specialEvery | special_TA:
        returnValue = JS_TRUE;
        break;
    case specialSome:
    case specialSome | special_TA:
        returnValue = JS_FALSE;
        break;
    case specialMap:
        returnValue = JS_ArraySpeciesCreate(context, object, length);
        if (JS_IsException(returnValue))
            goto exception;
        break;
    case specialFilter:
        returnValue = JS_ArraySpeciesCreate(context, object, 0);
        if (JS_IsException(returnValue))
            goto exception;
        break;
    case specialMap | special_TA:
        arguments[0] = object;
        arguments[1] = context->NewInt32(length);
        returnValue = js_typed_array___speciesCreate(context, JS_UNDEFINED, 2, arguments, TRUE);
        if (JS_IsException(returnValue))
            goto exception;
        break;
    case specialFilter | special_TA:
        returnValue = context->NewArray();
        if (JS_IsException(returnValue))
            goto exception;
        break;
    }
    n = 0;

    for(k = 0; k < length; k++) {
        if (jsPollInterrupts(context))
            goto exception;
        if (special & special_TA) {
            value = JS_GetPropertyInt64(context, object, k);
            if (JS_IsException(value))
                goto exception;
            present = TRUE;
        } else {
            present = JS_TryGetPropertyInt64(context, object, k, &value);
            if (present < 0)
                goto exception;
        }
        if (present) {
            indexValue = context->NewInt64(k);
            if (JS_IsException(indexValue))
                goto exception;
            arguments[0] = value;
            arguments[1] = indexValue;
            arguments[2] = object;
            result = context->Call(func, thisArgument, 3, arguments);
            context->FreeValue(indexValue);
            if (JS_IsException(result))
                goto exception;
            switch (special) {
            case specialEvery:
            case specialEvery | special_TA:
                if (!JS_ToBoolFree(context, result)) {
                    returnValue = JS_FALSE;
                    goto done;
                }
                break;
            case specialSome:
            case specialSome | special_TA:
                if (JS_ToBoolFree(context, result)) {
                    returnValue = JS_TRUE;
                    goto done;
                }
                break;
            case specialMap:
                if (JS_DefinePropertyValueInt64(context, returnValue, k, result,
                                                JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                    goto exception;
                break;
            case specialMap | special_TA:
                if (JS_SetPropertyValue(context, returnValue, context->NewInt32(k), result, JS_PROP_THROW) < 0)
                    goto exception;
                break;
            case specialFilter:
            case specialFilter | special_TA:
                if (JS_ToBoolFree(context, result)) {
                    if (JS_DefinePropertyValueInt64(context, returnValue, n++, context->DupValue(value),
                                                    JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                        goto exception;
                }
                break;
            default:
                context->FreeValue(result);
                break;
            }
            context->FreeValue(value);
            value = JS_UNDEFINED;
        }
    }
done:
    if (special == (specialFilter | special_TA)) {
        JSValue array;
        arguments[0] = object;
        arguments[1] = context->NewInt32(n);
        array = js_typed_array___speciesCreate(context, JS_UNDEFINED, 2, arguments, TRUE);
        if (JS_IsException(array))
            goto exception;
        arguments[0] = returnValue;
        result = context->Invoke(array, JS_ATOM_set, 1, arguments);
        if (checkExceptionFree(context, result)) {
            context->FreeValue(array);
            goto exception;
        }
        context->FreeValue(returnValue);
        returnValue = array;
    }
    context->FreeValue(value);
    context->FreeValue(object);
    return returnValue;

exception:
    context->FreeValue(returnValue);
    context->FreeValue(value);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue jsArrayReduce(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues, int special)
{
    JSValue object, value, indexValue, acc, acc1;
    JSValueConst arguments[4];
    JSValueConst func;
    int64_t length, k, k1;
    int present;

    acc = JS_UNDEFINED;
    value = JS_UNDEFINED;
    if (special & special_TA) {
        object = context->DupValue(thisValue);
        length = jsTypedArrayGetLengthUnsafe(context, object);
        if (length < 0)
            goto exception;
    } else {
        object = context->ToObject(thisValue);
        if (jsGetLength64(context, &length, object))
            goto exception;
    }
    func = argumentValues[0];

    if (checkFunction(context, func))
        goto exception;

    k = 0;
    if (argumentCount > 1) {
        acc = context->DupValue(argumentValues[1]);
    } else {
        for(;;) {
            if (jsPollInterrupts(context))
                goto exception;
            if (k >= length) {
                context->ThrowTypeError("empty array");
                goto exception;
            }
            k1 = (special & special_reduceRight) ? length - k - 1 : k;
            k++;
            if (special & special_TA) {
                acc = JS_GetPropertyInt64(context, object, k1);
                if (JS_IsException(acc))
                    goto exception;
                break;
            } else {
                present = JS_TryGetPropertyInt64(context, object, k1, &acc);
                if (present < 0)
                    goto exception;
                if (present)
                    break;
            }
        }
    }
    for (; k < length; k++) {
        if (jsPollInterrupts(context))
            goto exception;
        k1 = (special & special_reduceRight) ? length - k - 1 : k;
        if (special & special_TA) {
            value = JS_GetPropertyInt64(context, object, k1);
            if (JS_IsException(value))
                goto exception;
            present = TRUE;
        } else {
            present = JS_TryGetPropertyInt64(context, object, k1, &value);
            if (present < 0)
                goto exception;
        }
        if (present) {
            indexValue = context->NewInt64(k1);
            if (JS_IsException(indexValue))
                goto exception;
            arguments[0] = acc;
            arguments[1] = value;
            arguments[2] = indexValue;
            arguments[3] = object;
            acc1 = context->Call(func, JS_UNDEFINED, 4, arguments);
            context->FreeValue(indexValue);
            context->FreeValue(value);
            value = JS_UNDEFINED;
            if (JS_IsException(acc1))
                goto exception;
            context->FreeValue(acc);
            acc = acc1;
        }
    }
    context->FreeValue(object);
    return acc;

exception:
    context->FreeValue(acc);
    context->FreeValue(value);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue jsArrayFill(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    int64_t length, start, end;

    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    start = 0;
    if (argumentCount > 1 && !JS_IsUndefined(argumentValues[1])) {
        if (JS_ToInt64Clamp(context, &start, argumentValues[1], 0, length, length))
            goto exception;
    }

    end = length;
    if (argumentCount > 2 && !JS_IsUndefined(argumentValues[2])) {
        if (JS_ToInt64Clamp(context, &end, argumentValues[2], 0, length, length))
            goto exception;
    }

    /* XXX: should special case fast arrays */
    while (start < end) {
        if (context->SetPropertyInt64(object, start,
                                context->DupValue(argumentValues[0])) < 0)
            goto exception;
        start++;
    }
    return object;

 exception:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue jsArrayIncludes(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSValue object, value;
    int64_t length, n;
    JSValue *arrp;
    uint32_t count;
    int result;

    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    result = FALSE;
    if (length > 0) {
        n = 0;
        if (argumentCount > 1) {
            if (JS_ToInt64Clamp(context, &n, argumentValues[1], 0, length, length))
                goto exception;
        }
        if (jsGetFastArray(context, object, &arrp, &count)) {
            if (count > length)
                count = length;
            for (; n < count; n++) {
                if (jsStrictEq2(context, argumentValues[0], arrp[n],
                                  JSStrictEqModeEnum::JS_EQ_SAME_VALUE_ZERO)) {
                    result = TRUE;
                    goto done;
                }
            }
        }
        for (; n < length; n++) {
            if (jsPollInterrupts(context))
                goto exception;
            value = JS_GetPropertyInt64(context, object, n);
            if (JS_IsException(value))
                goto exception;
            if (jsStrictEq2(context, argumentValues[0], value,
                              JSStrictEqModeEnum::JS_EQ_SAME_VALUE_ZERO)) {
                context->FreeValue(value);
                result = TRUE;
                break;
            }
            context->FreeValue(value);
        }
    }
 done:
    context->FreeValue(object);
    return context->NewBool(result);

 exception:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue js_array_indexOf(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSValue object, value;
    int64_t length, n, result;
    JSValue *arrp;
    uint32_t count;

    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    result = -1;
    if (length > 0) {
        n = 0;
        if (argumentCount > 1) {
            if (JS_ToInt64Clamp(context, &n, argumentValues[1], 0, length, length))
                goto exception;
        }
        if (jsGetFastArray(context, object, &arrp, &count)) {
            if (count > length)
                count = length;
            for (; n < count; n++) {
                if (jsStrictEq2(context, argumentValues[0], arrp[n], JSStrictEqModeEnum::JS_EQ_STRICT)) {
                    result = n;
                    goto done;
                }
            }
        }
        for (; n < length; n++) {
            if (jsPollInterrupts(context))
                goto exception;
            int present = JS_TryGetPropertyInt64(context, object, n, &value);
            if (present < 0)
                goto exception;
            if (present) {
                if (jsStrictEq2(context, argumentValues[0], value, JSStrictEqModeEnum::JS_EQ_STRICT)) {
                    context->FreeValue(value);
                    result = n;
                    break;
                }
                context->FreeValue(value);
            }
        }
    }
 done:
    context->FreeValue(object);
    return context->NewInt64(result);

 exception:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue js_array_lastIndexOf(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    JSValue object, value;
    int64_t length, n, result;
    int present;

    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    result = -1;
    if (length > 0) {
        n = length - 1;
        if (argumentCount > 1) {
            if (JS_ToInt64Clamp(context, &n, argumentValues[1], -1, length - 1, length))
                goto exception;
        }
        /* XXX: should special case fast arrays */
        for (; n >= 0; n--) {
            if (jsPollInterrupts(context))
                goto exception;
            present = JS_TryGetPropertyInt64(context, object, n, &value);
            if (present < 0)
                goto exception;
            if (present) {
                if (jsStrictEq2(context, argumentValues[0], value, JSStrictEqModeEnum::JS_EQ_STRICT)) {
                    context->FreeValue(value);
                    result = n;
                    break;
                }
                context->FreeValue(value);
            }
        }
    }
    context->FreeValue(object);
    return context->NewInt64(result);

 exception:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue jsArrayFind(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues, int mode)
{
    JSValueConst func, thisArgument;
    JSValueConst arguments[3];
    JSValue object, value, indexValue, result;
    int64_t length, k, end;
    int dir;

    indexValue = JS_UNDEFINED;
    value = JS_UNDEFINED;
    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    func = argumentValues[0];
    if (checkFunction(context, func))
        goto exception;

    thisArgument = JS_UNDEFINED;
    if (argumentCount > 1)
        thisArgument = argumentValues[1];

    k = 0;
    dir = 1;
    end = length;
    if (mode == ArrayFindLast || mode == ArrayFindLastIndex) {
        k = length - 1;
        dir = -1;
        end = -1;
    }

    // TODO(bnoordhuis) add fast path for fast arrays
    for(; k != end; k += dir) {
        if (jsPollInterrupts(context))
            goto exception;
        indexValue = context->NewInt64(k);
        if (JS_IsException(indexValue))
            goto exception;
        value = JS_GetPropertyValue(context, object, indexValue);
        if (JS_IsException(value))
            goto exception;
        arguments[0] = value;
        arguments[1] = indexValue;
        arguments[2] = thisValue;
        result = context->Call(func, thisArgument, 3, arguments);
        if (JS_IsException(result))
            goto exception;
        if (JS_ToBoolFree(context, result)) {
            if (mode == ArrayFindIndex || mode == ArrayFindLastIndex) {
                context->FreeValue(value);
                context->FreeValue(object);
                return indexValue;
            } else {
                context->FreeValue(indexValue);
                context->FreeValue(object);
                return value;
            }
        }
        context->FreeValue(value);
        context->FreeValue(indexValue);
    }
    context->FreeValue(object);
    if (mode == ArrayFindIndex || mode == ArrayFindLastIndex)
        return context->NewInt32(-1);
    else
        return JS_UNDEFINED;

exception:
    context->FreeValue(indexValue);
    context->FreeValue(value);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue js_array_toString(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSValue object, method, returnValue;

    object = context->ToObject(thisValue);
    if (JS_IsException(object))
        return JS_EXCEPTION;
    method = context->GetProperty(object, JS_ATOM_join);
    if (JS_IsException(method)) {
        returnValue = JS_EXCEPTION;
    } else
    if (!JS_IsFunction(context, method)) {
        /* Use intrinsic Object.prototype.toString */
        context->FreeValue(method);
        returnValue = js_object_toString(context, object, 0, NULL);
    } else {
        returnValue = JS_CallFree(context, method, object, 0, NULL);
    }
    context->FreeValue(object);
    return returnValue;
}

JSValue jsArrayJoin(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues, int toLocaleString)
{
    JSValue object, sep = JS_UNDEFINED, el;
    StringBuffer bS, *b = &bS;
    JSString *p = NULL;
    int64_t i, n;
    int c;

    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &n, object))
        goto exception;

    c = ',';    /* default separator */
    if (!toLocaleString && argumentCount > 0 && !JS_IsUndefined(argumentValues[0])) {
        sep = context->ToString(argumentValues[0]);
        if (JS_IsException(sep))
            goto exception;
        p = JS_VALUE_GET_STRING(sep);
        if (p->length == 1 && !p->isWideChar)
            c = p->u.str8[0];
        else
            c = -1;
    }
    stringBufferInitialize(context, b, 0);

    for(i = 0; i < n; i++) {
        if (i > 0) {
            if (c >= 0) {
                stringBufferPutc8(b, c);
            } else {
                stringBufferConcat(b, p, 0, p->length);
            }
        }
        el = context->GetPropertyUint32(object, i);
        if (JS_IsException(el))
            goto fail;
        if (!JS_IsNull(el) && !JS_IsUndefined(el)) {
            if (toLocaleString) {
                el = JS_ToLocaleStringFree(context, el, argumentCount, argumentValues);
            }
            if (stringBufferConcatValueFree(b, el))
                goto fail;
        }
    }
    context->FreeValue(sep);
    context->FreeValue(object);
    return stringBufferEnd(b);

fail:
    stringBufferFree(b);
    context->FreeValue(sep);
exception:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue jsArrayPop(JSContext *context, JSValueConst thisValue,
                            int argumentCount, JSValueConst *argumentValues, int shift)
{
    JSValue object, result = JS_UNDEFINED;
    int64_t length, newLen;
    JSValue *arrp;
    uint32_t count32;

    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;
    newLen = 0;
    if (length > 0) {
        newLen = length - 1;
        /* Special case fast arrays */
        if (jsGetFastArray(context, object, &arrp, &count32) && count32 == length) {
            JSObject *p = JS_VALUE_GET_OBJ(object);
            if (shift) {
                result = arrp[0];
                memmove(arrp, arrp + 1, (count32 - 1) * sizeof(*arrp));
                p->u.array.count--;
            } else {
                result = arrp[count32 - 1];
                p->u.array.count--;
            }
        } else {
            if (shift) {
                result = JS_GetPropertyInt64(context, object, 0);
                if (JS_IsException(result))
                    goto exception;
                if (JS_CopySubArray(context, object, 0, 1, length - 1, +1))
                    goto exception;
            } else {
                result = JS_GetPropertyInt64(context, object, newLen);
                if (JS_IsException(result))
                    goto exception;
            }
            if (JS_DeletePropertyInt64(context, object, newLen, JS_PROP_THROW) < 0)
                goto exception;
        }
    }
    if (context->SetProperty(object, JS_ATOM_length, context->NewInt64(newLen)) < 0)
        goto exception;

    context->FreeValue(object);
    return result;

 exception:
    context->FreeValue(result);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue jsArrayPush(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues, int unshift)
{
    JSValue object;
    int i;
    int64_t length, from, newLen;

    if (likely(thisValue.tag() == JS_TAG_OBJECT && !unshift)) {
        JSObject *p = JS_VALUE_GET_OBJ(thisValue);
        if (likely(p->class_id == JS_CLASS_ARRAY && p->fastArray &&
                   canExtendFastArray(p) &&
                   p->property[0].u.value.tag() == JS_TAG_INT &&
                   p->property[0].u.value.as_int() == p->u.array.count &&
                   (getShapeProperty(p->shape)->flags & JS_PROP_WRITABLE) != 0)) {
            /* fast case */
            uint32_t new_len;
            new_len = p->u.array.count + argumentCount;
            if (likely(new_len <= INT32_MAX)) {
                if (unlikely(new_len > p->u.array.u1.size)) {
                    if (expandFastArray(context, p, new_len))
                        return JS_EXCEPTION;
                }
                for(i = 0; i < argumentCount; i++)
                    p->u.array.u.values[p->u.array.count + i] = context->DupValue(argumentValues[i]);
                p->property[0].u.value = context->NewInt32(new_len);
                p->u.array.count = new_len;
                return context->NewInt32(new_len);
            }
        }
    }
    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;
    newLen = length + argumentCount;
    if (newLen > MAX_SAFE_INTEGER) {
        context->ThrowTypeError("Array loo long");
        goto exception;
    }
    from = length;
    if (unshift && argumentCount > 0) {
        if (JS_CopySubArray(context, object, argumentCount, 0, length, -1))
            goto exception;
        from = 0;
    }
    for(i = 0; i < argumentCount; i++) {
        if (context->SetPropertyInt64(object, from + i,
                                context->DupValue(argumentValues[i])) < 0)
            goto exception;
    }
    if (context->SetProperty(object, JS_ATOM_length, context->NewInt64(newLen)) < 0)
        goto exception;

    context->FreeValue(object);
    return context->NewInt64(newLen);

 exception:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue jsArrayReverse(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSValue object, lval, hval;
    JSValue *arrp;
    int64_t length, l, h;
    int lPresent, hPresent;
    uint32_t count32;

    lval = JS_UNDEFINED;
    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    /* Special case fast arrays */
    if (jsGetFastArray(context, object, &arrp, &count32) && count32 == length) {
        uint32_t ll, hh;

        if (count32 > 1) {
            for (ll = 0, hh = count32 - 1; ll < hh; ll++, hh--) {
                lval = arrp[ll];
                arrp[ll] = arrp[hh];
                arrp[hh] = lval;
            }
        }
        return object;
    }

    for (l = 0, h = length - 1; l < h; l++, h--) {
        lPresent = JS_TryGetPropertyInt64(context, object, l, &lval);
        if (lPresent < 0)
            goto exception;
        hPresent = JS_TryGetPropertyInt64(context, object, h, &hval);
        if (hPresent < 0)
            goto exception;
        if (hPresent) {
            if (context->SetPropertyInt64(object, l, hval) < 0)
                goto exception;

            if (lPresent) {
                if (context->SetPropertyInt64(object, h, lval) < 0) {
                    lval = JS_UNDEFINED;
                    goto exception;
                }
                lval = JS_UNDEFINED;
            } else {
                if (JS_DeletePropertyInt64(context, object, h, JS_PROP_THROW) < 0)
                    goto exception;
            }
        } else {
            if (lPresent) {
                if (JS_DeletePropertyInt64(context, object, l, JS_PROP_THROW) < 0)
                    goto exception;
                if (context->SetPropertyInt64(object, h, lval) < 0) {
                    lval = JS_UNDEFINED;
                    goto exception;
                }
                lval = JS_UNDEFINED;
            }
        }
    }
    return object;

 exception:
    context->FreeValue(lval);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

// Note: a.toReversed() is a.slice().reverse() with the twist that a.slice()
// leaves holes in sparse arrays intact whereas a.toReversed() replaces them
// with undefined, thus in effect creating a dense array.
// Does not use Array[@@species], always returns a base Array.
JSValue js_array_toReversed(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSValue array, object, returnValue, *arrp, *pval;
    JSObject *p;
    int64_t i, length;
    uint32_t count32;

    returnValue = JS_EXCEPTION;
    array = JS_UNDEFINED;
    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    array = jsAllocateFastArray(context, length);
    if (JS_IsException(array))
        goto exception;

    if (length > 0) {
        p = JS_VALUE_GET_OBJ(array);

        i = length - 1;
        pval = p->u.array.u.values;
        if (jsGetFastArray(context, object, &arrp, &count32) && count32 == length) {
            for (; i >= 0; i--, pval++)
                *pval = context->DupValue(arrp[i]);
        } else {
            // Query order is observable; test262 expects descending order.
            for (; i >= 0; i--, pval++) {
                JSValue value;
                value = JS_GetPropertyInt64(context, object, i);
                if (JS_IsException(value))
                    goto exception;
                *pval = value;
            }
        }
    }

    returnValue = array;
    array = JS_UNDEFINED;

exception:
    context->FreeValue(array);
    context->FreeValue(object);
    return returnValue;
}

JSValue jsArraySlice(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    JSValue object, array, value, constructor;
    int64_t length, start, k, final, n, count;
    int kPresent;
    JSValue *arrp;
    uint32_t count32;

    array = JS_UNDEFINED;
    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    if (JS_ToInt64Clamp(context, &start, argumentValues[0], 0, length, length))
        goto exception;

    final = length;
    if (!JS_IsUndefined(argumentValues[1])) {
        if (JS_ToInt64Clamp(context, &final, argumentValues[1], 0, length, length))
            goto exception;
    }
    count = maximumInt64(final - start, 0);

    constructor = JS_ArraySpeciesGetCtor(context, object);
    if (JS_IsException(constructor))
        goto exception;

    final = start + count;
    if (JS_IsUndefined(constructor) &&
        jsGetFastArray(context, object, &arrp, &count32) &&
        final <= count32) {
        /* fast case */
        array = jsCreateArray(context, count, (JSValueConst *)arrp + start);
    } else {
        array = JS_ArrayCreateFromCtor(context, constructor, count);
        context->FreeValue(constructor);
        if (JS_IsException(array))
            goto exception;

        n = 0;
        for (k = start; k < final; k++, n++) {
            kPresent = JS_TryGetPropertyInt64(context, object, k, &value);
            if (kPresent < 0)
                goto exception;
            if (kPresent) {
                if (JS_CreateDataPropertyUint32(context, array, n, value, JS_PROP_THROW) < 0)
                    goto exception;
            }
        }
        if (context->SetProperty(array, JS_ATOM_length, context->NewInt64(n)) < 0)
            goto exception;
    }
    context->FreeValue(object);
    return array;

 exception:
    context->FreeValue(object);
    context->FreeValue(array);
    return JS_EXCEPTION;
}

JSValue jsArraySplice(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues)
{
    JSValue object, array, value, constructor;
    int64_t length, start, k, final, n, delCount, new_len;
    int kPresent;
    uint32_t i, itemCount;
    JSObject *p;
    
    array = JS_UNDEFINED;
    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    if (JS_ToInt64Clamp(context, &start, argumentValues[0], 0, length, length))
        goto exception;

    if (argumentCount == 0) {
        itemCount = 0;
        delCount = 0;
    } else if (argumentCount == 1) {
        itemCount = 0;
        delCount = length - start;
    } else {
        itemCount = argumentCount - 2;
        if (JS_ToInt64Clamp(context, &delCount, argumentValues[1], 0, length - start, 0))
            goto exception;
    }
    if (length + itemCount - delCount > MAX_SAFE_INTEGER) {
        context->ThrowTypeError("Array loo long");
        goto exception;
    }
    final = start + delCount;
    /* warning: 'len' may be different from the actual array length
       because it may have been modified */
    new_len = length + itemCount - delCount;
    
    constructor = JS_ArraySpeciesGetCtor(context, object);
    if (JS_IsException(constructor))
        goto exception;

    p = (JSObject *)object.asPointer();
    if (JS_IsUndefined(constructor) &&
        p->class_id == JS_CLASS_ARRAY &&
        p->fastArray &&
        final <= p->u.array.count && 
        (getShapeProperty(p->shape)->flags & JS_PROP_WRITABLE) && /* writable array length */
        canExtendFastArray(p)) {
        uint32_t count32 = p->u.array.count;
        JSValue *arrp = p->u.array.u.values;

        /* fast case */
        array = jsCreateArray(context, delCount, (JSValueConst *)arrp + start);
        if (JS_IsException(array))
            goto exception;
        
        if (itemCount != delCount) {
            /* resize */
            uint32_t newCount32;
            newCount32 = count32 + itemCount - delCount;
            if (delCount > itemCount) {
                for(i = 0; i < delCount - itemCount; i++)
                    context->FreeValue(arrp[start + itemCount + i]);
                memmove(arrp + start + itemCount, arrp + final,
                        (count32 - final) * sizeof(arrp[0]));
            } else {
                if (unlikely(newCount32 > p->u.array.u1.size)) {
                    if (expandFastArray(context, p, newCount32))
                        goto exception;
                    arrp = p->u.array.u.values;
                }
                memmove(arrp + start + itemCount, arrp + final,
                        (count32 - final) * sizeof(arrp[0]));
                for(i = 0; i < itemCount - delCount; i++)
                    arrp[start + delCount + i] = JS_UNDEFINED;
            }
            p->u.array.count = newCount32;
        }
        for(i = 0; i < itemCount; i++)
            set_value(context, &arrp[start + i], context->DupValue(argumentValues[i + 2]));
    } else {
        array = JS_ArrayCreateFromCtor(context, constructor, delCount);
        context->FreeValue(constructor);
        if (JS_IsException(array))
            goto exception;
        
        n = 0;
        for (k = start; k < final; k++, n++) {
            kPresent = JS_TryGetPropertyInt64(context, object, k, &value);
            if (kPresent < 0)
                goto exception;
            if (kPresent) {
                if (JS_CreateDataPropertyUint32(context, array, n, value, JS_PROP_THROW) < 0)
                    goto exception;
            }
        }
        if (context->SetProperty(array, JS_ATOM_length, context->NewInt64(n)) < 0)
            goto exception;
        
        if (itemCount != delCount) {
            if (JS_CopySubArray(context, object, start + itemCount,
                                start + delCount, length - (start + delCount),
                                itemCount <= delCount ? +1 : -1) < 0)
                goto exception;

            for (k = length; k-- > new_len; ) {
                if (JS_DeletePropertyInt64(context, object, k, JS_PROP_THROW) < 0)
                    goto exception;
            }
        }
        for (i = 0; i < itemCount; i++) {
            if (context->SetPropertyInt64(object, start + i, context->DupValue(argumentValues[i + 2])) < 0)
                goto exception;
        }
    }
    if (context->SetProperty(object, JS_ATOM_length, context->NewInt64(new_len)) < 0)
        goto exception;
    context->FreeValue(object);
    return array;

 exception:
    context->FreeValue(object);
    context->FreeValue(array);
    return JS_EXCEPTION;
}

JSValue js_array_toSpliced(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    JSValue array, object, returnValue, *arrp, *pval, *last;
    JSObject *p;
    int64_t i, j, length, newlen, start, add, del;
    uint32_t count32;

    pval = NULL;
    last = NULL;
    returnValue = JS_EXCEPTION;
    array = JS_UNDEFINED;

    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    start = 0;
    if (argumentCount > 0)
        if (JS_ToInt64Clamp(context, &start, argumentValues[0], 0, length, length))
            goto exception;

    del = 0;
    if (argumentCount > 0)
        del = length - start;
    if (argumentCount > 1)
        if (JS_ToInt64Clamp(context, &del, argumentValues[1], 0, del, 0))
            goto exception;

    add = 0;
    if (argumentCount > 2)
        add = argumentCount - 2;

    newlen = length + add - del;
    if (newlen > MAX_SAFE_INTEGER) {
        context->ThrowTypeError("invalid array length");
        goto exception;
    }

    array = jsAllocateFastArray(context, newlen);
    if (JS_IsException(array))
        goto exception;

    if (newlen <= 0)
        goto done;

    p = JS_VALUE_GET_OBJ(array);
    pval = &p->u.array.u.values[0];
    last = &p->u.array.u.values[newlen];

    if (jsGetFastArray(context, object, &arrp, &count32) && count32 == length) {
        for (i = 0; i < start; i++, pval++)
            *pval = context->DupValue(arrp[i]);
        for (j = 0; j < add; j++, pval++)
            *pval = context->DupValue(argumentValues[2 + j]);
        for (i += del; i < length; i++, pval++)
            *pval = context->DupValue(arrp[i]);
    } else {
        JSValue value;
        for (i = 0; i < start; i++, pval++) {
            value = JS_GetPropertyInt64(context, object, i);
            if (JS_IsException(value))
                goto exception;
            *pval = value;
        }
        for (j = 0; j < add; j++, pval++)
            *pval = context->DupValue(argumentValues[2 + j]);
        for (i += del; i < length; i++, pval++) {
            value = JS_GetPropertyInt64(context, object, i);
            if (JS_IsException(value))
                goto exception;
            *pval = value;
        }
    }

    assert(pval == last);

done:
    returnValue = array;
    array = JS_UNDEFINED;

exception:
    context->FreeValue(array);
    context->FreeValue(object);
    return returnValue;
}

JSValue js_array_copyWithin(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    int64_t length, from, to, final, count;

    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    if (JS_ToInt64Clamp(context, &to, argumentValues[0], 0, length, length))
        goto exception;

    if (JS_ToInt64Clamp(context, &from, argumentValues[1], 0, length, length))
        goto exception;

    final = length;
    if (argumentCount > 2 && !JS_IsUndefined(argumentValues[2])) {
        if (JS_ToInt64Clamp(context, &final, argumentValues[2], 0, length, length))
            goto exception;
    }

    count = minimumInt64(final - from, length - to);

    if (JS_CopySubArray(context, object, to, from, count,
                        (from < to && to < from + count) ? -1 : +1))
        goto exception;

    return object;

 exception:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static int64_t JS_FlattenIntoArray(JSContext *context, JSValueConst target,
                                   JSValueConst source, int64_t sourceLen,
                                   int64_t targetIndex, int depth,
                                   JSValueConst mapperFunction,
                                   JSValueConst thisArg)
{
    JSValue element;
    int64_t sourceIndex, elementLen;
    int present, is_array;

    if (context->runtime->CheckStackOverflow(0)) {
        context->ThrowStackOverflow();
        return -1;
    }

    for (sourceIndex = 0; sourceIndex < sourceLen; sourceIndex++) {
        present = JS_TryGetPropertyInt64(context, source, sourceIndex, &element);
        if (present < 0)
            return -1;
        if (!present)
            continue;
        if (!JS_IsUndefined(mapperFunction)) {
            JSValueConst arguments[3] = { element, context->NewInt64(sourceIndex), source };
            element = context->Call(mapperFunction, thisArg, 3, arguments);
            context->FreeValue((JSValue)arguments[0]);
            context->FreeValue((JSValue)arguments[1]);
            if (JS_IsException(element))
                return -1;
        }
        if (depth > 0) {
            is_array = context->IsArray(element);
            if (is_array < 0)
                goto fail;
            if (is_array) {
                if (jsGetLength64(context, &elementLen, element) < 0)
                    goto fail;
                targetIndex = JS_FlattenIntoArray(context, target, element,
                                                  elementLen, targetIndex,
                                                  depth - 1,
                                                  JS_UNDEFINED, JS_UNDEFINED);
                if (targetIndex < 0)
                    goto fail;
                context->FreeValue(element);
                continue;
            }
        }
        if (targetIndex >= MAX_SAFE_INTEGER) {
            context->ThrowTypeError("Array too long");
            goto fail;
        }
        if (JS_DefinePropertyValueInt64(context, target, targetIndex, element,
                                        JS_PROP_C_W_E | JS_PROP_THROW) < 0)
            return -1;
        targetIndex++;
    }
    return targetIndex;

fail:
    context->FreeValue(element);
    return -1;
}

JSValue jsArrayFlatten(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues, int map)
{
    JSValue object, array;
    JSValueConst mapperFunction, thisArg;
    int64_t sourceLen;
    int depthNum;

    array = JS_UNDEFINED;
    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &sourceLen, object))
        goto exception;

    depthNum = 1;
    mapperFunction = JS_UNDEFINED;
    thisArg = JS_UNDEFINED;
    if (map) {
        mapperFunction = argumentValues[0];
        if (argumentCount > 1) {
            thisArg = argumentValues[1];
        }
        if (checkFunction(context, mapperFunction))
            goto exception;
    } else {
        if (argumentCount > 0 && !JS_IsUndefined(argumentValues[0])) {
            if (context->ToInt32Sat(&depthNum, argumentValues[0]) < 0)
                goto exception;
        }
    }
    array = JS_ArraySpeciesCreate(context, object, 0);
    if (JS_IsException(array))
        goto exception;
    if (JS_FlattenIntoArray(context, array, object, sourceLen, 0, depthNum,
                            mapperFunction, thisArg) < 0)
        goto exception;
    context->FreeValue(object);
    return array;

exception:
    context->FreeValue(object);
    context->FreeValue(array);
    return JS_EXCEPTION;
}

/* Array sort */

typedef struct ValueSlot {
    JSValue value;
    JSString *str;
    int64_t position;
} ValueSlot;

struct arraySortContext {
    JSContext *context;
    int exception;
    int hasMethod;
    JSValueConst method;
};

static int jsArrayCompareGeneric(const void *a, const void *b, void *opaque) {
    struct arraySortContext *psc = (struct arraySortContext *)opaque;
    JSContext *context = psc->context;
    JSValueConst argumentValues[2];
    JSValue result;
    ValueSlot *ap = (ValueSlot *)(void *)a;
    ValueSlot *bp = (ValueSlot *)(void *)b;
    int cmp;

    if (psc->exception)
        return 0;

    if (psc->hasMethod) {
        argumentValues[0] = ap->value;
        argumentValues[1] = bp->value;
        result = context->Call(psc->method, JS_UNDEFINED, 2, argumentValues);
        if (JS_IsException(result))
            goto exception;
        if (result.tag() == JS_TAG_INT) {
            int value = result.as_int();
            cmp = (value > 0) - (value < 0);
        } else {
            double value;
            if (JS_ToFloat64Free(context, &value, result) < 0)
                goto exception;
            cmp = (value > 0) - (value < 0);
        }
    } else {
        /* Not supposed to bypass ToString even for identical objects as
         * tested in test262/test/built-ins/Array/prototype/sort/bug_596_1.js
         */
        if (!ap->str) {
            JSValue str = context->ToString(ap->value);
            if (JS_IsException(str))
                goto exception;
            ap->str = JS_VALUE_GET_STRING(str);
        }
        if (!bp->str) {
            JSValue str = context->ToString(bp->value);
            if (JS_IsException(str))
                goto exception;
            bp->str = JS_VALUE_GET_STRING(str);
        }
        cmp = jsStringCompare(context, ap->str, bp->str);
    }
    if (cmp != 0)
        return cmp;
    /* make sort stable: compare array offsets */
    return (ap->position > bp->position) - (ap->position < bp->position);

exception:
    psc->exception = 1;
    return 0;
}

JSValue jsArraySort(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues)
{
    struct arraySortContext asc = { context, 0, 0, argumentValues[0] };
    JSValue object = JS_UNDEFINED;
    ValueSlot *array = NULL;
    size_t array_size = 0, position = 0, n = 0;
    int64_t i, length, undefinedCount = 0;
    int present;

    if (!JS_IsUndefined(asc.method)) {
        if (checkFunction(context, asc.method))
            goto exception;
        asc.hasMethod = 1;
    }
    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    /* XXX: should special case fast arrays */
    for (i = 0; i < length; i++) {
        if (position >= array_size) {
            size_t new_size, slack;
            ValueSlot *new_array;
            new_size = (array_size + (array_size >> 1) + 31) & ~15;
            new_array = (ValueSlot *)context->ReallocArray(array, new_size, sizeof(*array), &slack);
            if (new_array == NULL)
                goto exception;
            new_size += slack;
            array = new_array;
            array_size = new_size;
        }
        present = JS_TryGetPropertyInt64(context, object, i, &array[position].value);
        if (present < 0)
            goto exception;
        if (present == 0)
            continue;
        if (JS_IsUndefined(array[position].value)) {
            undefinedCount++;
            continue;
        }
        array[position].str = NULL;
        array[position].position = i;
        position++;
    }
    rqsort(array, position, sizeof(*array), jsArrayCompareGeneric, &asc);
    if (asc.exception)
        goto exception;

    /* XXX: should special case fast arrays */
    while (n < position) {
        if (array[n].str)
            context->FreeValue(JS_MKPTR(JS_TAG_STRING, array[n].str));
        if (context->SetPropertyInt64(object, n, array[n].value) < 0) {
            n++;
            goto exception;
        }
        n++;
    }
    context->Free(array);
    for (i = n; undefinedCount-- > 0; i++) {
        if (context->SetPropertyInt64(object, i, JS_UNDEFINED) < 0)
            goto fail;
    }
    for (; i < length; i++) {
        if (JS_DeletePropertyInt64(context, object, i, JS_PROP_THROW) < 0)
            goto fail;
    }
    return object;

exception:
    for (; n < position; n++) {
        context->FreeValue(array[n].value);
        if (array[n].str)
            context->FreeValue(JS_MKPTR(JS_TAG_STRING, array[n].str));
    }
    context->Free(array);
fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

// Note: a.toSorted() is a.slice().sort() with the twist that a.slice()
// leaves holes in sparse arrays intact whereas a.toSorted() replaces them
// with undefined, thus in effect creating a dense array.
// Does not use Array[@@species], always returns a base Array.
JSValue js_array_toSorted(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSValue array, object, returnValue, *arrp, *pval;
    JSObject *p;
    int64_t i, length;
    uint32_t count32;
    int ok;

    ok = JS_IsUndefined(argumentValues[0]) || JS_IsFunction(context, argumentValues[0]);
    if (!ok)
        return context->ThrowTypeError("not a function");

    returnValue = JS_EXCEPTION;
    array = JS_UNDEFINED;
    object = context->ToObject(thisValue);
    if (jsGetLength64(context, &length, object))
        goto exception;

    array = jsAllocateFastArray(context, length);
    if (JS_IsException(array))
        goto exception;

    if (length > 0) {
        p = JS_VALUE_GET_OBJ(array);
        i = 0;
        pval = p->u.array.u.values;
        if (jsGetFastArray(context, object, &arrp, &count32) && count32 == length) {
            for (; i < length; i++, pval++)
                *pval = context->DupValue(arrp[i]);
        } else {
            for (; i < length; i++, pval++) {
                JSValue value;
                value = JS_GetPropertyInt64(context, object, i);
                if (JS_IsException(value))
                    goto exception;
                *pval = value;
            }
        }
    }

    returnValue = jsArraySort(context, array, argumentCount, argumentValues);
    if (JS_IsException(returnValue))
        goto exception;
    context->FreeValue(returnValue);

    returnValue = array;
    array = JS_UNDEFINED;

exception:
    context->FreeValue(array);
    context->FreeValue(object);
    return returnValue;
}

void jsArrayIteratorFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSArrayIteratorData *it = p->u.arrayIteratorData;
    if (it) {
        runtime->FreeValue(it->object);
        runtime->Free(it);
    }
}

void jsArrayIteratorMark(JSRuntime *runtime, JSValueConst value,
                                   JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSArrayIteratorData *it = p->u.arrayIteratorData;
    if (it) {
        runtime->MarkValue(it->object, markFunction);
    }
}

JSValue jsCreateArrayIterator(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValue enum_obj, array;
    JSArrayIteratorData *it;
    JSIteratorKindEnum kind;
    int class_id;

    kind = (JSIteratorKindEnum)(magic & 3);
    if (magic & 4) {
        /* string iterator case */
        array = JS_ToStringCheckObject(context, thisValue);
        class_id = JS_CLASS_STRING_ITERATOR;
    } else {
        array = context->ToObject(thisValue);
        class_id = JS_CLASS_ARRAY_ITERATOR;
    }
    if (JS_IsException(array))
        goto fail;
    enum_obj = context->NewObjectClass(class_id);
    if (JS_IsException(enum_obj))
        goto fail;
    it = (JSArrayIteratorData *)context->Malloc(sizeof(*it));
    if (!it)
        goto fail1;
    it->object = array;
    it->kind = kind;
    it->index = 0;
    JS_SetOpaque(enum_obj, it);
    return enum_obj;
 fail1:
    context->FreeValue(enum_obj);
 fail:
    context->FreeValue(array);
    return JS_EXCEPTION;
}

JSValue jsArrayIteratorNext(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues,
                                      BOOL *pdone, int magic)
{
    JSArrayIteratorData *it;
    int64_t length, index;
    JSValue value, array;
    JSObject *p;

    it = (JSArrayIteratorData *)context->GetOpaque2(thisValue, JS_CLASS_ARRAY_ITERATOR);
    if (!it)
        goto fail1;
    
    index = it->index;
    array = context->DupValue(it->object);
    if (JS_IsUndefined(array))
        goto done;
    p = JS_VALUE_GET_OBJ(array);
    if (p->class_id >= JS_CLASS_UINT8C_ARRAY &&
        p->class_id <= JS_CLASS_FLOAT64_ARRAY) {
        if (typedArrayIsOob(p)) {
            context->ThrowTypeErrorArrayBufferOOB();
            goto fail;
        }
        length = p->u.array.count;
    } else {
        /* warning: can modify it->idx and it->obj */
        if (jsGetLength64(context, &length, array)) {
        fail:
            context->FreeValue(array);
        fail1:
            *pdone = FALSE;
            return JS_EXCEPTION;
        }
    }
    if (index >= length) {
        context->FreeValue(it->object);
        it->object = JS_UNDEFINED;
    done:
        context->FreeValue(array);
        *pdone = TRUE;
        return JS_UNDEFINED;
    }
    it->index = index + 1;
    *pdone = FALSE;
    if (it->kind == JS_ITERATOR_KIND_KEY) {
        context->FreeValue(array);
        return context->NewInt64(index);
    } else {
        value = JS_GetPropertyInt64(context, array, index);
        context->FreeValue(array);
        if (JS_IsException(value))
            return JS_EXCEPTION;
        if (it->kind == JS_ITERATOR_KIND_VALUE) {
            return value;
        } else {
            JSValueConst arguments[2];
            JSValue number, object;
            number = context->NewInt64(index);
            arguments[0] = number;
            arguments[1] = value;
            object = jsCreateArray(context, 2, arguments);
            context->FreeValue(value);
            context->FreeValue(number);
            return object;
        }
    }
}
