/*
 * QuickJS Javascript Engine
 *
 * Iterator and helpers
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* Iterator Wrap */

typedef struct JSIteratorWrapData {
    JSValue wrapped_iter;
    JSValue wrapped_next;
} JSIteratorWrapData;

static void js_iterator_wrap_finalizer(JSRuntime *rt, JSValue val)
{
    JSObject *p = JS_VALUE_GET_OBJ(val);
    JSIteratorWrapData *it = p->u.iterator_wrap_data;
    if (it) {
        JS_FreeValueRT(rt, it->wrapped_iter);
        JS_FreeValueRT(rt, it->wrapped_next);
        js_free_rt(rt, it);
    }
}

static void js_iterator_wrap_mark(JSRuntime *rt, JSValueConst val,
                                  JS_MarkFunc *mark_func)
{
    JSObject *p = JS_VALUE_GET_OBJ(val);
    JSIteratorWrapData *it = p->u.iterator_wrap_data;
    if (it) {
        JS_MarkValue(rt, it->wrapped_iter, mark_func);
        JS_MarkValue(rt, it->wrapped_next, mark_func);
    }
}

static JSValue js_iterator_wrap_next(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv,
                                     int *pdone, int magic)
{
    JSIteratorWrapData *it;
    JSValue method, ret;
    it = (JSIteratorWrapData *)JS_GetOpaque2(ctx, this_val, JS_CLASS_ITERATOR_WRAP);
    if (!it)
        return JS_EXCEPTION;
    if (magic == GEN_MAGIC_NEXT) {
        return JS_IteratorNext3(ctx, it->wrapped_iter, it->wrapped_next, 0, NULL, pdone, FALSE);
    } else {
        method = JS_GetProperty(ctx, it->wrapped_iter, JS_ATOM_return);
        if (JS_IsException(method))
            return JS_EXCEPTION;
        if (JS_IsNull(method) || JS_IsUndefined(method)) {
            *pdone = TRUE;
            return JS_UNDEFINED;
        }
        ret = JS_CallFree(ctx, method, it->wrapped_iter, 0, NULL);
        *pdone = 2;
        return ret;
    }
}

static const JSCFunctionListEntry js_iterator_wrap_proto_funcs[] = {
    JS_ITERATOR_NEXT_DEF("next", 0, js_iterator_wrap_next, GEN_MAGIC_NEXT ),
    JS_ITERATOR_NEXT_DEF("return", 0, js_iterator_wrap_next, GEN_MAGIC_RETURN ),
};

/* Iterator */

