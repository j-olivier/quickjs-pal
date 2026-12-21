/*
 * QuickJS Javascript Engine
 *
 * Array
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* Array */

static int JS_CopySubArray(JSContext *ctx,
                           JSValueConst obj, int64_t to_pos,
                           int64_t from_pos, int64_t count, int dir)
{
    JSObject *p;
    int64_t i, from, to, len;
    JSValue val;
    int fromPresent;

    p = NULL;
    if (obj.tag() == JS_TAG_OBJECT) {
        p = JS_VALUE_GET_OBJ(obj);
        if (p->class_id != JS_CLASS_ARRAY || !p->fast_array) {
            p = NULL;
        }
    }

    for (i = 0; i < count; ) {
        if (dir < 0) {
            from = from_pos + count - i - 1;
            to = to_pos + count - i - 1;
        } else {
            from = from_pos + i;
            to = to_pos + i;
        }
        if (p && p->fast_array &&
            from >= 0 && from < (len = p->u.array.count)  &&
            to >= 0 && to < len) {
            int64_t l, j;
            /* Fast path for fast arrays. Since we don't look at the
               prototype chain, we can optimize only the cases where
               all the elements are present in the array. */
            l = count - i;
            if (dir < 0) {
                l = min_int64(l, from + 1);
                l = min_int64(l, to + 1);
                for(j = 0; j < l; j++) {
                    set_value(ctx, &p->u.array.u.values[to - j],
                              ctx->DupValue(p->u.array.u.values[from - j]));
                }
            } else {
                l = min_int64(l, len - from);
                l = min_int64(l, len - to);
                for(j = 0; j < l; j++) {
                    set_value(ctx, &p->u.array.u.values[to + j],
                              ctx->DupValue(p->u.array.u.values[from + j]));
                }
            }
            i += l;
        } else {
            fromPresent = JS_TryGetPropertyInt64(ctx, obj, from, &val);
            if (fromPresent < 0)
                goto exception;

            if (fromPresent) {
                if (ctx->SetPropertyInt64(obj, to, val) < 0)
                    goto exception;
            } else {
                if (JS_DeletePropertyInt64(ctx, obj, to, JS_PROP_THROW) < 0)
                    goto exception;
            }
            i++;
        }
    }
    return 0;

 exception:
    return -1;
}