static JSValue js_iterator_constructor_getset(JSContext *ctx,
                                              JSValueConst this_val,
                                              int argc, JSValueConst *argv,
                                              int magic,
                                              JSValue *func_data)
{
    int ret;

    if (argc > 0) { // if setter
        if (!JS_IsObject(argv[0]))
            return JS_ThrowTypeErrorNotAnObject(ctx);
        ret = JS_DefinePropertyValueC(ctx, this_val, JS_ATOM_constructor,
                                      argv[0],
                                      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
        if (ret < 0)
            return JS_EXCEPTION;
        return JS_UNDEFINED;
    } else {
        return JS_DupValue(ctx, func_data[0]);
    }
}

static JSValue js_iterator_constructor(JSContext *ctx, JSValueConst new_target,
                                       int argc, JSValueConst *argv)
{
    JSObject *p;

    if (JS_TAG_OBJECT != JS_VALUE_GET_TAG(new_target))
        return JS_ThrowTypeError(ctx, "constructor requires 'new'");
    p = JS_VALUE_GET_OBJ(new_target);
    if (p->class_id == JS_CLASS_C_FUNCTION &&
        p->u.cfunc.c_function.generic == js_iterator_constructor) {
        return JS_ThrowTypeError(ctx, "abstract class not constructable");
    }
    return JS_CreateFromConstructor(ctx, new_target, JS_CLASS_ITERATOR);
}

// note: deliberately doesn't use space-saving bit fields for
// |index|, |count| and |running| because tcc miscompiles them
typedef struct JSIteratorConcatData {
    uint32_t index, count;             // elements (not pairs!) in values[] array
    BOOL running;
    JSValue iter, next, values[]; // array of (object, method) pairs
} JSIteratorConcatData;

static void js_iterator_concat_finalizer(JSRuntime *rt, JSValue val)
{
    JSObject *p = JS_VALUE_GET_OBJ(val);
    JSIteratorConcatData *it = p->u.iterator_concat_data;
    if (it) {
        JS_FreeValueRT(rt, it->iter);
        JS_FreeValueRT(rt, it->next);
        for (uint32_t i = it->index; i < it->count; i++)
            JS_FreeValueRT(rt, it->values[i]);
        js_free_rt(rt, it);
    }
}

static void js_iterator_concat_mark(JSRuntime *rt, JSValueConst val,
                                    JS_MarkFunc *mark_func)
{
    JSObject *p = JS_VALUE_GET_OBJ(val);
    JSIteratorConcatData *it = p->u.iterator_concat_data;
    if (it) {
        JS_MarkValue(rt, it->iter, mark_func);
        JS_MarkValue(rt, it->next, mark_func);
        for (uint32_t i = it->index; i < it->count; i++)
            JS_MarkValue(rt, it->values[i], mark_func);
    }
}

static JSValue js_iterator_concat_next(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv,
                                       int *pdone, int magic)
{
    JSValue item, val, ret;
    JSIteratorConcatData *it;
    int done;

    *pdone = FALSE;

    it = (JSIteratorConcatData *)JS_GetOpaque2(ctx, this_val, JS_CLASS_ITERATOR_CONCAT);
    if (!it)
        return JS_EXCEPTION;
    if (it->running)
        return JS_ThrowTypeError(ctx, "already running");
    
    if (magic == GEN_MAGIC_RETURN) {
        ret = JS_UNDEFINED;
        if (!JS_IsUndefined(it->iter)) {
            /* IteratorClose: leaves the iterator alone when it has no .return
               method and rejects a result that is not an object */
            it->running = TRUE;
            if (JS_IteratorClose(ctx, it->iter, /*is_exception_pending*/FALSE))
                ret = JS_EXCEPTION;
            it->running = FALSE;
            JS_FreeValue(ctx, it->iter);
            JS_FreeValue(ctx, it->next);
            it->iter = JS_UNDEFINED;
            it->next = JS_UNDEFINED;
        }
        while (it->index < it->count)
            JS_FreeValue(ctx, it->values[it->index++]);
        *pdone = TRUE;
        return ret;
    }
    
    it->running = TRUE;
    for(;;) {
        if (it->index >= it->count) {
            *pdone = TRUE;
            ret = JS_UNDEFINED;
            break;
        }
        if (JS_IsUndefined(it->iter)) {
            JSValue iter, next;
            iter = JS_GetIterator2(ctx, it->values[it->index + 0], it->values[it->index + 1]);
            if (JS_IsException(iter))
                goto fail;
            it->iter = iter;
            next = JS_GetProperty(ctx, iter, JS_ATOM_next);
            if (JS_IsException(next))
                goto fail;
            it->next = next;
        }
        item = JS_IteratorNext2(ctx, it->iter, it->next, 0, NULL, &done);
        if (JS_IsException(item))
            goto fail;
        if (done == 0) {
            ret = item;
            break;
        } else if (done == 2) {
            val = JS_GetProperty(ctx, item, JS_ATOM_done);
            if (JS_IsException(val)) {
                JS_FreeValue(ctx, item);
                goto fail;
            }
            done = JS_ToBoolFree(ctx, val);
            if (done)
                goto done_next;
            ret = JS_GetProperty(ctx, item, JS_ATOM_value);
            JS_FreeValue(ctx, item);
            if (JS_IsException(ret)) {
            fail:
                JS_FreeValue(ctx, it->iter);
                JS_FreeValue(ctx, it->next);
                it->iter = JS_UNDEFINED;
                it->next = JS_UNDEFINED;
                while (it->index < it->count)
                    JS_FreeValue(ctx, it->values[it->index++]);
                ret = JS_EXCEPTION;
            }
            break;
        } else {
        done_next:
            JS_FreeValue(ctx, item);
            JS_FreeValue(ctx, it->iter);
            JS_FreeValue(ctx, it->next);
            it->iter = JS_UNDEFINED;
            it->next = JS_UNDEFINED;
            JS_FreeValue(ctx, it->values[it->index + 0]);
            JS_FreeValue(ctx, it->values[it->index + 1]);
            it->index += 2;
        }
    }
    it->running = FALSE;
    return ret;
}

static JSValue js_iterator_concat(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv)
{
    JSIteratorConcatData *it;
    JSValue obj, method;

    it = (JSIteratorConcatData *)js_malloc(ctx, sizeof(*it) + 2*argc * sizeof(it->values[0]));
    if (!it)
        return JS_EXCEPTION;
    it->running = FALSE;
    it->index = 0;
    it->count = 0;
    it->iter = JS_UNDEFINED;
    it->next = JS_UNDEFINED;
    for (int i = 0; i < argc; i++) {
        JSValueConst obj = argv[i];
        if (!JS_IsObject(obj)) {
            JS_ThrowTypeErrorNotAnObject(ctx);
            goto fail;
        }
        method = JS_GetProperty(ctx, obj, JS_ATOM_Symbol_iterator);
        if (JS_IsException(method))
            goto fail;
        if (!JS_IsFunction(ctx, method)) {
            JS_ThrowTypeError(ctx, "not a function");
            JS_FreeValue(ctx, method);
            goto fail;
        }
        it->values[it->count++] = JS_DupValue(ctx, obj);
        it->values[it->count++] = method;
    }
    obj = JS_NewObjectClass(ctx, JS_CLASS_ITERATOR_CONCAT);
    if (JS_IsException(obj))
        goto fail;
    JS_SetOpaque(obj, it);
    return obj;
fail:
    for (uint32_t i = 0; i < it->count; i++)
        JS_FreeValue(ctx, it->values[i]);
    js_free(ctx, it);
    return JS_EXCEPTION;
}

/* GetIteratorFlattenable: return the iterator object and its next
   method in *pnext. */
static JSValue js_get_iterator_flattenable(JSContext *ctx, JSValueConst obj,
                                           JSValue *pnext, BOOL allow_string)
{
    JSValue method, iterator, next;

    *pnext = JS_UNDEFINED;
    if (!JS_IsObject(obj)) {
        if (!allow_string || !JS_IsString(obj)) {
            return JS_ThrowTypeErrorNotAnObject(ctx);
        }
    }
    method = JS_GetProperty(ctx, obj, JS_ATOM_Symbol_iterator);
    if (JS_IsException(method))
        return JS_EXCEPTION;
    if (JS_IsUndefined(method) || JS_IsNull(method)) {
        iterator = JS_DupValue(ctx, obj);
        JS_FreeValue(ctx, method);
    } else {
        iterator = JS_GetIterator2(ctx, obj, method);
        JS_FreeValue(ctx, method);
    }
    if (JS_IsException(iterator))
        return JS_EXCEPTION;
    next = JS_GetProperty(ctx, iterator, JS_ATOM_next);
    if (JS_IsException(next)) {
        JS_FreeValue(ctx, iterator);
        return JS_EXCEPTION;
    }
    *pnext = next;
    return iterator;
}

static JSValue js_iterator_from(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    JSValueConst obj = argv[0];
    JSValue method, iter, wrapper;
    JSIteratorWrapData *it;
    int ret;

    iter = js_get_iterator_flattenable(ctx, obj, &method, TRUE);
    if (JS_IsException(iter))
        return JS_EXCEPTION;

    wrapper = JS_UNDEFINED;

    ret = JS_OrdinaryIsInstanceOf(ctx, iter, ctx->iterator_ctor);
    if (ret < 0)
        goto fail;
    if (ret) {
        JS_FreeValue(ctx, method);
        return iter;
    }
    
    wrapper = JS_NewObjectClass(ctx, JS_CLASS_ITERATOR_WRAP);
    if (JS_IsException(wrapper))
        goto fail;
    it = (JSIteratorWrapData *)js_malloc(ctx, sizeof(*it));
    if (!it)
        goto fail;
    it->wrapped_iter = iter;
    it->wrapped_next = method;
    JS_SetOpaque(wrapper, it);
    return wrapper;

 fail:
    JS_FreeValue(ctx, method);
    JS_FreeValue(ctx, iter);
    JS_FreeValue(ctx, wrapper);
    return JS_EXCEPTION;
}

/* Iterator.zip and Iterator.zipKeyed 

   A zip iterator holds a list of Iterator Records. On each call to
   its 'next' method one value is pulled from each of the open
   iterators and the values are combined into an array (zip) or into
   an object with a null prototype (zipKeyed).  
*/

enum {
    ZIP_MODE_SHORTEST = 0,
    ZIP_MODE_LONGEST,
    ZIP_MODE_STRICT,
};

/* state of one of the zipped iterators */
enum {
    ZIP_OPEN = 0,   /* the iterator is open and must be closed */
    ZIP_CLOSED,     /* closed or completed */
    ZIP_EXHAUSTED,  /* completed: the padding value is used instead */
};

typedef struct JSIteratorZipData {
    JSValue *iters;   /* [count] iterator objects */
    JSValue *nexts;   /* [count] captured next methods */
    JSValue *padding; /* [count] padding values */
    JSAtom *keys;      /* [count] property keys or NULL */
    uint8_t *state;   /* [count] ZIP_xxx */
    int count;
    int mode;
    BOOL keyed;
    BOOL running;
    BOOL done;
    BOOL started;  /* at least one value was yielded */
} JSIteratorZipData;

static void js_iterator_zip_finalizer(JSRuntime *rt, JSValue val)
{
    JSIteratorZipData *it = JS_VALUE_GET_OBJ(val)->u.iterator_zip_data;
    int i;

    if (!it)
        return;
    for (i = 0; i < it->count; i++) {
        JS_FreeValueRT(rt, it->iters[i]);
        JS_FreeValueRT(rt, it->nexts[i]);
        JS_FreeValueRT(rt, it->padding[i]);
        if (it->keys)
            JS_FreeAtomRT(rt, it->keys[i]);
    }
    js_free_rt(rt, it->iters);
    js_free_rt(rt, it->nexts);
    js_free_rt(rt, it->padding);
    js_free_rt(rt, it->keys);
    js_free_rt(rt, it->state);
    js_free_rt(rt, it);
}

static void js_iterator_zip_mark(JSRuntime *rt, JSValueConst val,
                                 JS_MarkFunc *mark_func)
{
    JSIteratorZipData *it = JS_VALUE_GET_OBJ(val)->u.iterator_zip_data;
    int i;

    if (!it)
        return;
    for (i = 0; i < it->count; i++) {
        JS_MarkValue(rt, it->iters[i], mark_func);
        JS_MarkValue(rt, it->nexts[i], mark_func);
        JS_MarkValue(rt, it->padding[i], mark_func);
    }
}

/* Close 'count' iterators in reverse order (IteratorCloseAll). If
   'pending' is TRUE an exception is pending and it is preserved.
   Return -1 if an exception is pending after the call. */
static int zip_close_range(JSContext *ctx, JSValue *iters, int count,
                           BOOL pending)
{
    int res = pending ? -1 : 0;

    while (count > 0) {
        count--;
        if (JS_IteratorClose(ctx, iters[count], res < 0))
            res = -1;
    }
    return res;
}

/* Close all the open iterators of a zip iterator. */
static int js_iterator_zip_close_all(JSContext *ctx, JSIteratorZipData *it,
                                     BOOL pending)
{
    int i, res = pending ? -1 : 0;

    for (i = it->count - 1; i >= 0; i--) {
        if (it->state[i] != ZIP_OPEN)
            continue;
        it->state[i] = ZIP_CLOSED;
        if (JS_IteratorClose(ctx, it->iters[i], res < 0))
            res = -1;
    }
    return res;
}

static JSValue js_iterator_zip_next(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv,
                                    int *pdone, int magic)
{
    JSIteratorZipData *it;
    JSValue *results = NULL, output, ret;
    int i, k, done, open;

    *pdone = FALSE;
    it = (JSIteratorZipData *)JS_GetOpaque2(ctx, this_val, JS_CLASS_ITERATOR_ZIP);
    if (!it)
        return JS_EXCEPTION;
    if (it->running)
        return JS_ThrowTypeError(ctx, "cannot invoke a running iterator");
    if (it->done) {
        *pdone = TRUE;
        return JS_UNDEFINED;
    }

    if (magic == GEN_MAGIC_RETURN) {
        /* Iterator Helper return(): close the underlying iterators. If a
           value was yielded the iterator is in the "executing" state
           while closing them (GeneratorResumeAbrupt). */
        it->done = TRUE;
        *pdone = TRUE;
        it->running = it->started;
        if (js_iterator_zip_close_all(ctx, it, FALSE) < 0) {
            it->running = FALSE;
            return JS_EXCEPTION;
        }
        it->running = FALSE;
        return JS_UNDEFINED;
    }

    it->running = TRUE;
    if (it->count == 0) {
        it->done = TRUE;
        *pdone = TRUE;
        return JS_UNDEFINED;
    }

    while (TRUE) {
        results = (JSValue *)js_malloc_array(ctx, it->count, sizeof(*results));
        if (!results) {
            ret = JS_EXCEPTION;
            goto fail;
        }
        for (i = 0; i < it->count; i++)
            results[i] = JS_UNDEFINED;
        for (i = 0; i < it->count; i++) {
            if (it->state[i] == ZIP_EXHAUSTED) {
                results[i] = JS_DupValue(ctx, it->padding[i]);
                continue;
            }
            ret = JS_IteratorNext(ctx, it->iters[i], it->nexts[i], &done);
            if (JS_IsException(ret)) {
                it->state[i] = ZIP_CLOSED;
                goto fail;
            }
            if (!done) {
                results[i] = ret;
                continue;
            }
            JS_FreeValue(ctx, ret);
            it->state[i] = ZIP_CLOSED;
            if (it->mode == ZIP_MODE_SHORTEST) {
                /* one iterator is exhausted: close all the others */
                it->done = TRUE;
                *pdone = TRUE;
                if (js_iterator_zip_close_all(ctx, it, FALSE) < 0)
                    ret = JS_EXCEPTION;
                else
                    ret = JS_UNDEFINED;
                goto free_results;
            }
            if (it->mode == ZIP_MODE_STRICT) {
                if (i != 0) {
                    JS_ThrowTypeError(ctx,
                                       "iterators have different lengths");
                    ret = JS_EXCEPTION;
                    goto fail;
                }
                for (k = 1; k < it->count; k++) {
                    ret = JS_IteratorNext(ctx, it->iters[k], it->nexts[k], &done);
                    if (JS_IsException(ret)) {
                        it->state[k] = ZIP_CLOSED;
                        ret = JS_EXCEPTION;
                        goto fail;
                    }
                    JS_FreeValue(ctx, ret);
                    if (done) {
                        it->state[k] = ZIP_CLOSED;
                    } else {
                        JS_ThrowTypeError(ctx,
                                           "iterators have different lengths");
                        ret = JS_EXCEPTION;
                        goto fail;
                    }
                }
                /* all the iterators are exhausted */
                it->done = TRUE;
                *pdone = TRUE;
                ret = JS_UNDEFINED;
                goto free_results;
            }
            /* ZIP_MODE_LONGEST: the padding value is used if no
               iterator is left open */
            open = FALSE;
            for (k = 0; k < it->count; k++) {
                if (it->state[k] == ZIP_OPEN) {
                    open = TRUE;
                    break;
                }
            }
            if (!open) {
                it->done = TRUE;
                *pdone = TRUE;
                ret = JS_UNDEFINED;
                goto free_results;
            }
            it->state[i] = ZIP_EXHAUSTED;
            results[i] = JS_DupValue(ctx, it->padding[i]);
        }
        /* FinishResults */
        if (it->keyed) {
            output = JS_NewObjectProto(ctx, JS_NULL);
            for (i = 0; !JS_IsException(output) && i < it->count; i++) {
                int r = JS_DefinePropertyValue(ctx, output, it->keys[i],
                                               results[i], JS_PROP_C_W_E);
                results[i] = JS_UNDEFINED;
                if (r < 0) {
                    JS_FreeValue(ctx, output);
                    output = JS_EXCEPTION;
                }
            }
        } else {
            output = JS_NewArray(ctx);
            for (i = 0; !JS_IsException(output) && i < it->count; i++) {
                int r = JS_DefinePropertyValueUint32(ctx, output, i,
                                                     results[i],
                                                     JS_PROP_C_W_E);
                results[i] = JS_UNDEFINED;
                if (r < 0) {
                    JS_FreeValue(ctx, output);
                    output = JS_EXCEPTION;
                }
            }
        }
        if (JS_IsException(output)) {
            for (i = 0; i < it->count; i++)
                JS_FreeValue(ctx, results[i]);
            js_free(ctx, results);
            results = NULL;
            ret = JS_EXCEPTION;
            goto fail;
        }
        js_free(ctx, results);
        results = NULL;
        /* Yield: the caller creates the iterator result */
        it->started = TRUE;
        ret = output;
        goto done;

    free_results:
        for (i = 0; i < it->count; i++)
            JS_FreeValue(ctx, results[i]);
        js_free(ctx, results);
        results = NULL;
        if (JS_IsException(ret))
            goto fail;
        goto done;
    }

 fail:
    /* close all the open iterators, keeping the exception */
    js_iterator_zip_close_all(ctx, it, TRUE);
    if (results) {
        for (i = 0; i < it->count; i++)
            JS_FreeValue(ctx, results[i]);
        js_free(ctx, results);
    }
    ret = JS_EXCEPTION;
 done:
    it->running = FALSE;
    return ret;
}

static JSValue js_iterator_zip(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv, int keyed)
{
    JSValueConst iterables = argv[0];
    JSValueConst options = argc > 1 ? argv[1] : JS_UNDEFINED;
    JSValue mode_val = JS_UNDEFINED, paddingOption = JS_UNDEFINED;
    JSValue inputIter = JS_UNDEFINED, inputNext = JS_UNDEFINED;
    JSValue paddingIter = JS_UNDEFINED, paddingNext = JS_UNDEFINED;
    JSValue iter = JS_UNDEFINED, next = JS_UNDEFINED;
    JSValue obj = JS_UNDEFINED;
    JSValue *iters = NULL, *nexts = NULL, *padding = NULL;
    JSAtom *keys = NULL;
    JSPropertyEnum *ptab = NULL;
    JSPropertyDescriptor desc;
    JSIteratorZipData *it;
    uint8_t *state = NULL;
    int count = 0, cap = 0, mode = ZIP_MODE_SHORTEST;
    int i, close_input = 0, using_iterator, pad_count = 0;
    uint32_t plen = 0;
    
    if (!JS_IsObject(iterables))
        return JS_ThrowTypeErrorNotAnObject(ctx);
    /* GetOptionsObject */
    if (!JS_IsUndefined(options) && !JS_IsObject(options))
        return JS_ThrowTypeError(ctx, "options must be an object");

    /* mode */
    if (!JS_IsUndefined(options)) {
        mode_val = JS_GetPropertyStr(ctx, options, "mode");
        if (JS_IsException(mode_val))
            return JS_EXCEPTION;
    }
    if (JS_IsUndefined(mode_val)) {
        mode = ZIP_MODE_SHORTEST;
    } else if (JS_IsString(mode_val)) {
        const char *str = JS_ToCString(ctx, mode_val);
        JS_FreeValue(ctx, mode_val);
        if (!str)
            return JS_EXCEPTION;
        if (!strcmp(str, "shortest")) {
            mode = ZIP_MODE_SHORTEST;
        } else if (!strcmp(str, "longest")) {
            mode = ZIP_MODE_LONGEST;
        } else if (!strcmp(str, "strict")) {
            mode = ZIP_MODE_STRICT;
        } else {
            JS_FreeCString(ctx, str);
            return JS_ThrowTypeError(ctx, "invalid mode");
        }
        JS_FreeCString(ctx, str);
    } else {
        JS_FreeValue(ctx, mode_val);
        return JS_ThrowTypeError(ctx, "invalid mode");
    }

    /* padding option */
    if (mode == ZIP_MODE_LONGEST && !JS_IsUndefined(options)) {
        paddingOption = JS_GetPropertyStr(ctx, options, "padding");
        if (JS_IsException(paddingOption))
            return JS_EXCEPTION;
        if (!JS_IsUndefined(paddingOption) && !JS_IsObject(paddingOption)) {
            JS_FreeValue(ctx, paddingOption);
            return JS_ThrowTypeError(ctx, "padding must be an object");
        }
    }

    if (!keyed) {
        /* collect the iterators of the input iterable */
        inputIter = JS_GetIterator(ctx, iterables, FALSE);
        if (JS_IsException(inputIter))
            goto fail_all;
        inputNext = JS_GetProperty(ctx, inputIter, JS_ATOM_next);
        if (JS_IsException(inputNext)) {
            close_input = 1;
            goto fail_iters;
        }
        while (TRUE) {
            int done, newcap;
            JSValue *tab, item;
            uint8_t *st;

            item = JS_IteratorNext(ctx, inputIter, inputNext, &done);
            if (JS_IsException(item))
                goto fail_iters;
            if (done) {
                JS_FreeValue(ctx, item);
                break;
            }
            iter = js_get_iterator_flattenable(ctx, item, &next, FALSE);
            JS_FreeValue(ctx, item);
            if (JS_IsException(iter)) {
                close_input = 1;
                goto fail_iters;
            }
            if (count == cap) {
                newcap = cap ? cap + (cap / 2) : 4;
                tab = (JSValue *)js_realloc_array(ctx, iters, newcap, sizeof(*tab), NULL);
                if (!tab)
                    goto fail_iters;
                iters = tab;
                tab = (JSValue *)js_realloc_array(ctx, nexts, newcap, sizeof(*tab), NULL);
                if (!tab)
                    goto fail_iters;
                nexts = tab;
                st = (uint8_t *)js_realloc(ctx, state, newcap);
                if (!st)
                    goto fail_iters;
                state = st;
                cap = newcap;
            }
            iters[count] = iter;
            nexts[count] = next;
            state[count] = ZIP_OPEN;
            iter = JS_UNDEFINED;
            next = JS_UNDEFINED;
            count++;
        }
    } else {
        /* collect the own enumerable properties of iterables */
        if (JS_GetOwnPropertyNames(ctx, &ptab, &plen, iterables,
                                   JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK) < 0)
            goto fail_all;
        for (i = 0; i < plen; i++) {
            JSAtom key = ptab[i].atom;
            int r, newcap;
            JSValue *tab, value;
            JSAtom *atab;
            uint8_t *st;

            memset(&desc, 0, sizeof(desc));
            r = JS_GetOwnProperty(ctx, &desc, iterables, key);
            if (r < 0)
                goto fail_iters;
            if (r > 0) {
                int enumerable = desc.flags & JS_PROP_ENUMERABLE;
                JS_FreeValue(ctx, desc.value);
                JS_FreeValue(ctx, desc.getter);
                JS_FreeValue(ctx, desc.setter);
                if (!enumerable)
                    continue;
            }
            value = JS_GetProperty(ctx, iterables, key);
            if (JS_IsException(value))
                goto fail_iters;
            if (JS_IsUndefined(value)) {
                continue;
            }
            iter = js_get_iterator_flattenable(ctx, value, &next, FALSE);
            JS_FreeValue(ctx, value);
            if (JS_IsException(iter)) {
                goto fail_iters;
            }
            if (count == cap) {
                newcap = cap ? cap * 2 : 4;
                tab = (JSValue *)js_realloc_array(ctx, iters, newcap, sizeof(*tab), NULL);
                if (!tab)
                    goto fail_iters;
                iters = tab;
                tab = (JSValue *)js_realloc_array(ctx, nexts, newcap, sizeof(*tab), NULL);
                if (!tab)
                    goto fail_iters;
                nexts = tab;
                atab = (JSAtom *)js_realloc_array(ctx, keys, newcap, sizeof(*atab), NULL);
                if (!atab)
                    goto fail_iters;
                keys = atab;
                st = (uint8_t *)js_realloc(ctx, state, newcap);
                if (!st)
                    goto fail_iters;
                state = st;
                cap = newcap;
            }
            keys[count] = JS_DupAtom(ctx, key);
            iters[count] = iter;
            nexts[count] = next;
            state[count] = ZIP_OPEN;
            iter = JS_UNDEFINED;
            next = JS_UNDEFINED;
            count++;
        }
        JS_FreePropertyEnum(ctx, ptab, plen);
        ptab = NULL;
    }

    /* padding values */
    padding = (JSValue *)js_malloc_array(ctx, count + 1, sizeof(*padding));
    if (!padding)
        goto fail_iters;
    for (i = 0; i <= count; i++)
        padding[i] = JS_UNDEFINED;
    if (mode == ZIP_MODE_LONGEST && !JS_IsUndefined(paddingOption)) {
        if (!keyed) {
            paddingIter = JS_GetIterator(ctx, paddingOption, FALSE);
            if (JS_IsException(paddingIter))
                goto fail_iters;
            paddingNext = JS_GetProperty(ctx, paddingIter, JS_ATOM_next);
            if (JS_IsException(paddingNext))
                goto fail_iters;
            using_iterator = TRUE;
            while (pad_count < count) {
                int done;
                JSValue item;
                item = JS_IteratorNext(ctx, paddingIter, paddingNext, &done);
                if (JS_IsException(item))
                    goto fail_iters;
                if (done) {
                    JS_FreeValue(ctx, item);
                    item = JS_UNDEFINED;
                    using_iterator = FALSE;
                    break;
                }
                padding[pad_count++] = item;
            }
            if (using_iterator) {
                if (JS_IteratorClose(ctx, paddingIter, FALSE) < 0)
                    goto fail_iters;
            }
        } else {
            for (i = 0; i < count; i++) {
                JSValue value = JS_GetProperty(ctx, paddingOption, keys[i]);
                if (JS_IsException(value))
                    goto fail_iters;
                padding[pad_count++] = value;
            }
        }
    }

    /* create the iterator object */
    obj = JS_NewObjectClass(ctx, JS_CLASS_ITERATOR_ZIP);
    if (JS_IsException(obj))
        goto fail_iters;
    it = (JSIteratorZipData *)js_malloc(ctx, sizeof(*it));
    if (!it) {
        JS_FreeValue(ctx, obj);
        goto fail_iters;
    }
    it->iters = iters;
    it->nexts = nexts;
    it->padding = padding;
    it->keys = keys;
    it->state = state;
    it->count = count;
    it->mode = mode;
    it->keyed = keyed;
    it->running = FALSE;
    it->done = FALSE;
    it->started = FALSE;
    iters = NULL;
    nexts = NULL;
    padding = NULL;
    keys = NULL;
    state = NULL;
    JS_SetOpaque(obj, it);
    JS_FreeValue(ctx, inputIter);
    JS_FreeValue(ctx, inputNext);
    JS_FreeValue(ctx, paddingIter);
    JS_FreeValue(ctx, paddingNext);
    JS_FreeValue(ctx, paddingOption);
    return obj;

 fail_iters:
    /* an exception is pending: close the collected iterators */
    zip_close_range(ctx, iters, count, TRUE);
    if (close_input)
        JS_IteratorClose(ctx, inputIter, TRUE);
 fail_all:
    JS_FreeValue(ctx, iter);
    JS_FreeValue(ctx, next);
    for (i = 0; i < count; i++) {
        JS_FreeValue(ctx, iters[i]);
        JS_FreeValue(ctx, nexts[i]);
        if (keys)
            JS_FreeAtom(ctx, keys[i]);
    }
    js_free(ctx, iters);
    js_free(ctx, nexts);
    if (padding) {
        for (i = 0; i < pad_count; i++)
            JS_FreeValue(ctx, padding[i]);
        js_free(ctx, padding);
    }
    js_free(ctx, keys);
    js_free(ctx, state);
    JS_FreePropertyEnum(ctx, ptab, plen);
    JS_FreeValue(ctx, inputIter);
    JS_FreeValue(ctx, inputNext);
    JS_FreeValue(ctx, paddingIter);
    JS_FreeValue(ctx, paddingNext);
    JS_FreeValue(ctx, paddingOption);
    return JS_EXCEPTION;
}

typedef enum JSIteratorHelperKindEnum {
    JS_ITERATOR_HELPER_KIND_CHUNKS,
    JS_ITERATOR_HELPER_KIND_DROP,
    JS_ITERATOR_HELPER_KIND_EVERY,
    JS_ITERATOR_HELPER_KIND_FILTER,
    JS_ITERATOR_HELPER_KIND_FIND,
    JS_ITERATOR_HELPER_KIND_FLAT_MAP,
    JS_ITERATOR_HELPER_KIND_FOR_EACH,
    JS_ITERATOR_HELPER_KIND_MAP,
    JS_ITERATOR_HELPER_KIND_SOME,
    JS_ITERATOR_HELPER_KIND_TAKE,
    JS_ITERATOR_HELPER_KIND_WINDOWS,
} JSIteratorHelperKindEnum;

typedef struct JSIteratorHelperData {
    JSValue obj;
    JSValue next;
    JSValue func; // predicate (filter) or mapper (flatMap, map)
    JSValue inner; // innerValue (flatMap)
    JSValue inner_next; // innerValue next method (flatMap)
    JSValue *buf; // buffered values (chunks, windows)
    int64_t count; // limit (drop, take) or counter (filter, map, flatMap)
    int buf_count; // number of values in |buf|
    int buf_size; // allocated size of |buf|
    JSIteratorHelperKindEnum kind : 8;
    uint8_t executing : 1;
    uint8_t done : 1;
    uint8_t allow_partial : 1; // yield a partial final window (windows)
} JSIteratorHelperData;

static JSValue js_create_iterator_helper(JSContext *ctx, JSValueConst this_val,
                                         int argc, JSValueConst *argv, int magic)
{
    JSValueConst func;
    JSValue obj, method;
    int64_t count;
    JSIteratorHelperData *it;
    BOOL allow_partial;

    if (!JS_IsObject(this_val))
        return JS_ThrowTypeErrorNotAnObject(ctx);
    func = JS_UNDEFINED;
    count = 0;
    allow_partial = FALSE;

    switch(magic) {
    case JS_ITERATOR_HELPER_KIND_CHUNKS:
    case JS_ITERATOR_HELPER_KIND_WINDOWS:
        {
            const char *name;
            double d;
            BOOL ok;

            name = magic == JS_ITERATOR_HELPER_KIND_CHUNKS ? "chunkSize"
                                                           : "windowSize";
            // note: no coercion, the argument must be an integral number
            d = NAN;
            if (JS_IsNumber(argv[0]) && JS_ToFloat64(ctx, &d, argv[0]))
                goto fail;
            if (!isfinite(d) || trunc(d) != d) {
                JS_ThrowTypeError(ctx, "%s is not an integral number", name);
                goto fail;
            }
            if (d < 1 || d > UINT32_MAX) {
                JS_ThrowRangeError(ctx, "%s out of range", name);
                goto fail;
            }
            count = (int64_t)d;
            if (magic == JS_ITERATOR_HELPER_KIND_WINDOWS && argc > 1 &&
                !JS_IsUndefined(argv[1])) {
                ok = FALSE;
                if (JS_IsString(argv[1])) {
                    const char *str = JS_ToCString(ctx, argv[1]);
                    if (!str)
                        goto fail;
                    allow_partial = !strcmp(str, "allow-partial");
                    ok = allow_partial || !strcmp(str, "only-full");
                    JS_FreeCString(ctx, str);
                }
                if (!ok) {
                    JS_ThrowTypeError(ctx, "bad undersized option");
                    goto fail;
                }
            }
        }
        break;
    case JS_ITERATOR_HELPER_KIND_DROP:
    case JS_ITERATOR_HELPER_KIND_TAKE:
        {
            int ret;
            ret = JS_ToInt64SatF(ctx, &count, argv[0]);
            if (ret < 0)
                goto fail;
            if (ret == JS_TO_INT64_SAT_NAN || count < 0)
                goto range_error;
            if (count > MAX_SAFE_INTEGER) {
                /* XXX: not strictly compliant e.g. for 2**31-1 + 0.5 */
                if (ret != JS_TO_INT64_SAT_INF)
                    goto range_error;
                else
                    count = MAX_SAFE_INTEGER;
            }
        }
        break;
    case JS_ITERATOR_HELPER_KIND_FILTER:
    case JS_ITERATOR_HELPER_KIND_FLAT_MAP:
    case JS_ITERATOR_HELPER_KIND_MAP:
        {
            func = argv[0];
            if (check_function(ctx, func))
                goto fail;
        }
        break;
    default:
        JS_ThrowFatalError(ctx, JS_FATAL_ERROR_INTERNAL, "js_create_iterator_helper: unhandled magic");
        goto fail;
    }

    method = JS_GetProperty(ctx, this_val, JS_ATOM_next);
    if (JS_IsException(method))
        goto fail;
    obj = JS_NewObjectClass(ctx, JS_CLASS_ITERATOR_HELPER);
    if (JS_IsException(obj)) {
        JS_FreeValue(ctx, method);
        goto fail;
    }
    it = (JSIteratorHelperData *)js_malloc(ctx, sizeof(*it));
    if (!it) {
        JS_FreeValue(ctx, obj);
        JS_FreeValue(ctx, method);
        goto fail;
    }
    it->kind = (JSIteratorHelperKindEnum)magic;
    it->obj = JS_DupValue(ctx, this_val);
    it->func = JS_DupValue(ctx, func);
    it->next = method;
    it->inner = JS_UNDEFINED;
    it->inner_next = JS_UNDEFINED;
    it->buf = NULL;
    it->count = count;
    it->buf_count = 0;
    it->buf_size = 0;
    it->executing = 0;
    it->done = 0;
    it->allow_partial = allow_partial;
    JS_SetOpaque(obj, it);
    return obj;
range_error:
    JS_ThrowRangeError(ctx, "must be positive");
fail:
    JS_IteratorClose(ctx, this_val, TRUE);
    return JS_EXCEPTION;
}

static JSValue js_iterator_proto_func(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv, int magic)
{
    JSValue item, method, ret, func, index_val, r;
    JSValueConst args[2];
    int64_t idx;
    int done;

    if (!JS_IsObject(this_val))
        return JS_ThrowTypeErrorNotAnObject(ctx);
    func = JS_UNDEFINED;
    method = JS_UNDEFINED;
    
    if (check_function(ctx, argv[0]))
        goto fail;
    func = JS_DupValue(ctx, argv[0]);
    method = JS_GetProperty(ctx, this_val, JS_ATOM_next);
    if (JS_IsException(method))
        goto fail_no_close;

    r = JS_UNDEFINED;

    switch(magic) {
    case JS_ITERATOR_HELPER_KIND_EVERY:
        {
            r = JS_TRUE;
            for (idx = 0; /*empty*/; idx++) {
                item = JS_IteratorNext(ctx, this_val, method, &done);
                if (JS_IsException(item))
                    goto fail_no_close;
                if (done)
                    break;
                index_val = JS_NewInt64(ctx, idx);
                args[0] = item;
                args[1] = index_val;
                ret = JS_Call(ctx, func, JS_UNDEFINED, countof(args), args);
                JS_FreeValue(ctx, item);
                JS_FreeValue(ctx, index_val);
                if (JS_IsException(ret))
                    goto fail;
                if (!JS_ToBoolFree(ctx, ret)) {
                    if (JS_IteratorClose(ctx, this_val, FALSE) < 0)
                        r = JS_EXCEPTION;
                    else
                        r = JS_FALSE;
                    break;
                }
                index_val = JS_UNDEFINED;
                ret = JS_UNDEFINED;
                item = JS_UNDEFINED;
            }
        }
        break;
    case JS_ITERATOR_HELPER_KIND_FIND:
        {
            for (idx = 0; /*empty*/; idx++) {
                item = JS_IteratorNext(ctx, this_val, method, &done);
                if (JS_IsException(item))
                    goto fail_no_close;
                if (done)
                    break;
                index_val = JS_NewInt64(ctx, idx);
                args[0] = item;
                args[1] = index_val;
                ret = JS_Call(ctx, func, JS_UNDEFINED, countof(args), args);
                JS_FreeValue(ctx, index_val);
                if (JS_IsException(ret)) {
                    JS_FreeValue(ctx, item);
                    goto fail;
                }
                if (JS_ToBoolFree(ctx, ret)) {
                    if (JS_IteratorClose(ctx, this_val, FALSE) < 0) {
                        JS_FreeValue(ctx, item);
                        r = JS_EXCEPTION;
                    } else {
                        r = item;
                    }
                    break;
                }
                JS_FreeValue(ctx, item);
                index_val = JS_UNDEFINED;
                ret = JS_UNDEFINED;
                item = JS_UNDEFINED;
            }
        }
        break;
    case JS_ITERATOR_HELPER_KIND_FOR_EACH:
        {
            for (idx = 0; /*empty*/; idx++) {
                item = JS_IteratorNext(ctx, this_val, method, &done);
                if (JS_IsException(item))
                    goto fail_no_close;
                if (done)
                    break;
                index_val = JS_NewInt64(ctx, idx);
                args[0] = item;
                args[1] = index_val;
                ret = JS_Call(ctx, func, JS_UNDEFINED, countof(args), args);
                JS_FreeValue(ctx, item);
                JS_FreeValue(ctx, index_val);
                if (JS_IsException(ret))
                    goto fail;
                JS_FreeValue(ctx, ret);
                index_val = JS_UNDEFINED;
                ret = JS_UNDEFINED;
                item = JS_UNDEFINED;
            }
        }
        break;
    case JS_ITERATOR_HELPER_KIND_SOME:
        {
            r = JS_FALSE;
            for (idx = 0; /*empty*/; idx++) {
                item = JS_IteratorNext(ctx, this_val, method, &done);
                if (JS_IsException(item))
                    goto fail_no_close;
                if (done)
                    break;
                index_val = JS_NewInt64(ctx, idx);
                args[0] = item;
                args[1] = index_val;
                ret = JS_Call(ctx, func, JS_UNDEFINED, countof(args), args);
                JS_FreeValue(ctx, item);
                JS_FreeValue(ctx, index_val);
                if (JS_IsException(ret))
                    goto fail;
                if (JS_ToBoolFree(ctx, ret)) {
                    if (JS_IteratorClose(ctx, this_val, FALSE) < 0)
                        r = JS_EXCEPTION;
                    else
                        r = JS_TRUE;
                    break;
                }
                index_val = JS_UNDEFINED;
                ret = JS_UNDEFINED;
                item = JS_UNDEFINED;
            }
        }
        break;
    default:
        JS_ThrowFatalError(ctx, JS_FATAL_ERROR_INTERNAL, "js_iterator_proto_func: unhandled magic");
        goto fail;
    }

    JS_FreeValue(ctx, func);
    JS_FreeValue(ctx, method);
    return r;
 fail:
    JS_IteratorClose(ctx, this_val, TRUE);
 fail_no_close:
    JS_FreeValue(ctx, func);
    JS_FreeValue(ctx, method);
    return JS_EXCEPTION;
}

static JSValue js_iterator_proto_includes(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv)
{
    JSValue item, method;
    int64_t to_skip, skipped;
    double d;
    int done;

    if (!JS_IsObject(this_val))
        return JS_ThrowTypeErrorNotAnObject(ctx);

    // skippedElements is deliberately not coerced: anything that isn't an
    // integral Number (or +/-Infinity) is a TypeError, and the underlying
    // iterator is closed before the error propagates.
    to_skip = 0;
    if (argc > 1 && !JS_IsUndefined(argv[1])) {
        if (!JS_IsNumber(argv[1])) {
            JS_ThrowTypeError(ctx, "not a number");
            goto fail;
        }
        JS_ToFloat64(ctx, &d, argv[1]); // cannot fail
        if (isnan(d) || (isfinite(d) && trunc(d) != d)) {
            JS_ThrowTypeError(ctx, "not an integral number");
            goto fail;
        }
        if (d < 0 || (isfinite(d) && d > MAX_SAFE_INTEGER)) {
            JS_ThrowRangeError(ctx, "must be positive");
            goto fail;
        }
        // +Infinity means "skip everything"; use MAX_SAFE_INTEGER
        to_skip = isfinite(d) ? (int64_t)d : MAX_SAFE_INTEGER;
    }

    // Note: a failure here propagates without closing the iterator.
    method = JS_GetProperty(ctx, this_val, JS_ATOM_next);
    if (JS_IsException(method))
        return JS_EXCEPTION;

    for (skipped = 0; /*empty*/; /*empty*/) {
        item = JS_IteratorNext(ctx, this_val, method, &done);
        if (JS_IsException(item)) {
            // IteratorStepValue marks the iterator done, it does not close it.
            JS_FreeValue(ctx, method);
            return JS_EXCEPTION;
        }
        if (done) {
            JS_FreeValue(ctx, method);
            return JS_FALSE;
        }
        if (skipped < to_skip) {
            skipped++;
        } else if (js_same_value_zero(ctx, item, argv[0])) {
            JS_FreeValue(ctx, item);
            JS_FreeValue(ctx, method);
            if (JS_IteratorClose(ctx, this_val, FALSE) < 0)
                return JS_EXCEPTION;
            return JS_TRUE;
        }
        JS_FreeValue(ctx, item);
    }
fail:
    JS_IteratorClose(ctx, this_val, TRUE);
    return JS_EXCEPTION;
}

static JSValue js_iterator_proto_reduce(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv)
{
    JSValue item, method, ret, func, index_val, acc;
    JSValueConst args[3];
    int64_t idx;
    int done;

    if (!JS_IsObject(this_val))
        return JS_ThrowTypeErrorNotAnObject(ctx);
    acc = JS_UNDEFINED;
    func = JS_UNDEFINED;
    method = JS_UNDEFINED;
    if (check_function(ctx, argv[0]))
        goto exception;
    func = JS_DupValue(ctx, argv[0]);
    method = JS_GetProperty(ctx, this_val, JS_ATOM_next);
    if (JS_IsException(method))
        goto exception;
    if (argc > 1) {
        acc = JS_DupValue(ctx, argv[1]);
        idx = 0;
    } else {
        acc = JS_IteratorNext(ctx, this_val, method, &done);
        if (JS_IsException(acc))
            goto exception_no_close;
        if (done) {
            JS_ThrowTypeError(ctx, "empty iterator");
            goto exception_no_close;
        }
        idx = 1;
    }
    for (/* empty */; /*empty*/; idx++) {
        item = JS_IteratorNext(ctx, this_val, method, &done);
        if (JS_IsException(item))
            goto exception_no_close;
        if (done)
            break;
        index_val = JS_NewInt64(ctx, idx);
        args[0] = acc;
        args[1] = item;
        args[2] = index_val;
        ret = JS_Call(ctx, func, JS_UNDEFINED, countof(args), args);
        JS_FreeValue(ctx, item);
        JS_FreeValue(ctx, index_val);
        if (JS_IsException(ret))
            goto exception;
        JS_FreeValue(ctx, acc);
        acc = ret;
        index_val = JS_UNDEFINED;
        ret = JS_UNDEFINED;
        item = JS_UNDEFINED;
    }
    JS_FreeValue(ctx, func);
    JS_FreeValue(ctx, method);
    return acc;
 exception:
    JS_IteratorClose(ctx, this_val, TRUE);
 exception_no_close:
    JS_FreeValue(ctx, acc);
    JS_FreeValue(ctx, func);
    JS_FreeValue(ctx, method);
    return JS_EXCEPTION;
}

static JSValue js_iterator_proto_toArray(JSContext *ctx, JSValueConst this_val,
                                         int argc, JSValueConst *argv)
{
    JSValue item, method, result;
    int64_t idx;
    int done;

    result = JS_UNDEFINED;
    if (!JS_IsObject(this_val))
        return JS_ThrowTypeErrorNotAnObject(ctx);
    method = JS_GetProperty(ctx, this_val, JS_ATOM_next);
    if (JS_IsException(method))
        return JS_EXCEPTION;
    result = JS_NewArray(ctx);
    if (JS_IsException(result))
        goto exception;
    for (idx = 0; /*empty*/; idx++) {
        item = JS_IteratorNext(ctx, this_val, method, &done);
        if (JS_IsException(item))
            goto exception;
        if (done)
            break;
        if (JS_DefinePropertyValueInt64(ctx, result, idx, item,
                                        JS_PROP_C_W_E | JS_PROP_THROW) < 0)
            goto exception;
    }
    if (JS_SetProperty(ctx, result, JS_ATOM_length, JS_NewUint32(ctx, idx)) < 0)
        goto exception;
    JS_FreeValue(ctx, method);
    return result;
exception:
    JS_FreeValue(ctx, result);
    JS_FreeValue(ctx, method);
    return JS_EXCEPTION;
}

static JSValue js_iterator_proto_join(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv)
{
    JSValue item, method, sep = JS_UNDEFINED;
    StringBuffer b_s, *b = &b_s;
    JSString *p = NULL;
    BOOL first;
    int c, done;

    if (!JS_IsObject(this_val))
        return JS_ThrowTypeErrorNotAnObject(ctx);
    c = ',';    /* default separator */
    if (!JS_IsUndefined(argv[0])) {
        sep = JS_ToString(ctx, argv[0]);
        if (JS_IsException(sep)) {
            JS_IteratorClose(ctx, this_val, /*is_exception_pending*/TRUE);
            return JS_EXCEPTION;
        }
        p = JS_VALUE_GET_STRING(sep);
        if (p->len == 1 && !p->is_wide_char)
            c = p->u.str8[0];
        else
            c = -1;
    }
    method = JS_GetProperty(ctx, this_val, JS_ATOM_next);
    if (JS_IsException(method)) {
        JS_FreeValue(ctx, sep);
        return JS_EXCEPTION;
    }
    string_buffer_init(ctx, b, 0);
    for (first = TRUE; /*empty*/; first = FALSE) {
        item = JS_IteratorNext(ctx, this_val, method, &done);
        if (JS_IsException(item))
            goto fail;
        if (done)
            break;
        if (!first) {
            if (c >= 0)
                string_buffer_putc8(b, c);
            else
                string_buffer_concat(b, p, 0, p->len);
        }
        /* nullish values contribute the empty string */
        if (JS_IsNull(item) || JS_IsUndefined(item)) {
            JS_FreeValue(ctx, item);
            continue;
        }
        if (string_buffer_concat_value_free(b, item))
            goto close;
    }
    JS_FreeValue(ctx, method);
    JS_FreeValue(ctx, sep);
    return string_buffer_end(b);

close:
    JS_IteratorClose(ctx, this_val, /*is_exception_pending*/TRUE);
fail:
    string_buffer_free(b);
    JS_FreeValue(ctx, method);
    JS_FreeValue(ctx, sep);
    return JS_EXCEPTION;
}

static JSValue js_iterator_proto_iterator(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv)
{
    return JS_DupValue(ctx, this_val);
}

static JSValue js_async_dispose_to_undef(JSContext *ctx, JSValueConst this_val,
                                         int argc, JSValueConst *argv,
                                         int magic, JSValue *func_data);

static JSValue js_iterator_proto_dispose(JSContext *ctx, JSValueConst this_val,
                                         int argc, JSValueConst *argv)
{
    JSValue method;

    method = JS_GetProperty(ctx, this_val, JS_ATOM_return);
    if (JS_IsException(method))
        return JS_EXCEPTION;
    if (JS_IsUndefined(method) || JS_IsNull(method))
        return JS_UNDEFINED;
    return JS_CallFree(ctx, method, this_val, 0, NULL);
}

static JSValue js_async_iterator_proto_dispose(JSContext *ctx,
                                               JSValueConst this_val,
                                               int argc, JSValueConst *argv)
{
    JSValue method, ret, promise, undef_fn, then_args[1], result;
    JSValue undef = JS_UNDEFINED;

    method = JS_GetProperty(ctx, this_val, JS_ATOM_return);
    if (JS_IsException(method)) {
        JSValue exc = JS_GetException(ctx);
        JSValue p = js_promise_resolve(ctx, ctx->promise_ctor, 1, vc(&exc), 1);
        JS_FreeValue(ctx, exc);
        return p;
    }
    if (JS_IsUndefined(method) || JS_IsNull(method)) {
        return js_promise_resolve(ctx, ctx->promise_ctor, 1, vc(&undef), 0);
    }
    ret = JS_CallFree(ctx, method, this_val, 0, NULL);
    if (JS_IsException(ret)) {
        JSValue exc = JS_GetException(ctx);
        JSValue p = js_promise_resolve(ctx, ctx->promise_ctor, 1, vc(&exc), 1);
        JS_FreeValue(ctx, exc);
        return p;
    }
    /* Wrap in Promise.resolve(ret).then(() => undefined) */
    promise = js_promise_resolve(ctx, ctx->promise_ctor, 1, vc(&ret), 0);
    JS_FreeValue(ctx, ret);
    if (JS_IsException(promise))
        return promise;
    undef_fn = JS_NewCFunctionData(ctx, js_async_dispose_to_undef, 0, 0, 0,
                                   NULL);
    if (JS_IsException(undef_fn)) {
        JS_FreeValue(ctx, promise);
        return JS_EXCEPTION;
    }
    then_args[0] = undef_fn;
    result = JS_Invoke(ctx, promise, JS_ATOM_then, 1, vc(then_args));
    JS_FreeValue(ctx, undef_fn);
    JS_FreeValue(ctx, promise);
    return result;
}

static JSValue js_iterator_proto_get_toStringTag(JSContext *ctx, JSValueConst this_val)
{
    return JS_AtomToString(ctx, JS_ATOM_Iterator);
}

static JSValue js_iterator_proto_set_toStringTag(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    int res;

    if (!JS_IsObject(this_val))
        return JS_ThrowTypeErrorNotAnObject(ctx);
    if (js_same_value(ctx, this_val, ctx->class_proto[JS_CLASS_ITERATOR]))
        return JS_ThrowTypeError(ctx, "Cannot assign to read only property");
    res = JS_GetOwnProperty(ctx, NULL, this_val, JS_ATOM_Symbol_toStringTag);
    if (res < 0)
        return JS_EXCEPTION;
    if (res) {
        if (JS_SetProperty(ctx, this_val, JS_ATOM_Symbol_toStringTag, JS_DupValue(ctx, val)) < 0)
            return JS_EXCEPTION;
    } else {
        if (JS_DefinePropertyValueC(ctx, this_val, JS_ATOM_Symbol_toStringTag, val, JS_PROP_C_W_E | JS_PROP_THROW) < 0)
            return JS_EXCEPTION;
    }
    return JS_UNDEFINED;
}

/* Iterator Helper */

static void js_iterator_helper_finalizer(JSRuntime *rt, JSValue val)
{
    JSObject *p = JS_VALUE_GET_OBJ(val);
    JSIteratorHelperData *it = p->u.iterator_helper_data;
    if (it) {
        JS_FreeValueRT(rt, it->obj);
        JS_FreeValueRT(rt, it->func);
        JS_FreeValueRT(rt, it->next);
        JS_FreeValueRT(rt, it->inner);
        JS_FreeValueRT(rt, it->inner_next);
        while (it->buf_count > 0)
            JS_FreeValueRT(rt, it->buf[--it->buf_count]);
        js_free_rt(rt, it->buf);
        js_free_rt(rt, it);
    }
}

static void js_iterator_helper_mark(JSRuntime *rt, JSValueConst val,
                                   JS_MarkFunc *mark_func)
{
    JSObject *p = JS_VALUE_GET_OBJ(val);
    JSIteratorHelperData *it = p->u.iterator_helper_data;
    if (it) {
        JS_MarkValue(rt, it->obj, mark_func);
        JS_MarkValue(rt, it->func, mark_func);
        JS_MarkValue(rt, it->next, mark_func);
        JS_MarkValue(rt, it->inner, mark_func);
        JS_MarkValue(rt, it->inner_next, mark_func);
        for (int i = 0; i < it->buf_count; i++)
            JS_MarkValue(rt, it->buf[i], mark_func);
    }
}

static JSValue js_iterator_helper_next(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv,
                                      int *pdone, int magic)
{
    JSIteratorHelperData *it;
    JSValue ret;

    *pdone = FALSE;

    if (JS_VALUE_GET_TAG(this_val) != JS_TAG_OBJECT)
        return JS_ThrowTypeErrorNotAnObject(ctx);
    if (JS_VALUE_GET_OBJ(this_val)->class_id == JS_CLASS_ITERATOR_ZIP)
        return js_iterator_zip_next(ctx, this_val, argc, argv, pdone, magic);
    if (JS_VALUE_GET_OBJ(this_val)->class_id == JS_CLASS_ITERATOR_CONCAT)
        return js_iterator_concat_next(ctx, this_val, argc, argv, pdone, magic);
    
    it = (JSIteratorHelperData *)JS_GetOpaque2(ctx, this_val, JS_CLASS_ITERATOR_HELPER);
    if (!it)
        return JS_EXCEPTION;
    if (it->executing)
        return JS_ThrowTypeError(ctx, "cannot invoke a running iterator");
    if (it->done) {
        *pdone = TRUE;
        return JS_UNDEFINED;
    }

    it->executing = 1;

    if (magic == GEN_MAGIC_RETURN) {
        *pdone = TRUE;
        ret = JS_UNDEFINED;
        
        if (!JS_IsUndefined(it->inner)) {
            if (JS_IteratorClose(ctx, it->inner, FALSE))
                ret = JS_EXCEPTION;
            JS_FreeValue(ctx, it->inner);
            JS_FreeValue(ctx, it->inner_next);
            it->inner = JS_UNDEFINED;
            it->inner_next = JS_UNDEFINED;
        }
        if (JS_IteratorClose(ctx, it->obj, JS_IsException(ret)))
            ret = JS_EXCEPTION;
        it->done = TRUE;
        goto done;
    }

    switch (it->kind) {
    case JS_ITERATOR_HELPER_KIND_CHUNKS:
    case JS_ITERATOR_HELPER_KIND_WINDOWS:
        {
            BOOL windows = it->kind == JS_ITERATOR_HELPER_KIND_WINDOWS;
            JSValue item;

            for (;;) {
                item = JS_IteratorNext(ctx, it->obj, it->next, pdone);
                if (JS_IsException(item))
                    goto fail_no_close;
                if (*pdone) {
                    JS_FreeValue(ctx, item);
                    /* the underlying iterator is done: yield what's left in
                       the buffer, if anything, then stop */
                    it->done = TRUE;
                    ret = JS_UNDEFINED;
                    if (it->buf_count < 1)
                        break;
                    if (windows) {
                        /* a full window was already yielded */
                        if (!it->allow_partial || it->buf_count >= it->count)
                            break;
                        ret = js_create_array(ctx, it->buf_count, (JSValueConst *)it->buf);
                    } else {
                        ret = js_create_array_free(ctx, it->buf_count, it->buf);
                        it->buf_count = 0; // ownership transferred
                    }
                    if (JS_IsException(ret))
                        goto fail_no_close;
                    *pdone = FALSE;
                    goto done;
                }
                if (windows && it->buf_count == it->count) {
                    /* slide the window */
                    JS_FreeValue(ctx, it->buf[0]);
                    it->buf_count--;
                    memmove(it->buf, &it->buf[1],
                            it->buf_count * sizeof(*it->buf));
                }
                if (js_expand_array(ctx, &it->buf,
                                    &it->buf_size, it->buf_count + 1)) {
                    JS_FreeValue(ctx, item);
                    goto fail_no_close;
                }
                it->buf[it->buf_count++] = item;
                if (it->buf_count == it->count) {
                    if (windows) {
                        ret = js_create_array(ctx, it->buf_count, (JSValueConst *)it->buf);
                    } else {
                        ret = js_create_array_free(ctx, it->buf_count, it->buf);
                        it->buf_count = 0; // ownership transferred
                    }
                    if (JS_IsException(ret))
                        goto fail_no_close;
                    break;
                }
            }
        }
        break;
    case JS_ITERATOR_HELPER_KIND_DROP:
        {
            JSValue item;
            while (it->count > 0) {
                it->count--;
                item = JS_IteratorNext2(ctx, it->obj, it->next, 0, NULL, pdone);
                if (JS_IsException(item))
                    goto fail_no_close;
                if (*pdone == 2) {
                    JSValue done_val;
                    done_val = JS_GetProperty(ctx, item, JS_ATOM_done);
                    if (JS_IsException(done_val)) {
                        JS_FreeValue(ctx, item);
                        goto fail_no_close;
                    }
                    *pdone = JS_ToBoolFree(ctx, done_val);
                }
                JS_FreeValue(ctx, item);
                if (*pdone) {
                    ret = JS_UNDEFINED;
                    goto done_drop;
                }
            }

            item = JS_IteratorNext(ctx, it->obj, it->next, pdone);
            if (JS_IsException(item))
                goto fail_no_close;
            ret = item;
        done_drop: ;
        }
        break;
    case JS_ITERATOR_HELPER_KIND_FILTER:
        {
            JSValue item, selected, index_val;
            JSValueConst args[2];
            for(;;) {
                item = JS_IteratorNext(ctx, it->obj, it->next, pdone);
                if (JS_IsException(item))
                    goto fail_no_close;
                if (*pdone) {
                    ret = item;
                    break;
                }
                index_val = JS_NewInt64(ctx, it->count++);
                args[0] = item;
                args[1] = index_val;
                selected = JS_Call(ctx, it->func, JS_UNDEFINED, countof(args), args);
                JS_FreeValue(ctx, index_val);
                if (JS_IsException(selected)) {
                    JS_FreeValue(ctx, item);
                    goto fail;
                }
                if (JS_ToBoolFree(ctx, selected)) {
                    ret = item;
                    break;
                }
                JS_FreeValue(ctx, item);
            }
        }
        break;
    case JS_ITERATOR_HELPER_KIND_FLAT_MAP:
        {
            JSValue item, method, index_val, iter;
            JSValueConst args[2];
            for(;;) {
                if (JS_IsUndefined(it->inner)) {
                    item = JS_IteratorNext(ctx, it->obj, it->next, pdone);
                    if (JS_IsException(item))
                        goto fail_no_close;
                    if (*pdone) {
                        ret = item;
                        break;
                    }
                    index_val = JS_NewInt64(ctx, it->count++);
                    args[0] = item;
                    args[1] = index_val;
                    ret = JS_Call(ctx, it->func, JS_UNDEFINED, countof(args), args);
                    JS_FreeValue(ctx, item);
                    JS_FreeValue(ctx, index_val);
                    if (JS_IsException(ret))
                        goto fail;
                    iter = js_get_iterator_flattenable(ctx, ret, &method, FALSE);
                    JS_FreeValue(ctx, ret);
                    if (JS_IsException(iter)) {
                        goto fail;
                    }
                    it->inner = iter;
                    it->inner_next = method;
                }

                item = JS_IteratorNext(ctx, it->inner, it->inner_next, pdone);
                if (JS_IsException(item)) {
                    /* the inner iterator is only marked done, the outer one is
                       closed by the |fail| label */
                    JS_FreeValue(ctx, it->inner);
                    JS_FreeValue(ctx, it->inner_next);
                    it->inner = JS_UNDEFINED;
                    it->inner_next = JS_UNDEFINED;
                    goto fail;
                }
                if (!*pdone) {
                    ret = item;
                    break;
                }
                *pdone = FALSE; // The outer iterator must continue.
                JS_IteratorClose(ctx, it->inner, FALSE);
                JS_FreeValue(ctx, it->inner);
                JS_FreeValue(ctx, it->inner_next);
                it->inner = JS_UNDEFINED;
                it->inner_next = JS_UNDEFINED;
            }
        }
        break;
    case JS_ITERATOR_HELPER_KIND_MAP:
        {
            JSValue item, index_val;
            JSValueConst args[2];
            item = JS_IteratorNext(ctx, it->obj, it->next, pdone);
            if (JS_IsException(item))
                goto fail_no_close;
            if (*pdone) {
                ret = item;
                break;
            }
            index_val = JS_NewInt64(ctx, it->count++);
            args[0] = item;
            args[1] = index_val;
            ret = JS_Call(ctx, it->func, JS_UNDEFINED, countof(args), args);
            JS_FreeValue(ctx, index_val);
            JS_FreeValue(ctx, item);
            if (JS_IsException(ret))
                goto fail;
        }
        break;
    case JS_ITERATOR_HELPER_KIND_TAKE:
        {
            JSValue item;
            if (it->count > 0) {
                it->count--;
                item = JS_IteratorNext(ctx, it->obj, it->next, pdone);
                if (JS_IsException(item))
                    goto fail_no_close;
                ret = item;
            } else {
                *pdone = TRUE;
                if (JS_IteratorClose(ctx, it->obj, FALSE))
                    ret = JS_EXCEPTION;
                else
                    ret = JS_UNDEFINED;
            }
        }
        break;
    default:
        JS_ThrowFatalError(ctx, JS_FATAL_ERROR_INTERNAL, "js_iterator_helper_next: unhandled magic");
        goto fail;
    }

    it->done = *pdone;
 done:
    it->executing = 0;
    if (it->done && it->buf) {
        while (it->buf_count > 0)
            JS_FreeValue(ctx, it->buf[--it->buf_count]);
        js_free(ctx, it->buf);
        it->buf = NULL;
        it->buf_size = 0;
    }
    return ret;
 fail:
    /* close the iterator object, preserving pending exception */
    JS_IteratorClose(ctx, it->obj, TRUE);
 fail_no_close:
    ret = JS_EXCEPTION;
    it->done = TRUE;
    goto done;
}

static const JSCFunctionListEntry js_iterator_funcs[] = {
    JS_CFUNC_DEF("concat", 0, js_iterator_concat ),
    JS_CFUNC_DEF("from", 1, js_iterator_from ),
    JS_CFUNC_MAGIC_DEF("zip", 1, js_iterator_zip, 0 ),
    JS_CFUNC_MAGIC_DEF("zipKeyed", 1, js_iterator_zip, 1 ),
};

static const JSCFunctionListEntry js_iterator_proto_funcs[] = {
    JS_CFUNC_MAGIC_DEF("chunks", 1, js_create_iterator_helper, JS_ITERATOR_HELPER_KIND_CHUNKS ),
    JS_CFUNC_MAGIC_DEF("drop", 1, js_create_iterator_helper, JS_ITERATOR_HELPER_KIND_DROP ),
    JS_CFUNC_MAGIC_DEF("filter", 1, js_create_iterator_helper, JS_ITERATOR_HELPER_KIND_FILTER ),
    JS_CFUNC_MAGIC_DEF("flatMap", 1, js_create_iterator_helper, JS_ITERATOR_HELPER_KIND_FLAT_MAP ),
    JS_CFUNC_MAGIC_DEF("map", 1, js_create_iterator_helper, JS_ITERATOR_HELPER_KIND_MAP ),
    JS_CFUNC_MAGIC_DEF("take", 1, js_create_iterator_helper, JS_ITERATOR_HELPER_KIND_TAKE ),
    JS_CFUNC_MAGIC_DEF("windows", 1, js_create_iterator_helper, JS_ITERATOR_HELPER_KIND_WINDOWS ),
    JS_CFUNC_MAGIC_DEF("every", 1, js_iterator_proto_func, JS_ITERATOR_HELPER_KIND_EVERY ),
    JS_CFUNC_MAGIC_DEF("find", 1, js_iterator_proto_func, JS_ITERATOR_HELPER_KIND_FIND),
    JS_CFUNC_MAGIC_DEF("forEach", 1, js_iterator_proto_func, JS_ITERATOR_HELPER_KIND_FOR_EACH ),
    JS_CFUNC_MAGIC_DEF("some", 1, js_iterator_proto_func, JS_ITERATOR_HELPER_KIND_SOME ),
    JS_CFUNC_DEF("includes", 1, js_iterator_proto_includes ),
    JS_CFUNC_DEF("join", 1, js_iterator_proto_join ),
    JS_CFUNC_DEF("reduce", 1, js_iterator_proto_reduce ),
    JS_CFUNC_DEF("toArray", 0, js_iterator_proto_toArray ),
    JS_CFUNC_DEF("[Symbol.dispose]", 0, js_iterator_proto_dispose ),
    JS_CFUNC_DEF("[Symbol.iterator]", 0, js_iterator_proto_iterator ),
    JS_CGETSET_DEF("[Symbol.toStringTag]", js_iterator_proto_get_toStringTag, js_iterator_proto_set_toStringTag),
};

static const JSCFunctionListEntry js_iterator_helper_proto_funcs[] = {
    JS_ITERATOR_NEXT_DEF("next", 0, js_iterator_helper_next, GEN_MAGIC_NEXT ),
    JS_ITERATOR_NEXT_DEF("return", 0, js_iterator_helper_next, GEN_MAGIC_RETURN ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Iterator Helper", JS_PROP_CONFIGURABLE ),
};

static const JSCFunctionListEntry js_array_unscopables_funcs[] = {
    JS_PROP_BOOL_DEF("at", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("copyWithin", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("entries", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("fill", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("find", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("findIndex", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("findLast", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("findLastIndex", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("flat", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("flatMap", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("includes", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("keys", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("toReversed", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("toSorted", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("toSpliced", TRUE, JS_PROP_C_W_E),
    JS_PROP_BOOL_DEF("values", TRUE, JS_PROP_C_W_E),
};

static const JSCFunctionListEntry js_array_proto_funcs[] = {
    JS_CFUNC_DEF("at", 1, js_array_at ),
    JS_CFUNC_DEF("with", 2, js_array_with ),
    JS_CFUNC_DEF("concat", 1, js_array_concat ),
    JS_CFUNC_MAGIC_DEF("every", 1, js_array_every, special_every ),
    JS_CFUNC_MAGIC_DEF("some", 1, js_array_every, special_some ),
    JS_CFUNC_MAGIC_DEF("forEach", 1, js_array_every, special_forEach ),
    JS_CFUNC_MAGIC_DEF("map", 1, js_array_every, special_map ),
    JS_CFUNC_MAGIC_DEF("filter", 1, js_array_every, special_filter ),
    JS_CFUNC_MAGIC_DEF("reduce", 1, js_array_reduce, special_reduce ),
    JS_CFUNC_MAGIC_DEF("reduceRight", 1, js_array_reduce, special_reduceRight ),
    JS_CFUNC_DEF("fill", 1, js_array_fill ),
    JS_CFUNC_MAGIC_DEF("find", 1, js_array_find, ArrayFind ),
    JS_CFUNC_MAGIC_DEF("findIndex", 1, js_array_find, ArrayFindIndex ),
    JS_CFUNC_MAGIC_DEF("findLast", 1, js_array_find, ArrayFindLast ),
    JS_CFUNC_MAGIC_DEF("findLastIndex", 1, js_array_find, ArrayFindLastIndex ),
    JS_CFUNC_DEF("indexOf", 1, js_array_indexOf ),
    JS_CFUNC_DEF("lastIndexOf", 1, js_array_lastIndexOf ),
    JS_CFUNC_DEF("includes", 1, js_array_includes ),
    JS_CFUNC_MAGIC_DEF("join", 1, js_array_join, 0 ),
    JS_CFUNC_DEF("toString", 0, js_array_toString ),
    JS_CFUNC_MAGIC_DEF("toLocaleString", 0, js_array_join, 1 ),
    JS_CFUNC_MAGIC_DEF("pop", 0, js_array_pop, 0 ),
    JS_CFUNC_MAGIC_DEF("push", 1, js_array_push, 0 ),
    JS_CFUNC_MAGIC_DEF("shift", 0, js_array_pop, 1 ),
    JS_CFUNC_MAGIC_DEF("unshift", 1, js_array_push, 1 ),
    JS_CFUNC_DEF("reverse", 0, js_array_reverse ),
    JS_CFUNC_DEF("toReversed", 0, js_array_toReversed ),
    JS_CFUNC_DEF("sort", 1, js_array_sort ),
    JS_CFUNC_DEF("toSorted", 1, js_array_toSorted ),
    JS_CFUNC_DEF("slice", 2, js_array_slice ),
    JS_CFUNC_DEF("splice", 2, js_array_splice ),
    JS_CFUNC_DEF("toSpliced", 2, js_array_toSpliced ),
    JS_CFUNC_DEF("copyWithin", 2, js_array_copyWithin ),
    JS_CFUNC_MAGIC_DEF("flatMap", 1, js_array_flatten, 1 ),
    JS_CFUNC_MAGIC_DEF("flat", 0, js_array_flatten, 0 ),
    JS_CFUNC_MAGIC_DEF("values", 0, js_create_array_iterator, JS_ITERATOR_KIND_VALUE ),
    JS_ALIAS_DEF("[Symbol.iterator]", "values" ),
    JS_CFUNC_MAGIC_DEF("keys", 0, js_create_array_iterator, JS_ITERATOR_KIND_KEY ),
    JS_CFUNC_MAGIC_DEF("entries", 0, js_create_array_iterator, JS_ITERATOR_KIND_KEY_AND_VALUE ),
    JS_OBJECT_DEF("[Symbol.unscopables]", js_array_unscopables_funcs, countof(js_array_unscopables_funcs), JS_PROP_CONFIGURABLE ),
};

static const JSCFunctionListEntry js_array_iterator_proto_funcs[] = {
    JS_ITERATOR_NEXT_DEF("next", 0, js_array_iterator_next, 0 ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Array Iterator", JS_PROP_CONFIGURABLE ),
};