JSValue js_array_constructor(JSContext *ctx, JSValueConst new_target,
                                    int argc, JSValueConst *argv)
{
    JSValue obj;
    int i;

    obj = JS_CreateFromConstructor(ctx, new_target, JS_CLASS_ARRAY);
    if (JS_IsException(obj))
        return obj;
    if (argc == 1 && JS_IsNumber(argv[0])) {
        uint32_t len;
        if (JS_ToArrayLengthFree(ctx, &len, ctx->DupValue(argv[0]), TRUE))
            goto fail;
        if (ctx->SetProperty(obj, JS_ATOM_length, ctx->NewUint32(len)) < 0)
            goto fail;
    } else {
        for(i = 0; i < argc; i++) {
            if (JS_CreateDataPropertyUint32(ctx, obj, i, ctx->DupValue(argv[i]), JS_PROP_THROW) < 0)
                goto fail;
        }
    }
    return obj;
fail:
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

static JSValue js_array_from(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    // from(items, mapfn = void 0, this_arg = void 0)
    JSValueConst items = argv[0], mapfn, this_arg;
    JSValueConst args[2];
    JSValue iter, r, v, v2, arrayLike, next_method, enum_obj;
    int64_t k, len;
    int done, mapping;

    mapping = FALSE;
    mapfn = JS_UNDEFINED;
    this_arg = JS_UNDEFINED;
    r = JS_UNDEFINED;
    arrayLike = JS_UNDEFINED;
    iter = JS_UNDEFINED;
    enum_obj = JS_UNDEFINED;
    next_method = JS_UNDEFINED;

    if (argc > 1) {
        mapfn = argv[1];
        if (!JS_IsUndefined(mapfn)) {
            if (check_function(ctx, mapfn))
                goto exception;
            mapping = 1;
            if (argc > 2)
                this_arg = argv[2];
        }
    }
    iter = ctx->GetProperty(items, JS_ATOM_Symbol_iterator);
    if (JS_IsException(iter))
        goto exception;
    if (!JS_IsUndefined(iter) && !JS_IsNull(iter)) {
        if (!JS_IsFunction(ctx, iter)) {
            ctx->ThrowTypeError("value is not iterable");
            goto exception;
        }
        if (JS_IsConstructor(ctx, this_val))
            r = ctx->CallConstructor(this_val, 0, NULL);
        else
            r = ctx->NewArray();
        if (JS_IsException(r))
            goto exception;
        enum_obj = JS_GetIterator2(ctx, items, iter);
        if (JS_IsException(enum_obj))
            goto exception;
        next_method = ctx->GetProperty(enum_obj, JS_ATOM_next);
        if (JS_IsException(next_method))
            goto exception;
        for (k = 0;; k++) {
            v = JS_IteratorNext(ctx, enum_obj, next_method, &done);
            if (JS_IsException(v))
                goto exception;
            if (done)
                break;
            if (mapping) {
                args[0] = v;
                args[1] = ctx->NewInt32(k);
                v2 = ctx->Call(mapfn, this_arg, 2, args);
                ctx->FreeValue(v);
                v = v2;
                if (JS_IsException(v))
                    goto exception_close;
            }
            if (JS_DefinePropertyValueInt64(ctx, r, k, v,
                                            JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                goto exception_close;
        }
    } else {
        arrayLike = ctx->ToObject(items);
        if (JS_IsException(arrayLike))
            goto exception;
        if (js_get_length64(ctx, &len, arrayLike) < 0)
            goto exception;
        v = ctx->NewInt64(len);
        args[0] = v;
        if (JS_IsConstructor(ctx, this_val)) {
            r = ctx->CallConstructor(this_val, 1, args);
        } else {
            r = js_array_constructor(ctx, JS_UNDEFINED, 1, args);
        }
        ctx->FreeValue(v);
        if (JS_IsException(r))
            goto exception;
        for(k = 0; k < len; k++) {
            v = JS_GetPropertyInt64(ctx, arrayLike, k);
            if (JS_IsException(v))
                goto exception;
            if (mapping) {
                args[0] = v;
                args[1] = ctx->NewInt32(k);
                v2 = ctx->Call(mapfn, this_arg, 2, args);
                ctx->FreeValue(v);
                v = v2;
                if (JS_IsException(v))
                    goto exception;
            }
            if (JS_DefinePropertyValueInt64(ctx, r, k, v,
                                            JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                goto exception;
        }
    }
    if (ctx->SetProperty(r, JS_ATOM_length, ctx->NewUint32(k)) < 0)
        goto exception;
    goto done;

 exception_close:
    JS_IteratorClose(ctx, enum_obj, TRUE);
 exception:
    ctx->FreeValue(r);
    r = JS_EXCEPTION;
 done:
    ctx->FreeValue(arrayLike);
    ctx->FreeValue(iter);
    ctx->FreeValue(enum_obj);
    ctx->FreeValue(next_method);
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

void js_array_from_async_finalizer(JSRuntime *rt, JSValue val)
{
    JSArrayFromAsyncData *s = JS_VALUE_GET_OBJ(val)->u.array_from_async_data;
    int i;

    if (!s)
        return;
    JS_FreeValueRT(rt, s->promise);
    for (i = 0; i < 2; i++)
        JS_FreeValueRT(rt, s->resolving_funcs[i]);
    JS_FreeValueRT(rt, s->items);
    JS_FreeValueRT(rt, s->ctor);
    JS_FreeValueRT(rt, s->mapper);
    JS_FreeValueRT(rt, s->this_arg);
    JS_FreeValueRT(rt, s->iterator);
    JS_FreeValueRT(rt, s->next_method);
    JS_FreeValueRT(rt, s->array);
    JS_FreeValueRT(rt, s->array_like);
    JS_FreeValueRT(rt, s->value);
    JS_FreeValueRT(rt, s->error);
    rt->Free(s);
}

void js_array_from_async_mark(JSRuntime *rt, JSValueConst val,
                                     JS_MarkFunc *mark_func)
{
    JSArrayFromAsyncData *s = JS_VALUE_GET_OBJ(val)->u.array_from_async_data;
    int i;

    if (!s)
        return;
    JS_MarkValue(rt, s->promise, mark_func);
    for (i = 0; i < 2; i++)
        JS_MarkValue(rt, s->resolving_funcs[i], mark_func);
    JS_MarkValue(rt, s->items, mark_func);
    JS_MarkValue(rt, s->ctor, mark_func);
    JS_MarkValue(rt, s->mapper, mark_func);
    JS_MarkValue(rt, s->this_arg, mark_func);
    JS_MarkValue(rt, s->iterator, mark_func);
    JS_MarkValue(rt, s->next_method, mark_func);
    JS_MarkValue(rt, s->array, mark_func);
    JS_MarkValue(rt, s->array_like, mark_func);
    JS_MarkValue(rt, s->value, mark_func);
    JS_MarkValue(rt, s->error, mark_func);
}

static void array_from_async_resolve(JSContext *ctx, JSArrayFromAsyncData *s,
                                     JSValueConst value)
{
    JSValue ret;

    ret = ctx->Call(s->resolving_funcs[0], JS_UNDEFINED, 1, &value);
    ctx->FreeValue(ret);
}

static void array_from_async_reject(JSContext *ctx, JSArrayFromAsyncData *s,
                                    JSValueConst error)
{
    JSValue ret;

    ret = ctx->Call(s->resolving_funcs[1], JS_UNDEFINED, 1, &error);
    ctx->FreeValue(ret);
}

static void js_array_from_async_resume(JSContext *ctx, JSValueConst obj,
                                       JSArrayFromAsyncData *s);

static JSValue array_from_async_handler(JSContext *ctx,
                                        JSValueConst this_val,
                                        int argc, JSValueConst *argv,
                                        int magic, JSValue *func_data);

/* Await(value): resume the state machine with the awaited value. */
static int array_from_async_await(JSContext *ctx, JSValueConst obj,
                                  JSValueConst value, int next_state)
{
    JSArrayFromAsyncData *s =
(JSArrayFromAsyncData *)        JS_GetOpaque2(ctx, obj, JS_CLASS_ARRAY_FROM_ASYNC);
    JSValue promise, funcs[2], undef[2];
    int i, res;

    promise = js_promise_resolve(ctx, ctx->promise_ctor, 1, &value, 0);
    if (JS_IsException(promise))
        return -1;
    s->state = next_state;
    for (i = 0; i < 2; i++) {
        funcs[i] = JS_NewCFunctionData(ctx, array_from_async_handler, 1,
                                       i, 1, (JSValueConst *)&obj);
        if (JS_IsException(funcs[i])) {
            ctx->FreeValue(promise);
            while (--i >= 0)
                ctx->FreeValue(funcs[i]);
            return -1;
        }
        undef[i] = JS_UNDEFINED;
    }
    res = perform_promise_then(ctx, promise, (JSValueConst *)funcs,
                               (JSValueConst *)undef);
    ctx->FreeValue(promise);
    for (i = 0; i < 2; i++)
        ctx->FreeValue(funcs[i]);
    return res;
}

/* An abrupt completion occurred: close the iterator if there is one
   (AsyncIteratorClose) and reject the promise. The original error is
   not replaced by the errors of the closing. */
static void array_from_async_fail(JSContext *ctx, JSValueConst obj,
                                  JSValueConst error)
{
    JSArrayFromAsyncData *s =
(JSArrayFromAsyncData *)        JS_GetOpaque2(ctx, obj, JS_CLASS_ARRAY_FROM_ASYNC);
    JSValue method, ret;
    int res;

    if (!s->has_iterator) {
        array_from_async_reject(ctx, s, error);
        return;
    }
    ctx->FreeValue(s->error);
    s->error = ctx->DupValue(error);
    method = ctx->GetProperty(s->iterator, JS_ATOM_return);
    if (JS_IsException(method))
        method = JS_UNDEFINED;
    if (JS_IsUndefined(method) || JS_IsNull(method)) {
        ctx->FreeValue(method);
        array_from_async_reject(ctx, s, error);
        return;
    }
    ret = ctx->Call(method, s->iterator, 0, NULL);
    ctx->FreeValue(method);
    if (JS_IsException(ret) || !JS_IsObject(ret)) {
        ctx->FreeValue(ret);
        array_from_async_reject(ctx, s, error);
        return;
    }
    /* Await(returnResult), then reject with the original error */
    res = array_from_async_await(ctx, obj, ret, AFS_STATE_CLOSE);
    ctx->FreeValue(ret);
    if (res < 0)
        array_from_async_reject(ctx, s, error);
}

/* an exception is pending: close the iterator if needed and reject */
static void array_from_async_throw(JSContext *ctx, JSValueConst obj)
{
    JSArrayFromAsyncData *s =
(JSArrayFromAsyncData *)        JS_GetOpaque2(ctx, obj, JS_CLASS_ARRAY_FROM_ASYNC);
    JSValue error;

    error = ctx->GetException();
    if (s->has_iterator)
        array_from_async_fail(ctx, obj, error);
    else
        array_from_async_reject(ctx, s, error);
    ctx->FreeValue(error);
}

/* an exception is pending: reject without closing (no iterator) */
static void array_from_async_throw_plain(JSContext *ctx,
                                         JSArrayFromAsyncData *s)
{
    JSValue error;

    error = ctx->GetException();
    array_from_async_reject(ctx, s, error);
    ctx->FreeValue(error);
}

static void js_array_from_async_resume(JSContext *ctx, JSValueConst obj,
                                       JSArrayFromAsyncData *s)
{
    JSValue val, method, args[2], ret;
    int64_t len;
    int done;

    for (;;) {
        switch (s->state) {

        case AFS_STATE_START:
            method = ctx->GetProperty(s->items, JS_ATOM_Symbol_asyncIterator);
            if (JS_IsException(method))
                goto reject_start;
            if (!JS_IsUndefined(method) && !JS_IsNull(method)) {
                s->iterator = JS_GetIterator2(ctx, s->items, method);
                ctx->FreeValue(method);
                if (JS_IsException(s->iterator)) {
                    s->iterator = JS_UNDEFINED;
                    goto reject_start;
                }
                s->has_iterator = TRUE;
            } else {
                method = ctx->GetProperty(s->items, JS_ATOM_Symbol_iterator);
                if (JS_IsException(method))
                    goto reject_start;
                if (!JS_IsUndefined(method) && !JS_IsNull(method)) {
                    JSValue sync_iter;
                    sync_iter = JS_GetIterator2(ctx, s->items, method);
                    ctx->FreeValue(method);
                    if (JS_IsException(sync_iter))
                        goto reject_start;
                    s->iterator =
                        JS_CreateAsyncFromSyncIterator(ctx, sync_iter);
                    ctx->FreeValue(sync_iter);
                    if (JS_IsException(s->iterator)) {
                        s->iterator = JS_UNDEFINED;
                        goto reject_start;
                    }
                    s->has_iterator = TRUE;
                }
            }
            if (s->has_iterator) {
                s->next_method = ctx->GetProperty(s->iterator,
                                                JS_ATOM_next);
                if (JS_IsException(s->next_method)) {
                    s->next_method = JS_UNDEFINED;
                    goto throw_close;
                }
                if (JS_IsConstructor(ctx, s->ctor)) {
                    val = ctx->CallConstructor(s->ctor, 0, NULL);
                } else {
                    val = ctx->NewArray();
                }
                if (JS_IsException(val))
                    goto throw_close;
                s->array = val;
                s->state = AFS_STATE_CALL_NEXT;
                continue;
            }
            /* neither an async nor a sync iterable: array like path */
            s->array_like = ctx->ToObject(s->items);
            if (JS_IsException(s->array_like)) {
                s->array_like = JS_UNDEFINED;
                goto reject_start;
            }
            if (js_get_length64(ctx, &len, s->array_like) < 0)
                goto reject_start;
            s->length = len;
            args[0] = ctx->NewInt64(len);
            if (JS_IsConstructor(ctx, s->ctor)) {
                val = ctx->CallConstructor(s->ctor, 1, (JSValueConst *)args);
            } else {
                val = js_array_constructor(ctx, JS_UNDEFINED, 1, (JSValueConst *)args);
            }
            ctx->FreeValue(args[0]);
            if (JS_IsException(val))
                goto throw_close;
            s->array = val;
            s->k = 0;
            s->state = AFS_STATE_KVALUE_CALL;
            continue;

        case AFS_STATE_CALL_NEXT:
            ret = ctx->Call(s->next_method, s->iterator, 0, NULL);
            if (JS_IsException(ret))
                goto throw_close;
            done = array_from_async_await(ctx, obj, ret,
                                          AFS_STATE_NEXT_RESULT);
            ctx->FreeValue(ret);
            if (done < 0)
                goto throw_close;
            return;

        case AFS_STATE_NEXT_RESULT:
            val = s->value;
            s->value = JS_UNDEFINED;
            if (!JS_IsObject(val)) {
                ctx->FreeValue(val);
                ctx->ThrowTypeError("iterator result is not an object");
                goto throw_close;
            }
            ret = ctx->GetProperty(val, JS_ATOM_done);
            if (JS_IsException(ret)) {
                ctx->FreeValue(val);
                goto throw_close;
            }
            done = JS_ToBoolFree(ctx, ret);
            if (done) {
                ctx->FreeValue(val);
                if (ctx->SetProperty(s->array, JS_ATOM_length,
                                   ctx->NewInt64(s->k)) < 0)
                    goto throw_close;
                array_from_async_resolve(ctx, s, s->array);
                return;
            }
            ret = ctx->GetProperty(val, JS_ATOM_value);
            ctx->FreeValue(val);
            if (JS_IsException(ret))
                goto throw_close;
            if (s->mapping) {
                args[0] = ret;
                args[1] = ctx->NewInt64(s->k);
                val = ctx->Call(s->mapper, s->this_arg, 2, (JSValueConst *)args);
                ctx->FreeValue(ret);
                ctx->FreeValue(args[1]);
                if (JS_IsException(val))
                    goto throw_close;
                done = array_from_async_await(ctx, obj, val,
                                              AFS_STATE_MAPPED);
                ctx->FreeValue(val);
                if (done < 0)
                    goto throw_close;
                return;
            }
            done = JS_DefinePropertyValueInt64(ctx, s->array, s->k, ret,
                                               JS_PROP_C_W_E | JS_PROP_THROW);
            if (done < 0)
                goto throw_close;
            s->k++;
            s->state = AFS_STATE_CALL_NEXT;
            continue;

        case AFS_STATE_MAPPED:
            val = s->value;
            s->value = JS_UNDEFINED;
            done = JS_DefinePropertyValueInt64(ctx, s->array, s->k, val,
                                               JS_PROP_C_W_E | JS_PROP_THROW);
            if (done < 0)
                goto throw_close;
            s->k++;
            s->state = AFS_STATE_CALL_NEXT;
            continue;

        case AFS_STATE_KVALUE_CALL:
            if (s->k >= s->length) {
                if (ctx->SetProperty(s->array, JS_ATOM_length,
                                   ctx->NewInt64(s->length)) < 0)
                    goto throw_close;
                array_from_async_resolve(ctx, s, s->array);
                return;
            }
            val = JS_GetPropertyInt64(ctx, s->array_like, s->k);
            if (JS_IsException(val))
                goto throw_plain;
            done = array_from_async_await(ctx, obj, val,
                                          AFS_STATE_KVALUE);
            ctx->FreeValue(val);
            if (done < 0)
                goto throw_plain;
            return;

        case AFS_STATE_KVALUE:
            val = s->value;
            s->value = JS_UNDEFINED;
            if (s->mapping) {
                args[0] = val;
                args[1] = ctx->NewInt64(s->k);
                ret = ctx->Call(s->mapper, s->this_arg, 2, (JSValueConst *)args);
                ctx->FreeValue(val);
                ctx->FreeValue(args[1]);
                if (JS_IsException(ret))
                    goto throw_plain;
                done = array_from_async_await(ctx, obj, ret,
                                              AFS_STATE_MAPPED_LIKE);
                ctx->FreeValue(ret);
                if (done < 0)
                    goto throw_plain;
                return;
            }
            done = JS_DefinePropertyValueInt64(ctx, s->array, s->k, val,
                                               JS_PROP_C_W_E | JS_PROP_THROW);
            if (done < 0)
                goto throw_plain;
            s->k++;
            s->state = AFS_STATE_KVALUE_CALL;
            continue;

        case AFS_STATE_MAPPED_LIKE:
            val = s->value;
            s->value = JS_UNDEFINED;
            done = JS_DefinePropertyValueInt64(ctx, s->array, s->k, val,
                                               JS_PROP_C_W_E | JS_PROP_THROW);
            if (done < 0)
                goto throw_plain;
            s->k++;
            s->state = AFS_STATE_KVALUE_CALL;
            continue;

        case AFS_STATE_CLOSE:
            /* the iterator was closed: reject with the original error */
            array_from_async_reject(ctx, s, s->error);
            return;

        default:
            abort();
        }

    throw_close:
        array_from_async_throw(ctx, obj);
        return;
    throw_plain:
    reject_start:
        array_from_async_throw_plain(ctx, s);
        return;
    }
}

static JSValue array_from_async_handler(JSContext *ctx,
                                        JSValueConst this_val,
                                        int argc, JSValueConst *argv,
                                        int magic, JSValue *func_data)
{
    JSArrayFromAsyncData *s =
(JSArrayFromAsyncData *)        JS_GetOpaque(func_data[0], JS_CLASS_ARRAY_FROM_ASYNC);

    if (!s)
        return JS_UNDEFINED;
    if (magic & 1) {
        /* the Await was rejected */
        if (s->state == AFS_STATE_CLOSE) {
            array_from_async_reject(ctx, s, s->error);
        } else {
            array_from_async_fail(ctx, func_data[0],
                                  argc > 0 ? argv[0] : JS_UNDEFINED);
        }
    } else {
        ctx->FreeValue(s->value);
        s->value = ctx->DupValue(argc > 0 ? argv[0] : JS_UNDEFINED);
        js_array_from_async_resume(ctx, func_data[0], s);
    }
    return JS_UNDEFINED;
}

static JSValue js_array_from_async(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    JSArrayFromAsyncData *s;
    JSValue promise, resolving_funcs[2], obj;

    promise = JS_NewPromiseCapability(ctx, resolving_funcs);
    if (JS_IsException(promise))
        return JS_EXCEPTION;
    obj = ctx->NewObjectClass(JS_CLASS_ARRAY_FROM_ASYNC);
    if (JS_IsException(obj))
        goto fail_capability;
    s = (JSArrayFromAsyncData *)ctx->Mallocz(sizeof(*s));
    if (!s) {
        ctx->FreeValue(obj);
        goto fail_capability;
    }
    s->promise = ctx->DupValue(promise);
    s->resolving_funcs[0] = resolving_funcs[0];
    s->resolving_funcs[1] = resolving_funcs[1];
    s->items = ctx->DupValue(argc > 0 ? argv[0] : JS_UNDEFINED);
    s->ctor = ctx->DupValue(this_val);
    s->mapper = JS_UNDEFINED;
    s->this_arg = JS_UNDEFINED;
    s->iterator = JS_UNDEFINED;
    s->next_method = JS_UNDEFINED;
    s->array = JS_UNDEFINED;
    s->array_like = JS_UNDEFINED;
    s->value = JS_UNDEFINED;
    s->error = JS_UNDEFINED;
    s->state = AFS_STATE_START;
    JS_SetOpaque(obj, s);

    if (argc > 1 && !JS_IsUndefined(argv[1])) {
        if (!JS_IsFunction(ctx, argv[1])) {
            ctx->ThrowTypeError("mapfn is not callable");
            array_from_async_throw_plain(ctx, s);
            ctx->FreeValue(obj);
            return promise;
        }
        s->mapping = TRUE;
        s->mapper = ctx->DupValue(argv[1]);
        s->this_arg = ctx->DupValue(argc > 2 ? argv[2] : JS_UNDEFINED);
    }
    /* run synchronously until the first Await */
    js_array_from_async_resume(ctx, obj, s);
    ctx->FreeValue(obj);
    return promise;

 fail_capability:
    ctx->FreeValue(promise);
    ctx->FreeValue(resolving_funcs[0]);
    ctx->FreeValue(resolving_funcs[1]);
    return JS_EXCEPTION;
}

static JSValue js_array_of(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    JSValue obj, args[1];
    int i;

    if (JS_IsConstructor(ctx, this_val)) {
        args[0] = ctx->NewInt32(argc);
        obj = ctx->CallConstructor(this_val, 1, (JSValueConst *)args);
    } else {
        obj = ctx->NewArray();
    }
    if (JS_IsException(obj))
        return JS_EXCEPTION;
    for(i = 0; i < argc; i++) {
        if (JS_CreateDataPropertyUint32(ctx, obj, i, ctx->DupValue(argv[i]),
                                        JS_PROP_THROW) < 0) {
            goto fail;
        }
    }
    if (ctx->SetProperty(obj, JS_ATOM_length, ctx->NewUint32(argc)) < 0) {
    fail:
        ctx->FreeValue(obj);
        return JS_EXCEPTION;
    }
    return obj;
}

static JSValue js_array_isArray(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    int ret;
    ret = ctx->IsArray(argv[0]);
    if (ret < 0)
        return JS_EXCEPTION;
    else
        return ctx->NewBool(ret);
}

JSValue js_get_this(JSContext *ctx,
                           JSValueConst this_val)
{
    return ctx->DupValue(this_val);
}

/* XXX: optimize */
static JSValue JS_ArraySpeciesGetCtor(JSContext *ctx, JSValueConst obj)
{
    JSValue ctor, species;
    int res;
    JSContext *realm;

    res = ctx->IsArray(obj);
    if (res < 0)
        return JS_EXCEPTION;
    if (!res)
        return JS_UNDEFINED;
    ctor = ctx->GetProperty(obj, JS_ATOM_constructor);
    if (JS_IsException(ctor))
        return ctor;
    if (JS_IsConstructor(ctx, ctor)) {
        /* legacy web compatibility */
        realm = JS_GetFunctionRealm(ctx, ctor);
        if (!realm) {
            ctx->FreeValue(ctor);
            return JS_EXCEPTION;
        }
        if (realm != ctx &&
            js_same_value(ctx, ctor, realm->array_ctor)) {
            ctx->FreeValue(ctor);
            ctor = JS_UNDEFINED;
        }
    }
    if (JS_IsObject(ctor)) {
        species = ctx->GetProperty(ctor, JS_ATOM_Symbol_species);
        ctx->FreeValue(ctor);
        if (JS_IsException(species))
            return species;
        ctor = species;
        if (JS_IsNull(ctor))
            ctor = JS_UNDEFINED;
    }
    if (!JS_IsUndefined(ctor) &&
        js_same_value(ctx, ctor, ctx->array_ctor)) {
        ctx->FreeValue(ctor);
        ctor = JS_UNDEFINED;
    }
    return ctor;
}

static JSValue JS_ArrayCreateFromCtor(JSContext *ctx, JSValueConst ctor, int64_t len)
{
    JSValue len_val, ret;

    len_val = ctx->NewInt64(len);
    if (JS_IsUndefined(ctor)) {
        ret = js_array_constructor(ctx, JS_UNDEFINED, 1, (JSValueConst *)&len_val);
    } else {
        ret = ctx->CallConstructor(ctor, 1, (JSValueConst *)&len_val);
    }
    ctx->FreeValue(len_val);
    return ret;
}

/* len must be >= 0 */
static JSValue JS_ArraySpeciesCreate(JSContext *ctx, JSValueConst obj, int64_t len)
{
    JSValue ctor, ret;

    ctor = JS_ArraySpeciesGetCtor(ctx, obj);
    if (JS_IsException(ctor))
        return ctor;
    ret = JS_ArrayCreateFromCtor(ctx, ctor, len);
    ctx->FreeValue(ctor);
    return ret;
}

const JSCFunctionListEntry js_array_funcs[] = {
    JS_CFUNC_DEF("isArray", 1, js_array_isArray ),
    JS_CFUNC_DEF("from", 1, js_array_from ),
    JS_CFUNC_DEF("fromAsync", 1, js_array_from_async ),
    JS_CFUNC_DEF("of", 0, js_array_of ),
    JS_CGETSET_DEF("[Symbol.species]", js_get_this, NULL ),
};

static int JS_isConcatSpreadable(JSContext *ctx, JSValueConst obj)
{
    JSValue val;

    if (!JS_IsObject(obj))
        return FALSE;
    val = ctx->GetProperty(obj, JS_ATOM_Symbol_isConcatSpreadable);
    if (JS_IsException(val))
        return -1;
    if (!JS_IsUndefined(val))
        return JS_ToBoolFree(ctx, val);
    return ctx->IsArray(obj);
}

JSValue js_array_at(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    JSValue obj, ret;
    int64_t len, idx;
    JSValue *arrp;
    uint32_t count;

    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    if (JS_ToInt64Sat(ctx, &idx, argv[0]))
        goto exception;

    if (idx < 0)
        idx = len + idx;
    if (idx < 0 || idx >= len) {
        ret = JS_UNDEFINED;
    } else if (js_get_fast_array(ctx, obj, &arrp, &count) && idx < count) {
        ret = ctx->DupValue(arrp[idx]);
    } else {
        ret = JS_GetPropertyInt64(ctx, obj, idx);
    }
    ctx->FreeValue(obj);
    return ret;
 exception:
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

JSValue js_array_with(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    JSValue arr, obj, ret, *arrp, *pval;
    JSObject *p;
    int64_t i, len, idx;
    uint32_t count32;

    ret = JS_EXCEPTION;
    arr = JS_UNDEFINED;
    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    if (JS_ToInt64Sat(ctx, &idx, argv[0]))
        goto exception;

    if (idx < 0)
        idx = len + idx;

    if (idx < 0 || idx >= len) {
        ctx->ThrowRangeError("invalid array index: %" PRId64, idx);
        goto exception;
    }

    arr = js_allocate_fast_array(ctx, len);
    if (JS_IsException(arr))
        goto exception;

    p = JS_VALUE_GET_OBJ(arr);
    i = 0;
    pval = p->u.array.u.values;
    if (js_get_fast_array(ctx, obj, &arrp, &count32) && count32 == len) {
        for (; i < idx; i++, pval++)
            *pval = ctx->DupValue(arrp[i]);
        *pval = ctx->DupValue(argv[1]);
        for (i++, pval++; i < len; i++, pval++)
            *pval = ctx->DupValue(arrp[i]);
    } else {
        JSValue val;
        for (; i < idx; i++, pval++) {
            val = JS_GetPropertyInt64(ctx, obj, i);
            if (JS_IsException(val))
                goto exception;
            *pval = val;
        }
        *pval = ctx->DupValue(argv[1]);
        for (i++, pval++; i < len; i++, pval++) {
            val = JS_GetPropertyInt64(ctx, obj, i);
            if (JS_IsException(val))
                goto exception;
            *pval = val;
        }
    }

    ret = arr;
    arr = JS_UNDEFINED;

exception:
    ctx->FreeValue(arr);
    ctx->FreeValue(obj);
    return ret;
}

JSValue js_array_concat(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    JSValue obj, arr, val;
    JSValueConst e;
    int64_t len, k, n;
    int i, res;

    arr = JS_UNDEFINED;
    obj = ctx->ToObject(this_val);
    if (JS_IsException(obj))
        goto exception;

    arr = JS_ArraySpeciesCreate(ctx, obj, 0);
    if (JS_IsException(arr))
        goto exception;
    n = 0;
    for (i = -1; i < argc; i++) {
        if (i < 0)
            e = obj;
        else
            e = argv[i];

        res = JS_isConcatSpreadable(ctx, e);
        if (res < 0)
            goto exception;
        if (res) {
            if (js_get_length64(ctx, &len, e))
                goto exception;
            if (n + len > MAX_SAFE_INTEGER) {
                ctx->ThrowTypeError("Array loo long");
                goto exception;
            }
            for (k = 0; k < len; k++, n++) {
                res = JS_TryGetPropertyInt64(ctx, e, k, &val);
                if (res < 0)
                    goto exception;
                if (res) {
                    if (JS_DefinePropertyValueInt64(ctx, arr, n, val,
                                                    JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                        goto exception;
                }
            }
        } else {
            if (n >= MAX_SAFE_INTEGER) {
                ctx->ThrowTypeError("Array loo long");
                goto exception;
            }
            if (JS_DefinePropertyValueInt64(ctx, arr, n, ctx->DupValue(e),
                                            JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                goto exception;
            n++;
        }
    }
    if (ctx->SetProperty(arr, JS_ATOM_length, ctx->NewInt64(n)) < 0)
        goto exception;

    ctx->FreeValue(obj);
    return arr;

exception:
    ctx->FreeValue(arr);
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

JSValue js_array_every(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv, int special)
{
    JSValue obj, val, index_val, res, ret;
    JSValueConst args[3];
    JSValueConst func, this_arg;
    int64_t len, k, n;
    int present;

    ret = JS_UNDEFINED;
    val = JS_UNDEFINED;
    if (special & special_TA) {
        obj = ctx->DupValue(this_val);
        len = js_typed_array_get_length_unsafe(ctx, obj);
        if (len < 0)
            goto exception;
    } else {
        obj = ctx->ToObject(this_val);
        if (js_get_length64(ctx, &len, obj))
            goto exception;
    }
    func = argv[0];
    this_arg = JS_UNDEFINED;
    if (argc > 1)
        this_arg = argv[1];

    if (check_function(ctx, func))
        goto exception;

    switch (special) {
    case special_every:
    case special_every | special_TA:
        ret = JS_TRUE;
        break;
    case special_some:
    case special_some | special_TA:
        ret = JS_FALSE;
        break;
    case special_map:
        ret = JS_ArraySpeciesCreate(ctx, obj, len);
        if (JS_IsException(ret))
            goto exception;
        break;
    case special_filter:
        ret = JS_ArraySpeciesCreate(ctx, obj, 0);
        if (JS_IsException(ret))
            goto exception;
        break;
    case special_map | special_TA:
        args[0] = obj;
        args[1] = ctx->NewInt32(len);
        ret = js_typed_array___speciesCreate(ctx, JS_UNDEFINED, 2, args, TRUE);
        if (JS_IsException(ret))
            goto exception;
        break;
    case special_filter | special_TA:
        ret = ctx->NewArray();
        if (JS_IsException(ret))
            goto exception;
        break;
    }
    n = 0;

    for(k = 0; k < len; k++) {
        if (js_poll_interrupts(ctx))
            goto exception;
        if (special & special_TA) {
            val = JS_GetPropertyInt64(ctx, obj, k);
            if (JS_IsException(val))
                goto exception;
            present = TRUE;
        } else {
            present = JS_TryGetPropertyInt64(ctx, obj, k, &val);
            if (present < 0)
                goto exception;
        }
        if (present) {
            index_val = ctx->NewInt64(k);
            if (JS_IsException(index_val))
                goto exception;
            args[0] = val;
            args[1] = index_val;
            args[2] = obj;
            res = ctx->Call(func, this_arg, 3, args);
            ctx->FreeValue(index_val);
            if (JS_IsException(res))
                goto exception;
            switch (special) {
            case special_every:
            case special_every | special_TA:
                if (!JS_ToBoolFree(ctx, res)) {
                    ret = JS_FALSE;
                    goto done;
                }
                break;
            case special_some:
            case special_some | special_TA:
                if (JS_ToBoolFree(ctx, res)) {
                    ret = JS_TRUE;
                    goto done;
                }
                break;
            case special_map:
                if (JS_DefinePropertyValueInt64(ctx, ret, k, res,
                                                JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                    goto exception;
                break;
            case special_map | special_TA:
                if (JS_SetPropertyValue(ctx, ret, ctx->NewInt32(k), res, JS_PROP_THROW) < 0)
                    goto exception;
                break;
            case special_filter:
            case special_filter | special_TA:
                if (JS_ToBoolFree(ctx, res)) {
                    if (JS_DefinePropertyValueInt64(ctx, ret, n++, ctx->DupValue(val),
                                                    JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                        goto exception;
                }
                break;
            default:
                ctx->FreeValue(res);
                break;
            }
            ctx->FreeValue(val);
            val = JS_UNDEFINED;
        }
    }
done:
    if (special == (special_filter | special_TA)) {
        JSValue arr;
        args[0] = obj;
        args[1] = ctx->NewInt32(n);
        arr = js_typed_array___speciesCreate(ctx, JS_UNDEFINED, 2, args, TRUE);
        if (JS_IsException(arr))
            goto exception;
        args[0] = ret;
        res = ctx->Invoke(arr, JS_ATOM_set, 1, args);
        if (check_exception_free(ctx, res)) {
            ctx->FreeValue(arr);
            goto exception;
        }
        ctx->FreeValue(ret);
        ret = arr;
    }
    ctx->FreeValue(val);
    ctx->FreeValue(obj);
    return ret;

exception:
    ctx->FreeValue(ret);
    ctx->FreeValue(val);
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

JSValue js_array_reduce(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv, int special)
{
    JSValue obj, val, index_val, acc, acc1;
    JSValueConst args[4];
    JSValueConst func;
    int64_t len, k, k1;
    int present;

    acc = JS_UNDEFINED;
    val = JS_UNDEFINED;
    if (special & special_TA) {
        obj = ctx->DupValue(this_val);
        len = js_typed_array_get_length_unsafe(ctx, obj);
        if (len < 0)
            goto exception;
    } else {
        obj = ctx->ToObject(this_val);
        if (js_get_length64(ctx, &len, obj))
            goto exception;
    }
    func = argv[0];

    if (check_function(ctx, func))
        goto exception;

    k = 0;
    if (argc > 1) {
        acc = ctx->DupValue(argv[1]);
    } else {
        for(;;) {
            if (js_poll_interrupts(ctx))
                goto exception;
            if (k >= len) {
                ctx->ThrowTypeError("empty array");
                goto exception;
            }
            k1 = (special & special_reduceRight) ? len - k - 1 : k;
            k++;
            if (special & special_TA) {
                acc = JS_GetPropertyInt64(ctx, obj, k1);
                if (JS_IsException(acc))
                    goto exception;
                break;
            } else {
                present = JS_TryGetPropertyInt64(ctx, obj, k1, &acc);
                if (present < 0)
                    goto exception;
                if (present)
                    break;
            }
        }
    }
    for (; k < len; k++) {
        if (js_poll_interrupts(ctx))
            goto exception;
        k1 = (special & special_reduceRight) ? len - k - 1 : k;
        if (special & special_TA) {
            val = JS_GetPropertyInt64(ctx, obj, k1);
            if (JS_IsException(val))
                goto exception;
            present = TRUE;
        } else {
            present = JS_TryGetPropertyInt64(ctx, obj, k1, &val);
            if (present < 0)
                goto exception;
        }
        if (present) {
            index_val = ctx->NewInt64(k1);
            if (JS_IsException(index_val))
                goto exception;
            args[0] = acc;
            args[1] = val;
            args[2] = index_val;
            args[3] = obj;
            acc1 = ctx->Call(func, JS_UNDEFINED, 4, args);
            ctx->FreeValue(index_val);
            ctx->FreeValue(val);
            val = JS_UNDEFINED;
            if (JS_IsException(acc1))
                goto exception;
            ctx->FreeValue(acc);
            acc = acc1;
        }
    }
    ctx->FreeValue(obj);
    return acc;

exception:
    ctx->FreeValue(acc);
    ctx->FreeValue(val);
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

JSValue js_array_fill(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    JSValue obj;
    int64_t len, start, end;

    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    start = 0;
    if (argc > 1 && !JS_IsUndefined(argv[1])) {
        if (JS_ToInt64Clamp(ctx, &start, argv[1], 0, len, len))
            goto exception;
    }

    end = len;
    if (argc > 2 && !JS_IsUndefined(argv[2])) {
        if (JS_ToInt64Clamp(ctx, &end, argv[2], 0, len, len))
            goto exception;
    }

    /* XXX: should special case fast arrays */
    while (start < end) {
        if (ctx->SetPropertyInt64(obj, start,
                                ctx->DupValue(argv[0])) < 0)
            goto exception;
        start++;
    }
    return obj;

 exception:
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

JSValue js_array_includes(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    JSValue obj, val;
    int64_t len, n;
    JSValue *arrp;
    uint32_t count;
    int res;

    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    res = FALSE;
    if (len > 0) {
        n = 0;
        if (argc > 1) {
            if (JS_ToInt64Clamp(ctx, &n, argv[1], 0, len, len))
                goto exception;
        }
        if (js_get_fast_array(ctx, obj, &arrp, &count)) {
            if (count > len)
                count = len;
            for (; n < count; n++) {
                if (js_strict_eq2(ctx, argv[0], arrp[n],
                                  JSStrictEqModeEnum::JS_EQ_SAME_VALUE_ZERO)) {
                    res = TRUE;
                    goto done;
                }
            }
        }
        for (; n < len; n++) {
            if (js_poll_interrupts(ctx))
                goto exception;
            val = JS_GetPropertyInt64(ctx, obj, n);
            if (JS_IsException(val))
                goto exception;
            if (js_strict_eq2(ctx, argv[0], val,
                              JSStrictEqModeEnum::JS_EQ_SAME_VALUE_ZERO)) {
                ctx->FreeValue(val);
                res = TRUE;
                break;
            }
            ctx->FreeValue(val);
        }
    }
 done:
    ctx->FreeValue(obj);
    return ctx->NewBool(res);

 exception:
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

JSValue js_array_indexOf(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    JSValue obj, val;
    int64_t len, n, res;
    JSValue *arrp;
    uint32_t count;

    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    res = -1;
    if (len > 0) {
        n = 0;
        if (argc > 1) {
            if (JS_ToInt64Clamp(ctx, &n, argv[1], 0, len, len))
                goto exception;
        }
        if (js_get_fast_array(ctx, obj, &arrp, &count)) {
            if (count > len)
                count = len;
            for (; n < count; n++) {
                if (js_strict_eq2(ctx, argv[0], arrp[n], JSStrictEqModeEnum::JS_EQ_STRICT)) {
                    res = n;
                    goto done;
                }
            }
        }
        for (; n < len; n++) {
            if (js_poll_interrupts(ctx))
                goto exception;
            int present = JS_TryGetPropertyInt64(ctx, obj, n, &val);
            if (present < 0)
                goto exception;
            if (present) {
                if (js_strict_eq2(ctx, argv[0], val, JSStrictEqModeEnum::JS_EQ_STRICT)) {
                    ctx->FreeValue(val);
                    res = n;
                    break;
                }
                ctx->FreeValue(val);
            }
        }
    }
 done:
    ctx->FreeValue(obj);
    return ctx->NewInt64(res);

 exception:
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

JSValue js_array_lastIndexOf(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv)
{
    JSValue obj, val;
    int64_t len, n, res;
    int present;

    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    res = -1;
    if (len > 0) {
        n = len - 1;
        if (argc > 1) {
            if (JS_ToInt64Clamp(ctx, &n, argv[1], -1, len - 1, len))
                goto exception;
        }
        /* XXX: should special case fast arrays */
        for (; n >= 0; n--) {
            if (js_poll_interrupts(ctx))
                goto exception;
            present = JS_TryGetPropertyInt64(ctx, obj, n, &val);
            if (present < 0)
                goto exception;
            if (present) {
                if (js_strict_eq2(ctx, argv[0], val, JSStrictEqModeEnum::JS_EQ_STRICT)) {
                    ctx->FreeValue(val);
                    res = n;
                    break;
                }
                ctx->FreeValue(val);
            }
        }
    }
    ctx->FreeValue(obj);
    return ctx->NewInt64(res);

 exception:
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

JSValue js_array_find(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, int mode)
{
    JSValueConst func, this_arg;
    JSValueConst args[3];
    JSValue obj, val, index_val, res;
    int64_t len, k, end;
    int dir;

    index_val = JS_UNDEFINED;
    val = JS_UNDEFINED;
    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    func = argv[0];
    if (check_function(ctx, func))
        goto exception;

    this_arg = JS_UNDEFINED;
    if (argc > 1)
        this_arg = argv[1];

    k = 0;
    dir = 1;
    end = len;
    if (mode == ArrayFindLast || mode == ArrayFindLastIndex) {
        k = len - 1;
        dir = -1;
        end = -1;
    }

    // TODO(bnoordhuis) add fast path for fast arrays
    for(; k != end; k += dir) {
        if (js_poll_interrupts(ctx))
            goto exception;
        index_val = ctx->NewInt64(k);
        if (JS_IsException(index_val))
            goto exception;
        val = JS_GetPropertyValue(ctx, obj, index_val);
        if (JS_IsException(val))
            goto exception;
        args[0] = val;
        args[1] = index_val;
        args[2] = this_val;
        res = ctx->Call(func, this_arg, 3, args);
        if (JS_IsException(res))
            goto exception;
        if (JS_ToBoolFree(ctx, res)) {
            if (mode == ArrayFindIndex || mode == ArrayFindLastIndex) {
                ctx->FreeValue(val);
                ctx->FreeValue(obj);
                return index_val;
            } else {
                ctx->FreeValue(index_val);
                ctx->FreeValue(obj);
                return val;
            }
        }
        ctx->FreeValue(val);
        ctx->FreeValue(index_val);
    }
    ctx->FreeValue(obj);
    if (mode == ArrayFindIndex || mode == ArrayFindLastIndex)
        return ctx->NewInt32(-1);
    else
        return JS_UNDEFINED;

exception:
    ctx->FreeValue(index_val);
    ctx->FreeValue(val);
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

JSValue js_array_toString(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    JSValue obj, method, ret;

    obj = ctx->ToObject(this_val);
    if (JS_IsException(obj))
        return JS_EXCEPTION;
    method = ctx->GetProperty(obj, JS_ATOM_join);
    if (JS_IsException(method)) {
        ret = JS_EXCEPTION;
    } else
    if (!JS_IsFunction(ctx, method)) {
        /* Use intrinsic Object.prototype.toString */
        ctx->FreeValue(method);
        ret = js_object_toString(ctx, obj, 0, NULL);
    } else {
        ret = JS_CallFree(ctx, method, obj, 0, NULL);
    }
    ctx->FreeValue(obj);
    return ret;
}

JSValue js_array_join(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, int toLocaleString)
{
    JSValue obj, sep = JS_UNDEFINED, el;
    StringBuffer b_s, *b = &b_s;
    JSString *p = NULL;
    int64_t i, n;
    int c;

    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &n, obj))
        goto exception;

    c = ',';    /* default separator */
    if (!toLocaleString && argc > 0 && !JS_IsUndefined(argv[0])) {
        sep = ctx->ToString(argv[0]);
        if (JS_IsException(sep))
            goto exception;
        p = JS_VALUE_GET_STRING(sep);
        if (p->len == 1 && !p->is_wide_char)
            c = p->u.str8[0];
        else
            c = -1;
    }
    string_buffer_init(ctx, b, 0);

    for(i = 0; i < n; i++) {
        if (i > 0) {
            if (c >= 0) {
                string_buffer_putc8(b, c);
            } else {
                string_buffer_concat(b, p, 0, p->len);
            }
        }
        el = ctx->GetPropertyUint32(obj, i);
        if (JS_IsException(el))
            goto fail;
        if (!JS_IsNull(el) && !JS_IsUndefined(el)) {
            if (toLocaleString) {
                el = JS_ToLocaleStringFree(ctx, el, argc, argv);
            }
            if (string_buffer_concat_value_free(b, el))
                goto fail;
        }
    }
    ctx->FreeValue(sep);
    ctx->FreeValue(obj);
    return string_buffer_end(b);

fail:
    string_buffer_free(b);
    ctx->FreeValue(sep);
exception:
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

JSValue js_array_pop(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv, int shift)
{
    JSValue obj, res = JS_UNDEFINED;
    int64_t len, newLen;
    JSValue *arrp;
    uint32_t count32;

    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;
    newLen = 0;
    if (len > 0) {
        newLen = len - 1;
        /* Special case fast arrays */
        if (js_get_fast_array(ctx, obj, &arrp, &count32) && count32 == len) {
            JSObject *p = JS_VALUE_GET_OBJ(obj);
            if (shift) {
                res = arrp[0];
                memmove(arrp, arrp + 1, (count32 - 1) * sizeof(*arrp));
                p->u.array.count--;
            } else {
                res = arrp[count32 - 1];
                p->u.array.count--;
            }
        } else {
            if (shift) {
                res = JS_GetPropertyInt64(ctx, obj, 0);
                if (JS_IsException(res))
                    goto exception;
                if (JS_CopySubArray(ctx, obj, 0, 1, len - 1, +1))
                    goto exception;
            } else {
                res = JS_GetPropertyInt64(ctx, obj, newLen);
                if (JS_IsException(res))
                    goto exception;
            }
            if (JS_DeletePropertyInt64(ctx, obj, newLen, JS_PROP_THROW) < 0)
                goto exception;
        }
    }
    if (ctx->SetProperty(obj, JS_ATOM_length, ctx->NewInt64(newLen)) < 0)
        goto exception;

    ctx->FreeValue(obj);
    return res;

 exception:
    ctx->FreeValue(res);
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

JSValue js_array_push(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv, int unshift)
{
    JSValue obj;
    int i;
    int64_t len, from, newLen;

    if (likely(this_val.tag() == JS_TAG_OBJECT && !unshift)) {
        JSObject *p = JS_VALUE_GET_OBJ(this_val);
        if (likely(p->class_id == JS_CLASS_ARRAY && p->fast_array &&
                   can_extend_fast_array(p) &&
                   p->prop[0].u.value.tag() == JS_TAG_INT &&
                   p->prop[0].u.value.as_int() == p->u.array.count &&
                   (get_shape_prop(p->shape)->flags & JS_PROP_WRITABLE) != 0)) {
            /* fast case */
            uint32_t new_len;
            new_len = p->u.array.count + argc;
            if (likely(new_len <= INT32_MAX)) {
                if (unlikely(new_len > p->u.array.u1.size)) {
                    if (expand_fast_array(ctx, p, new_len))
                        return JS_EXCEPTION;
                }
                for(i = 0; i < argc; i++)
                    p->u.array.u.values[p->u.array.count + i] = ctx->DupValue(argv[i]);
                p->prop[0].u.value = ctx->NewInt32(new_len);
                p->u.array.count = new_len;
                return ctx->NewInt32(new_len);
            }
        }
    }
    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;
    newLen = len + argc;
    if (newLen > MAX_SAFE_INTEGER) {
        ctx->ThrowTypeError("Array loo long");
        goto exception;
    }
    from = len;
    if (unshift && argc > 0) {
        if (JS_CopySubArray(ctx, obj, argc, 0, len, -1))
            goto exception;
        from = 0;
    }
    for(i = 0; i < argc; i++) {
        if (ctx->SetPropertyInt64(obj, from + i,
                                ctx->DupValue(argv[i])) < 0)
            goto exception;
    }
    if (ctx->SetProperty(obj, JS_ATOM_length, ctx->NewInt64(newLen)) < 0)
        goto exception;

    ctx->FreeValue(obj);
    return ctx->NewInt64(newLen);

 exception:
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

JSValue js_array_reverse(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    JSValue obj, lval, hval;
    JSValue *arrp;
    int64_t len, l, h;
    int l_present, h_present;
    uint32_t count32;

    lval = JS_UNDEFINED;
    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    /* Special case fast arrays */
    if (js_get_fast_array(ctx, obj, &arrp, &count32) && count32 == len) {
        uint32_t ll, hh;

        if (count32 > 1) {
            for (ll = 0, hh = count32 - 1; ll < hh; ll++, hh--) {
                lval = arrp[ll];
                arrp[ll] = arrp[hh];
                arrp[hh] = lval;
            }
        }
        return obj;
    }

    for (l = 0, h = len - 1; l < h; l++, h--) {
        l_present = JS_TryGetPropertyInt64(ctx, obj, l, &lval);
        if (l_present < 0)
            goto exception;
        h_present = JS_TryGetPropertyInt64(ctx, obj, h, &hval);
        if (h_present < 0)
            goto exception;
        if (h_present) {
            if (ctx->SetPropertyInt64(obj, l, hval) < 0)
                goto exception;

            if (l_present) {
                if (ctx->SetPropertyInt64(obj, h, lval) < 0) {
                    lval = JS_UNDEFINED;
                    goto exception;
                }
                lval = JS_UNDEFINED;
            } else {
                if (JS_DeletePropertyInt64(ctx, obj, h, JS_PROP_THROW) < 0)
                    goto exception;
            }
        } else {
            if (l_present) {
                if (JS_DeletePropertyInt64(ctx, obj, l, JS_PROP_THROW) < 0)
                    goto exception;
                if (ctx->SetPropertyInt64(obj, h, lval) < 0) {
                    lval = JS_UNDEFINED;
                    goto exception;
                }
                lval = JS_UNDEFINED;
            }
        }
    }
    return obj;

 exception:
    ctx->FreeValue(lval);
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

// Note: a.toReversed() is a.slice().reverse() with the twist that a.slice()
// leaves holes in sparse arrays intact whereas a.toReversed() replaces them
// with undefined, thus in effect creating a dense array.
// Does not use Array[@@species], always returns a base Array.
JSValue js_array_toReversed(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    JSValue arr, obj, ret, *arrp, *pval;
    JSObject *p;
    int64_t i, len;
    uint32_t count32;

    ret = JS_EXCEPTION;
    arr = JS_UNDEFINED;
    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    arr = js_allocate_fast_array(ctx, len);
    if (JS_IsException(arr))
        goto exception;

    if (len > 0) {
        p = JS_VALUE_GET_OBJ(arr);

        i = len - 1;
        pval = p->u.array.u.values;
        if (js_get_fast_array(ctx, obj, &arrp, &count32) && count32 == len) {
            for (; i >= 0; i--, pval++)
                *pval = ctx->DupValue(arrp[i]);
        } else {
            // Query order is observable; test262 expects descending order.
            for (; i >= 0; i--, pval++) {
                JSValue val;
                val = JS_GetPropertyInt64(ctx, obj, i);
                if (JS_IsException(val))
                    goto exception;
                *pval = val;
            }
        }
    }

    ret = arr;
    arr = JS_UNDEFINED;

exception:
    ctx->FreeValue(arr);
    ctx->FreeValue(obj);
    return ret;
}

JSValue js_array_slice(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    JSValue obj, arr, val, ctor;
    int64_t len, start, k, final, n, count;
    int kPresent;
    JSValue *arrp;
    uint32_t count32;

    arr = JS_UNDEFINED;
    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    if (JS_ToInt64Clamp(ctx, &start, argv[0], 0, len, len))
        goto exception;

    final = len;
    if (!JS_IsUndefined(argv[1])) {
        if (JS_ToInt64Clamp(ctx, &final, argv[1], 0, len, len))
            goto exception;
    }
    count = max_int64(final - start, 0);

    ctor = JS_ArraySpeciesGetCtor(ctx, obj);
    if (JS_IsException(ctor))
        goto exception;

    final = start + count;
    if (JS_IsUndefined(ctor) &&
        js_get_fast_array(ctx, obj, &arrp, &count32) &&
        final <= count32) {
        /* fast case */
        arr = js_create_array(ctx, count, (JSValueConst *)arrp + start);
    } else {
        arr = JS_ArrayCreateFromCtor(ctx, ctor, count);
        ctx->FreeValue(ctor);
        if (JS_IsException(arr))
            goto exception;

        n = 0;
        for (k = start; k < final; k++, n++) {
            kPresent = JS_TryGetPropertyInt64(ctx, obj, k, &val);
            if (kPresent < 0)
                goto exception;
            if (kPresent) {
                if (JS_CreateDataPropertyUint32(ctx, arr, n, val, JS_PROP_THROW) < 0)
                    goto exception;
            }
        }
        if (ctx->SetProperty(arr, JS_ATOM_length, ctx->NewInt64(n)) < 0)
            goto exception;
    }
    ctx->FreeValue(obj);
    return arr;

 exception:
    ctx->FreeValue(obj);
    ctx->FreeValue(arr);
    return JS_EXCEPTION;
}

JSValue js_array_splice(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv)
{
    JSValue obj, arr, val, ctor;
    int64_t len, start, k, final, n, del_count, new_len;
    int kPresent;
    uint32_t i, item_count;
    JSObject *p;
    
    arr = JS_UNDEFINED;
    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    if (JS_ToInt64Clamp(ctx, &start, argv[0], 0, len, len))
        goto exception;

    if (argc == 0) {
        item_count = 0;
        del_count = 0;
    } else if (argc == 1) {
        item_count = 0;
        del_count = len - start;
    } else {
        item_count = argc - 2;
        if (JS_ToInt64Clamp(ctx, &del_count, argv[1], 0, len - start, 0))
            goto exception;
    }
    if (len + item_count - del_count > MAX_SAFE_INTEGER) {
        ctx->ThrowTypeError("Array loo long");
        goto exception;
    }
    final = start + del_count;
    /* warning: 'len' may be different from the actual array length
       because it may have been modified */
    new_len = len + item_count - del_count;
    
    ctor = JS_ArraySpeciesGetCtor(ctx, obj);
    if (JS_IsException(ctor))
        goto exception;

    p = (JSObject *)obj.as_ptr();
    if (JS_IsUndefined(ctor) &&
        p->class_id == JS_CLASS_ARRAY &&
        p->fast_array &&
        final <= p->u.array.count && 
        (get_shape_prop(p->shape)->flags & JS_PROP_WRITABLE) && /* writable array length */
        can_extend_fast_array(p)) {
        uint32_t count32 = p->u.array.count;
        JSValue *arrp = p->u.array.u.values;

        /* fast case */
        arr = js_create_array(ctx, del_count, (JSValueConst *)arrp + start);
        if (JS_IsException(arr))
            goto exception;
        
        if (item_count != del_count) {
            /* resize */
            uint32_t new_count32;
            new_count32 = count32 + item_count - del_count;
            if (del_count > item_count) {
                for(i = 0; i < del_count - item_count; i++)
                    ctx->FreeValue(arrp[start + item_count + i]);
                memmove(arrp + start + item_count, arrp + final,
                        (count32 - final) * sizeof(arrp[0]));
            } else {
                if (unlikely(new_count32 > p->u.array.u1.size)) {
                    if (expand_fast_array(ctx, p, new_count32))
                        goto exception;
                    arrp = p->u.array.u.values;
                }
                memmove(arrp + start + item_count, arrp + final,
                        (count32 - final) * sizeof(arrp[0]));
                for(i = 0; i < item_count - del_count; i++)
                    arrp[start + del_count + i] = JS_UNDEFINED;
            }
            p->u.array.count = new_count32;
        }
        for(i = 0; i < item_count; i++)
            set_value(ctx, &arrp[start + i], ctx->DupValue(argv[i + 2]));
    } else {
        arr = JS_ArrayCreateFromCtor(ctx, ctor, del_count);
        ctx->FreeValue(ctor);
        if (JS_IsException(arr))
            goto exception;
        
        n = 0;
        for (k = start; k < final; k++, n++) {
            kPresent = JS_TryGetPropertyInt64(ctx, obj, k, &val);
            if (kPresent < 0)
                goto exception;
            if (kPresent) {
                if (JS_CreateDataPropertyUint32(ctx, arr, n, val, JS_PROP_THROW) < 0)
                    goto exception;
            }
        }
        if (ctx->SetProperty(arr, JS_ATOM_length, ctx->NewInt64(n)) < 0)
            goto exception;
        
        if (item_count != del_count) {
            if (JS_CopySubArray(ctx, obj, start + item_count,
                                start + del_count, len - (start + del_count),
                                item_count <= del_count ? +1 : -1) < 0)
                goto exception;

            for (k = len; k-- > new_len; ) {
                if (JS_DeletePropertyInt64(ctx, obj, k, JS_PROP_THROW) < 0)
                    goto exception;
            }
        }
        for (i = 0; i < item_count; i++) {
            if (ctx->SetPropertyInt64(obj, start + i, ctx->DupValue(argv[i + 2])) < 0)
                goto exception;
        }
    }
    if (ctx->SetProperty(obj, JS_ATOM_length, ctx->NewInt64(new_len)) < 0)
        goto exception;
    ctx->FreeValue(obj);
    return arr;

 exception:
    ctx->FreeValue(obj);
    ctx->FreeValue(arr);
    return JS_EXCEPTION;
}

JSValue js_array_toSpliced(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    JSValue arr, obj, ret, *arrp, *pval, *last;
    JSObject *p;
    int64_t i, j, len, newlen, start, add, del;
    uint32_t count32;

    pval = NULL;
    last = NULL;
    ret = JS_EXCEPTION;
    arr = JS_UNDEFINED;

    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    start = 0;
    if (argc > 0)
        if (JS_ToInt64Clamp(ctx, &start, argv[0], 0, len, len))
            goto exception;

    del = 0;
    if (argc > 0)
        del = len - start;
    if (argc > 1)
        if (JS_ToInt64Clamp(ctx, &del, argv[1], 0, del, 0))
            goto exception;

    add = 0;
    if (argc > 2)
        add = argc - 2;

    newlen = len + add - del;
    if (newlen > MAX_SAFE_INTEGER) {
        ctx->ThrowTypeError("invalid array length");
        goto exception;
    }

    arr = js_allocate_fast_array(ctx, newlen);
    if (JS_IsException(arr))
        goto exception;

    if (newlen <= 0)
        goto done;

    p = JS_VALUE_GET_OBJ(arr);
    pval = &p->u.array.u.values[0];
    last = &p->u.array.u.values[newlen];

    if (js_get_fast_array(ctx, obj, &arrp, &count32) && count32 == len) {
        for (i = 0; i < start; i++, pval++)
            *pval = ctx->DupValue(arrp[i]);
        for (j = 0; j < add; j++, pval++)
            *pval = ctx->DupValue(argv[2 + j]);
        for (i += del; i < len; i++, pval++)
            *pval = ctx->DupValue(arrp[i]);
    } else {
        JSValue val;
        for (i = 0; i < start; i++, pval++) {
            val = JS_GetPropertyInt64(ctx, obj, i);
            if (JS_IsException(val))
                goto exception;
            *pval = val;
        }
        for (j = 0; j < add; j++, pval++)
            *pval = ctx->DupValue(argv[2 + j]);
        for (i += del; i < len; i++, pval++) {
            val = JS_GetPropertyInt64(ctx, obj, i);
            if (JS_IsException(val))
                goto exception;
            *pval = val;
        }
    }

    assert(pval == last);

done:
    ret = arr;
    arr = JS_UNDEFINED;

exception:
    ctx->FreeValue(arr);
    ctx->FreeValue(obj);
    return ret;
}

JSValue js_array_copyWithin(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    JSValue obj;
    int64_t len, from, to, final, count;

    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    if (JS_ToInt64Clamp(ctx, &to, argv[0], 0, len, len))
        goto exception;

    if (JS_ToInt64Clamp(ctx, &from, argv[1], 0, len, len))
        goto exception;

    final = len;
    if (argc > 2 && !JS_IsUndefined(argv[2])) {
        if (JS_ToInt64Clamp(ctx, &final, argv[2], 0, len, len))
            goto exception;
    }

    count = min_int64(final - from, len - to);

    if (JS_CopySubArray(ctx, obj, to, from, count,
                        (from < to && to < from + count) ? -1 : +1))
        goto exception;

    return obj;

 exception:
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

static int64_t JS_FlattenIntoArray(JSContext *ctx, JSValueConst target,
                                   JSValueConst source, int64_t sourceLen,
                                   int64_t targetIndex, int depth,
                                   JSValueConst mapperFunction,
                                   JSValueConst thisArg)
{
    JSValue element;
    int64_t sourceIndex, elementLen;
    int present, is_array;

    if (js_check_stack_overflow(ctx->rt, 0)) {
        ctx->ThrowStackOverflow();
        return -1;
    }

    for (sourceIndex = 0; sourceIndex < sourceLen; sourceIndex++) {
        present = JS_TryGetPropertyInt64(ctx, source, sourceIndex, &element);
        if (present < 0)
            return -1;
        if (!present)
            continue;
        if (!JS_IsUndefined(mapperFunction)) {
            JSValueConst args[3] = { element, ctx->NewInt64(sourceIndex), source };
            element = ctx->Call(mapperFunction, thisArg, 3, args);
            ctx->FreeValue((JSValue)args[0]);
            ctx->FreeValue((JSValue)args[1]);
            if (JS_IsException(element))
                return -1;
        }
        if (depth > 0) {
            is_array = ctx->IsArray(element);
            if (is_array < 0)
                goto fail;
            if (is_array) {
                if (js_get_length64(ctx, &elementLen, element) < 0)
                    goto fail;
                targetIndex = JS_FlattenIntoArray(ctx, target, element,
                                                  elementLen, targetIndex,
                                                  depth - 1,
                                                  JS_UNDEFINED, JS_UNDEFINED);
                if (targetIndex < 0)
                    goto fail;
                ctx->FreeValue(element);
                continue;
            }
        }
        if (targetIndex >= MAX_SAFE_INTEGER) {
            ctx->ThrowTypeError("Array too long");
            goto fail;
        }
        if (JS_DefinePropertyValueInt64(ctx, target, targetIndex, element,
                                        JS_PROP_C_W_E | JS_PROP_THROW) < 0)
            return -1;
        targetIndex++;
    }
    return targetIndex;

fail:
    ctx->FreeValue(element);
    return -1;
}

JSValue js_array_flatten(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv, int map)
{
    JSValue obj, arr;
    JSValueConst mapperFunction, thisArg;
    int64_t sourceLen;
    int depthNum;

    arr = JS_UNDEFINED;
    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &sourceLen, obj))
        goto exception;

    depthNum = 1;
    mapperFunction = JS_UNDEFINED;
    thisArg = JS_UNDEFINED;
    if (map) {
        mapperFunction = argv[0];
        if (argc > 1) {
            thisArg = argv[1];
        }
        if (check_function(ctx, mapperFunction))
            goto exception;
    } else {
        if (argc > 0 && !JS_IsUndefined(argv[0])) {
            if (ctx->ToInt32Sat(&depthNum, argv[0]) < 0)
                goto exception;
        }
    }
    arr = JS_ArraySpeciesCreate(ctx, obj, 0);
    if (JS_IsException(arr))
        goto exception;
    if (JS_FlattenIntoArray(ctx, arr, obj, sourceLen, 0, depthNum,
                            mapperFunction, thisArg) < 0)
        goto exception;
    ctx->FreeValue(obj);
    return arr;

exception:
    ctx->FreeValue(obj);
    ctx->FreeValue(arr);
    return JS_EXCEPTION;
}

/* Array sort */

typedef struct ValueSlot {
    JSValue val;
    JSString *str;
    int64_t pos;
} ValueSlot;

struct array_sort_context {
    JSContext *ctx;
    int exception;
    int has_method;
    JSValueConst method;
};

static int js_array_cmp_generic(const void *a, const void *b, void *opaque) {
    struct array_sort_context *psc = (struct array_sort_context *)opaque;
    JSContext *ctx = psc->ctx;
    JSValueConst argv[2];
    JSValue res;
    ValueSlot *ap = (ValueSlot *)(void *)a;
    ValueSlot *bp = (ValueSlot *)(void *)b;
    int cmp;

    if (psc->exception)
        return 0;

    if (psc->has_method) {
        argv[0] = ap->val;
        argv[1] = bp->val;
        res = ctx->Call(psc->method, JS_UNDEFINED, 2, argv);
        if (JS_IsException(res))
            goto exception;
        if (res.tag() == JS_TAG_INT) {
            int val = res.as_int();
            cmp = (val > 0) - (val < 0);
        } else {
            double val;
            if (JS_ToFloat64Free(ctx, &val, res) < 0)
                goto exception;
            cmp = (val > 0) - (val < 0);
        }
    } else {
        /* Not supposed to bypass ToString even for identical objects as
         * tested in test262/test/built-ins/Array/prototype/sort/bug_596_1.js
         */
        if (!ap->str) {
            JSValue str = ctx->ToString(ap->val);
            if (JS_IsException(str))
                goto exception;
            ap->str = JS_VALUE_GET_STRING(str);
        }
        if (!bp->str) {
            JSValue str = ctx->ToString(bp->val);
            if (JS_IsException(str))
                goto exception;
            bp->str = JS_VALUE_GET_STRING(str);
        }
        cmp = js_string_compare(ctx, ap->str, bp->str);
    }
    if (cmp != 0)
        return cmp;
    /* make sort stable: compare array offsets */
    return (ap->pos > bp->pos) - (ap->pos < bp->pos);

exception:
    psc->exception = 1;
    return 0;
}

JSValue js_array_sort(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    struct array_sort_context asc = { ctx, 0, 0, argv[0] };
    JSValue obj = JS_UNDEFINED;
    ValueSlot *array = NULL;
    size_t array_size = 0, pos = 0, n = 0;
    int64_t i, len, undefined_count = 0;
    int present;

    if (!JS_IsUndefined(asc.method)) {
        if (check_function(ctx, asc.method))
            goto exception;
        asc.has_method = 1;
    }
    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    /* XXX: should special case fast arrays */
    for (i = 0; i < len; i++) {
        if (pos >= array_size) {
            size_t new_size, slack;
            ValueSlot *new_array;
            new_size = (array_size + (array_size >> 1) + 31) & ~15;
            new_array = (ValueSlot *)ctx->ReallocArray(array, new_size, sizeof(*array), &slack);
            if (new_array == NULL)
                goto exception;
            new_size += slack;
            array = new_array;
            array_size = new_size;
        }
        present = JS_TryGetPropertyInt64(ctx, obj, i, &array[pos].val);
        if (present < 0)
            goto exception;
        if (present == 0)
            continue;
        if (JS_IsUndefined(array[pos].val)) {
            undefined_count++;
            continue;
        }
        array[pos].str = NULL;
        array[pos].pos = i;
        pos++;
    }
    rqsort(array, pos, sizeof(*array), js_array_cmp_generic, &asc);
    if (asc.exception)
        goto exception;

    /* XXX: should special case fast arrays */
    while (n < pos) {
        if (array[n].str)
            ctx->FreeValue(JS_MKPTR(JS_TAG_STRING, array[n].str));
        if (ctx->SetPropertyInt64(obj, n, array[n].val) < 0) {
            n++;
            goto exception;
        }
        n++;
    }
    ctx->Free(array);
    for (i = n; undefined_count-- > 0; i++) {
        if (ctx->SetPropertyInt64(obj, i, JS_UNDEFINED) < 0)
            goto fail;
    }
    for (; i < len; i++) {
        if (JS_DeletePropertyInt64(ctx, obj, i, JS_PROP_THROW) < 0)
            goto fail;
    }
    return obj;

exception:
    for (; n < pos; n++) {
        ctx->FreeValue(array[n].val);
        if (array[n].str)
            ctx->FreeValue(JS_MKPTR(JS_TAG_STRING, array[n].str));
    }
    ctx->Free(array);
fail:
    ctx->FreeValue(obj);
    return JS_EXCEPTION;
}

// Note: a.toSorted() is a.slice().sort() with the twist that a.slice()
// leaves holes in sparse arrays intact whereas a.toSorted() replaces them
// with undefined, thus in effect creating a dense array.
// Does not use Array[@@species], always returns a base Array.
JSValue js_array_toSorted(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    JSValue arr, obj, ret, *arrp, *pval;
    JSObject *p;
    int64_t i, len;
    uint32_t count32;
    int ok;

    ok = JS_IsUndefined(argv[0]) || JS_IsFunction(ctx, argv[0]);
    if (!ok)
        return ctx->ThrowTypeError("not a function");

    ret = JS_EXCEPTION;
    arr = JS_UNDEFINED;
    obj = ctx->ToObject(this_val);
    if (js_get_length64(ctx, &len, obj))
        goto exception;

    arr = js_allocate_fast_array(ctx, len);
    if (JS_IsException(arr))
        goto exception;

    if (len > 0) {
        p = JS_VALUE_GET_OBJ(arr);
        i = 0;
        pval = p->u.array.u.values;
        if (js_get_fast_array(ctx, obj, &arrp, &count32) && count32 == len) {
            for (; i < len; i++, pval++)
                *pval = ctx->DupValue(arrp[i]);
        } else {
            for (; i < len; i++, pval++) {
                JSValue val;
                val = JS_GetPropertyInt64(ctx, obj, i);
                if (JS_IsException(val))
                    goto exception;
                *pval = val;
            }
        }
    }

    ret = js_array_sort(ctx, arr, argc, argv);
    if (JS_IsException(ret))
        goto exception;
    ctx->FreeValue(ret);

    ret = arr;
    arr = JS_UNDEFINED;

exception:
    ctx->FreeValue(arr);
    ctx->FreeValue(obj);
    return ret;
}

void js_array_iterator_finalizer(JSRuntime *rt, JSValue val)
{
    JSObject *p = JS_VALUE_GET_OBJ(val);
    JSArrayIteratorData *it = p->u.array_iterator_data;
    if (it) {
        JS_FreeValueRT(rt, it->obj);
        rt->Free(it);
    }
}

void js_array_iterator_mark(JSRuntime *rt, JSValueConst val,
                                   JS_MarkFunc *mark_func)
{
    JSObject *p = JS_VALUE_GET_OBJ(val);
    JSArrayIteratorData *it = p->u.array_iterator_data;
    if (it) {
        JS_MarkValue(rt, it->obj, mark_func);
    }
}

JSValue js_create_array_iterator(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv, int magic)
{
    JSValue enum_obj, arr;
    JSArrayIteratorData *it;
    JSIteratorKindEnum kind;
    int class_id;

    kind = (JSIteratorKindEnum)(magic & 3);
    if (magic & 4) {
        /* string iterator case */
        arr = JS_ToStringCheckObject(ctx, this_val);
        class_id = JS_CLASS_STRING_ITERATOR;
    } else {
        arr = ctx->ToObject(this_val);
        class_id = JS_CLASS_ARRAY_ITERATOR;
    }
    if (JS_IsException(arr))
        goto fail;
    enum_obj = ctx->NewObjectClass(class_id);
    if (JS_IsException(enum_obj))
        goto fail;
    it = (JSArrayIteratorData *)ctx->Malloc(sizeof(*it));
    if (!it)
        goto fail1;
    it->obj = arr;
    it->kind = kind;
    it->idx = 0;
    JS_SetOpaque(enum_obj, it);
    return enum_obj;
 fail1:
    ctx->FreeValue(enum_obj);
 fail:
    ctx->FreeValue(arr);
    return JS_EXCEPTION;
}

JSValue js_array_iterator_next(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv,
                                      BOOL *pdone, int magic)
{
    JSArrayIteratorData *it;
    int64_t len, idx;
    JSValue val, arr;
    JSObject *p;

    it = (JSArrayIteratorData *)JS_GetOpaque2(ctx, this_val, JS_CLASS_ARRAY_ITERATOR);
    if (!it)
        goto fail1;
    
    idx = it->idx;
    arr = ctx->DupValue(it->obj);
    if (JS_IsUndefined(arr))
        goto done;
    p = JS_VALUE_GET_OBJ(arr);
    if (p->class_id >= JS_CLASS_UINT8C_ARRAY &&
        p->class_id <= JS_CLASS_FLOAT64_ARRAY) {
        if (typed_array_is_oob(p)) {
            ctx->ThrowTypeErrorArrayBufferOOB();
            goto fail;
        }
        len = p->u.array.count;
    } else {
        /* warning: can modify it->idx and it->obj */
        if (js_get_length64(ctx, &len, arr)) {
        fail:
            ctx->FreeValue(arr);
        fail1:
            *pdone = FALSE;
            return JS_EXCEPTION;
        }
    }
    if (idx >= len) {
        ctx->FreeValue(it->obj);
        it->obj = JS_UNDEFINED;
    done:
        ctx->FreeValue(arr);
        *pdone = TRUE;
        return JS_UNDEFINED;
    }
    it->idx = idx + 1;
    *pdone = FALSE;
    if (it->kind == JS_ITERATOR_KIND_KEY) {
        ctx->FreeValue(arr);
        return ctx->NewInt64(idx);
    } else {
        val = JS_GetPropertyInt64(ctx, arr, idx);
        ctx->FreeValue(arr);
        if (JS_IsException(val))
            return JS_EXCEPTION;
        if (it->kind == JS_ITERATOR_KIND_VALUE) {
            return val;
        } else {
            JSValueConst args[2];
            JSValue num, obj;
            num = ctx->NewInt64(idx);
            args[0] = num;
            args[1] = val;
            obj = js_create_array(ctx, 2, args);
            ctx->FreeValue(val);
            ctx->FreeValue(num);
            return obj;
        }
    }
}
