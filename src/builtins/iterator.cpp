/*
 * QuickJS Javascript Engine
 *
 * Iterator and helpers
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* Iterator Wrap */

void jsIteratorWrapFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSIteratorWrapData *it = p->u.iteratorWrapData;
    if (it) {
        runtime->FreeValue(it->wrappedIterator);
        runtime->FreeValue(it->wrappedNext);
        runtime->Free(it);
    }
}

void jsIteratorWrapMark(JSRuntime *runtime, JSValueConst value,
                                  JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSIteratorWrapData *it = p->u.iteratorWrapData;
    if (it) {
        runtime->MarkValue(it->wrappedIterator, markFunction);
        runtime->MarkValue(it->wrappedNext, markFunction);
    }
}

static JSValue jsIteratorWrapNext(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues,
                                     int *pdone, int magic)
{
    JSIteratorWrapData *it;
    JSValue method, returnValue;
    it = (JSIteratorWrapData *)context->GetOpaque2(thisValue, JS_CLASS_ITERATOR_WRAP);
    if (!it)
        return JS_EXCEPTION;
    if (magic == GEN_MAGIC_NEXT) {
        return JS_IteratorNext3(context, it->wrappedIterator, it->wrappedNext, 0, NULL, pdone, FALSE);
    } else {
        method = context->GetProperty(it->wrappedIterator, JS_ATOM_return);
        if (JS_IsException(method))
            return JS_EXCEPTION;
        if (JS_IsNull(method) || JS_IsUndefined(method)) {
            *pdone = TRUE;
            return JS_UNDEFINED;
        }
        returnValue = JS_CallFree(context, method, it->wrappedIterator, 0, NULL);
        *pdone = 2;
        return returnValue;
    }
}

const JSCFunctionListEntry jsIteratorWrapPrototypeFunctions[] = {
    JS_ITERATOR_NEXT_DEF("next", 0, jsIteratorWrapNext, GEN_MAGIC_NEXT ),
    JS_ITERATOR_NEXT_DEF("return", 0, jsIteratorWrapNext, GEN_MAGIC_RETURN ),
};

/* Iterator */

JSValue jsIteratorConstructorGetset(JSContext *context,
                                              JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues,
                                              int magic,
                                              JSValue *functionData)
{
    int returnValue;

    if (argumentCount > 0) { // if setter
        if (!JS_IsObject(argumentValues[0]))
            return context->ThrowTypeErrorNotAnObject();
        returnValue = JS_DefinePropertyValueC(context, thisValue, JS_ATOM_constructor,
                                      argumentValues[0],
                                      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
        if (returnValue < 0)
            return JS_EXCEPTION;
        return JS_UNDEFINED;
    } else {
        return context->DupValue(functionData[0]);
    }
}

JSValue jsIteratorConstructor(JSContext *context, JSValueConst new_target,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSObject *p;

    if (JS_TAG_OBJECT != new_target.tag())
        return context->ThrowTypeError("constructor requires 'new'");
    p = JS_VALUE_GET_OBJ(new_target);
    if (p->class_id == JS_CLASS_C_FUNCTION &&
        p->u.cfunc.cFunction.generic == jsIteratorConstructor) {
        return context->ThrowTypeError("abstract class not constructable");
    }
    return context->CreateFromConstructor(new_target, JS_CLASS_ITERATOR);
}

// note: deliberately doesn't use space-saving bit fields for
// |index|, |count| and |running| because tcc miscompiles them
void jsIteratorConcatFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSIteratorConcatData *it = p->u.iteratorConcatData;
    if (it) {
        runtime->FreeValue(it->iterator);
        runtime->FreeValue(it->next);
        for (uint32_t i = it->index; i < it->count; i++)
            runtime->FreeValue(it->values[i]);
        runtime->Free(it);
    }
}

void jsIteratorConcatMark(JSRuntime *runtime, JSValueConst value,
                                    JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSIteratorConcatData *it = p->u.iteratorConcatData;
    if (it) {
        runtime->MarkValue(it->iterator, markFunction);
        runtime->MarkValue(it->next, markFunction);
        for (uint32_t i = it->index; i < it->count; i++)
            runtime->MarkValue(it->values[i], markFunction);
    }
}

static JSValue jsIteratorConcatNext(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues,
                                       int *pdone, int magic)
{
    JSValue item, value, returnValue;
    JSIteratorConcatData *it;
    int done;

    *pdone = FALSE;

    it = (JSIteratorConcatData *)context->GetOpaque2(thisValue, JS_CLASS_ITERATOR_CONCAT);
    if (!it)
        return JS_EXCEPTION;
    if (it->running)
        return context->ThrowTypeError("already running");
    
    if (magic == GEN_MAGIC_RETURN) {
        returnValue = JS_UNDEFINED;
        if (!JS_IsUndefined(it->iterator)) {
            /* IteratorClose: leaves the iterator alone when it has no .return
               method and rejects a result that is not an object */
            it->running = TRUE;
            if (context->IteratorClose(it->iterator, /*is_exception_pending*/FALSE))
                returnValue = JS_EXCEPTION;
            it->running = FALSE;
            context->FreeValue(it->iterator);
            context->FreeValue(it->next);
            it->iterator = JS_UNDEFINED;
            it->next = JS_UNDEFINED;
        }
        while (it->index < it->count)
            context->FreeValue(it->values[it->index++]);
        *pdone = TRUE;
        return returnValue;
    }
    
    it->running = TRUE;
    for(;;) {
        if (it->index >= it->count) {
            *pdone = TRUE;
            returnValue = JS_UNDEFINED;
            break;
        }
        if (JS_IsUndefined(it->iterator)) {
            JSValue iterator, next;
            iterator = JS_GetIterator2(context, it->values[it->index + 0], it->values[it->index + 1]);
            if (JS_IsException(iterator))
                goto fail;
            it->iterator = iterator;
            next = context->GetProperty(iterator, JS_ATOM_next);
            if (JS_IsException(next))
                goto fail;
            it->next = next;
        }
        item = JS_IteratorNext2(context, it->iterator, it->next, 0, NULL, &done);
        if (JS_IsException(item))
            goto fail;
        if (done == 0) {
            returnValue = item;
            break;
        } else if (done == 2) {
            value = context->GetProperty(item, JS_ATOM_done);
            if (JS_IsException(value)) {
                context->FreeValue(item);
                goto fail;
            }
            done = JS_ToBoolFree(context, value);
            if (done)
                goto doneNext;
            returnValue = context->GetProperty(item, JS_ATOM_value);
            context->FreeValue(item);
            if (JS_IsException(returnValue)) {
            fail:
                context->FreeValue(it->iterator);
                context->FreeValue(it->next);
                it->iterator = JS_UNDEFINED;
                it->next = JS_UNDEFINED;
                while (it->index < it->count)
                    context->FreeValue(it->values[it->index++]);
                returnValue = JS_EXCEPTION;
            }
            break;
        } else {
        doneNext:
            context->FreeValue(item);
            context->FreeValue(it->iterator);
            context->FreeValue(it->next);
            it->iterator = JS_UNDEFINED;
            it->next = JS_UNDEFINED;
            context->FreeValue(it->values[it->index + 0]);
            context->FreeValue(it->values[it->index + 1]);
            it->index += 2;
        }
    }
    it->running = FALSE;
    return returnValue;
}

static JSValue jsIteratorConcat(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    JSIteratorConcatData *it;
    JSValue object, method;

    it = (JSIteratorConcatData *)context->Malloc(jsFlexSize(sizeof(*it), 2 * (size_t)argumentCount, sizeof(it->values[0])));
    if (!it)
        return JS_EXCEPTION;
    it->running = FALSE;
    it->index = 0;
    it->count = 0;
    it->iterator = JS_UNDEFINED;
    it->next = JS_UNDEFINED;
    for (int i = 0; i < argumentCount; i++) {
        JSValueConst object = argumentValues[i];
        if (!JS_IsObject(object)) {
            context->ThrowTypeErrorNotAnObject();
            goto fail;
        }
        method = context->GetProperty(object, JS_ATOM_Symbol_iterator);
        if (JS_IsException(method))
            goto fail;
        if (!JS_IsFunction(context, method)) {
            context->ThrowTypeError("not a function");
            context->FreeValue(method);
            goto fail;
        }
        it->values[it->count++] = context->DupValue(object);
        it->values[it->count++] = method;
    }
    object = context->NewObjectClass(JS_CLASS_ITERATOR_CONCAT);
    if (JS_IsException(object))
        goto fail;
    JS_SetOpaque(object, it);
    return object;
fail:
    for (uint32_t i = 0; i < it->count; i++)
        context->FreeValue(it->values[i]);
    context->Free(it);
    return JS_EXCEPTION;
}

/* GetIteratorFlattenable: return the iterator object and its next
   method in *pnext. */
static JSValue jsGetIteratorFlattenable(JSContext *context, JSValueConst object,
                                           JSValue *pnext, BOOL allowString)
{
    JSValue method, iterator, next;

    *pnext = JS_UNDEFINED;
    if (!JS_IsObject(object)) {
        if (!allowString || !JS_IsString(object)) {
            return context->ThrowTypeErrorNotAnObject();
        }
    }
    method = context->GetProperty(object, JS_ATOM_Symbol_iterator);
    if (JS_IsException(method))
        return JS_EXCEPTION;
    if (JS_IsUndefined(method) || JS_IsNull(method)) {
        iterator = context->DupValue(object);
        context->FreeValue(method);
    } else {
        iterator = JS_GetIterator2(context, object, method);
        context->FreeValue(method);
    }
    if (JS_IsException(iterator))
        return JS_EXCEPTION;
    next = context->GetProperty(iterator, JS_ATOM_next);
    if (JS_IsException(next)) {
        context->FreeValue(iterator);
        return JS_EXCEPTION;
    }
    *pnext = next;
    return iterator;
}

static JSValue jsIteratorFrom(JSContext *context, JSValueConst thisValue,
                                int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst object = argumentValues[0];
    JSValue method, iterator, wrapper;
    JSIteratorWrapData *it;
    int returnValue;

    iterator = jsGetIteratorFlattenable(context, object, &method, TRUE);
    if (JS_IsException(iterator))
        return JS_EXCEPTION;

    wrapper = JS_UNDEFINED;

    returnValue = context->OrdinaryIsInstanceOf(iterator, context->iteratorConstructor);
    if (returnValue < 0)
        goto fail;
    if (returnValue) {
        context->FreeValue(method);
        return iterator;
    }
    
    wrapper = context->NewObjectClass(JS_CLASS_ITERATOR_WRAP);
    if (JS_IsException(wrapper))
        goto fail;
    it = (JSIteratorWrapData *)context->Malloc(sizeof(*it));
    if (!it)
        goto fail;
    it->wrappedIterator = iterator;
    it->wrappedNext = method;
    JS_SetOpaque(wrapper, it);
    return wrapper;

 fail:
    context->FreeValue(method);
    context->FreeValue(iterator);
    context->FreeValue(wrapper);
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

void jsIteratorZipFinalizer(JSRuntime *runtime, JSValue value)
{
    JSIteratorZipData *it = JS_VALUE_GET_OBJ(value)->u.iteratorZipData;
    int i;

    if (!it)
        return;
    for (i = 0; i < it->count; i++) {
        runtime->FreeValue(it->iters[i]);
        runtime->FreeValue(it->nexts[i]);
        runtime->FreeValue(it->padding[i]);
        if (it->keys)
            runtime->FreeAtom(it->keys[i]);
    }
    runtime->Free(it->iters);
    runtime->Free(it->nexts);
    runtime->Free(it->padding);
    runtime->Free(it->keys);
    runtime->Free(it->state);
    runtime->Free(it);
}

void jsIteratorZipMark(JSRuntime *runtime, JSValueConst value,
                                 JS_MarkFunc *markFunction)
{
    JSIteratorZipData *it = JS_VALUE_GET_OBJ(value)->u.iteratorZipData;
    int i;

    if (!it)
        return;
    for (i = 0; i < it->count; i++) {
        runtime->MarkValue(it->iters[i], markFunction);
        runtime->MarkValue(it->nexts[i], markFunction);
        runtime->MarkValue(it->padding[i], markFunction);
    }
}

/* Close 'count' iterators in reverse order (IteratorCloseAll). If
   'pending' is TRUE an exception is pending and it is preserved.
   Return -1 if an exception is pending after the call. */
static int zipCloseRange(JSContext *context, JSValue *iters, int count,
                           BOOL pending)
{
    int result = pending ? -1 : 0;

    while (count > 0) {
        count--;
        if (context->IteratorClose(iters[count], result < 0))
            result = -1;
    }
    return result;
}

/* Close all the open iterators of a zip iterator. */
static int jsIteratorZipCloseAll(JSContext *context, JSIteratorZipData *it,
                                     BOOL pending)
{
    int i, result = pending ? -1 : 0;

    for (i = it->count - 1; i >= 0; i--) {
        if (it->state[i] != ZIP_OPEN)
            continue;
        it->state[i] = ZIP_CLOSED;
        if (context->IteratorClose(it->iters[i], result < 0))
            result = -1;
    }
    return result;
}

static JSValue jsIteratorZipNext(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues,
                                    int *pdone, int magic)
{
    JSIteratorZipData *it;
    JSValue *results = NULL, output, returnValue;
    int i, k, done, open;

    *pdone = FALSE;
    it = (JSIteratorZipData *)context->GetOpaque2(thisValue, JS_CLASS_ITERATOR_ZIP);
    if (!it)
        return JS_EXCEPTION;
    if (it->running)
        return context->ThrowTypeError("cannot invoke a running iterator");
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
        if (jsIteratorZipCloseAll(context, it, FALSE) < 0) {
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
        results = (JSValue *)context->MallocArray(it->count, sizeof(*results));
        if (!results) {
            returnValue = JS_EXCEPTION;
            goto fail;
        }
        for (i = 0; i < it->count; i++)
            results[i] = JS_UNDEFINED;
        for (i = 0; i < it->count; i++) {
            if (it->state[i] == ZIP_EXHAUSTED) {
                results[i] = context->DupValue(it->padding[i]);
                continue;
            }
            returnValue = context->IteratorNext(it->iters[i], it->nexts[i], &done);
            if (JS_IsException(returnValue)) {
                it->state[i] = ZIP_CLOSED;
                goto fail;
            }
            if (!done) {
                results[i] = returnValue;
                continue;
            }
            context->FreeValue(returnValue);
            it->state[i] = ZIP_CLOSED;
            if (it->mode == ZIP_MODE_SHORTEST) {
                /* one iterator is exhausted: close all the others */
                it->done = TRUE;
                *pdone = TRUE;
                if (jsIteratorZipCloseAll(context, it, FALSE) < 0)
                    returnValue = JS_EXCEPTION;
                else
                    returnValue = JS_UNDEFINED;
                goto freeResults;
            }
            if (it->mode == ZIP_MODE_STRICT) {
                if (i != 0) {
                    context->ThrowTypeError("iterators have different lengths");
                    returnValue = JS_EXCEPTION;
                    goto fail;
                }
                for (k = 1; k < it->count; k++) {
                    returnValue = context->IteratorNext(it->iters[k], it->nexts[k], &done);
                    if (JS_IsException(returnValue)) {
                        it->state[k] = ZIP_CLOSED;
                        returnValue = JS_EXCEPTION;
                        goto fail;
                    }
                    context->FreeValue(returnValue);
                    if (done) {
                        it->state[k] = ZIP_CLOSED;
                    } else {
                        context->ThrowTypeError("iterators have different lengths");
                        returnValue = JS_EXCEPTION;
                        goto fail;
                    }
                }
                /* all the iterators are exhausted */
                it->done = TRUE;
                *pdone = TRUE;
                returnValue = JS_UNDEFINED;
                goto freeResults;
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
                returnValue = JS_UNDEFINED;
                goto freeResults;
            }
            it->state[i] = ZIP_EXHAUSTED;
            results[i] = context->DupValue(it->padding[i]);
        }
        /* FinishResults */
        if (it->keyed) {
            output = context->NewObjectProto(JS_NULL);
            for (i = 0; !JS_IsException(output) && i < it->count; i++) {
                int r = context->DefinePropertyValue(output, it->keys[i],
                                               results[i], JS_PROP_C_W_E);
                results[i] = JS_UNDEFINED;
                if (r < 0) {
                    context->FreeValue(output);
                    output = JS_EXCEPTION;
                }
            }
        } else {
            output = context->NewArray();
            for (i = 0; !JS_IsException(output) && i < it->count; i++) {
                int r = context->DefinePropertyValueUint32(output, i,
                                                     results[i],
                                                     JS_PROP_C_W_E);
                results[i] = JS_UNDEFINED;
                if (r < 0) {
                    context->FreeValue(output);
                    output = JS_EXCEPTION;
                }
            }
        }
        if (JS_IsException(output)) {
            for (i = 0; i < it->count; i++)
                context->FreeValue(results[i]);
            context->Free(results);
            results = NULL;
            returnValue = JS_EXCEPTION;
            goto fail;
        }
        context->Free(results);
        results = NULL;
        /* Yield: the caller creates the iterator result */
        it->started = TRUE;
        returnValue = output;
        goto done;

    freeResults:
        for (i = 0; i < it->count; i++)
            context->FreeValue(results[i]);
        context->Free(results);
        results = NULL;
        if (JS_IsException(returnValue))
            goto fail;
        goto done;
    }

 fail:
    /* close all the open iterators, keeping the exception */
    jsIteratorZipCloseAll(context, it, TRUE);
    if (results) {
        for (i = 0; i < it->count; i++)
            context->FreeValue(results[i]);
        context->Free(results);
    }
    returnValue = JS_EXCEPTION;
 done:
    it->running = FALSE;
    return returnValue;
}

static JSValue jsIteratorZip(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues, int keyed)
{
    JSValueConst iterables = argumentValues[0];
    JSValueConst options = argumentCount > 1 ? argumentValues[1] : JS_UNDEFINED;
    JSValue modeValue = JS_UNDEFINED, paddingOption = JS_UNDEFINED;
    JSValue inputIter = JS_UNDEFINED, inputNext = JS_UNDEFINED;
    JSValue paddingIter = JS_UNDEFINED, paddingNext = JS_UNDEFINED;
    JSValue iterator = JS_UNDEFINED, next = JS_UNDEFINED;
    JSValue object = JS_UNDEFINED;
    JSValue *iters = NULL, *nexts = NULL, *padding = NULL;
    JSAtom *keys = NULL;
    JSPropertyEnum *ptab = NULL;
    JSPropertyDescriptor descriptor;
    JSIteratorZipData *it;
    uint8_t *state = NULL;
    int count = 0, cap = 0, mode = ZIP_MODE_SHORTEST;
    int i, closeInput = 0, usingIterator, padCount = 0;
    uint32_t plen = 0;
    
    if (!JS_IsObject(iterables))
        return context->ThrowTypeErrorNotAnObject();
    /* GetOptionsObject */
    if (!JS_IsUndefined(options) && !JS_IsObject(options))
        return context->ThrowTypeError("options must be an object");

    /* mode */
    if (!JS_IsUndefined(options)) {
        modeValue = context->GetPropertyStr(options, CSTR("mode"));
        if (JS_IsException(modeValue))
            return JS_EXCEPTION;
    }
    if (JS_IsUndefined(modeValue)) {
        mode = ZIP_MODE_SHORTEST;
    } else if (JS_IsString(modeValue)) {
        const char *str = context->ToCString(modeValue);
        context->FreeValue(modeValue);
        if (!str)
            return JS_EXCEPTION;
        if (!strcmp(str, "shortest")) {
            mode = ZIP_MODE_SHORTEST;
        } else if (!strcmp(str, "longest")) {
            mode = ZIP_MODE_LONGEST;
        } else if (!strcmp(str, "strict")) {
            mode = ZIP_MODE_STRICT;
        } else {
            context->FreeCString(str);
            return context->ThrowTypeError("invalid mode");
        }
        context->FreeCString(str);
    } else {
        context->FreeValue(modeValue);
        return context->ThrowTypeError("invalid mode");
    }

    /* padding option */
    if (mode == ZIP_MODE_LONGEST && !JS_IsUndefined(options)) {
        paddingOption = context->GetPropertyStr(options, CSTR("padding"));
        if (JS_IsException(paddingOption))
            return JS_EXCEPTION;
        if (!JS_IsUndefined(paddingOption) && !JS_IsObject(paddingOption)) {
            context->FreeValue(paddingOption);
            return context->ThrowTypeError("padding must be an object");
        }
    }

    if (!keyed) {
        /* collect the iterators of the input iterable */
        inputIter = context->GetIterator(iterables, FALSE);
        if (JS_IsException(inputIter))
            goto failAll;
        inputNext = context->GetProperty(inputIter, JS_ATOM_next);
        if (JS_IsException(inputNext)) {
            closeInput = 1;
            goto failIters;
        }
        while (TRUE) {
            int done, newcap;
            JSValue *tab, item;
            uint8_t *st;

            item = context->IteratorNext(inputIter, inputNext, &done);
            if (JS_IsException(item))
                goto failIters;
            if (done) {
                context->FreeValue(item);
                break;
            }
            iterator = jsGetIteratorFlattenable(context, item, &next, FALSE);
            context->FreeValue(item);
            if (JS_IsException(iterator)) {
                closeInput = 1;
                goto failIters;
            }
            if (count == cap) {
                newcap = cap ? cap + (cap / 2) : 4;
                tab = (JSValue *)context->ReallocArray(iters, newcap, sizeof(*tab), NULL);
                if (!tab)
                    goto failIters;
                iters = tab;
                tab = (JSValue *)context->ReallocArray(nexts, newcap, sizeof(*tab), NULL);
                if (!tab)
                    goto failIters;
                nexts = tab;
                st = (uint8_t *)context->Realloc(state, newcap);
                if (!st)
                    goto failIters;
                state = st;
                cap = newcap;
            }
            iters[count] = iterator;
            nexts[count] = next;
            state[count] = ZIP_OPEN;
            iterator = JS_UNDEFINED;
            next = JS_UNDEFINED;
            count++;
        }
    } else {
        /* collect the own enumerable properties of iterables */
        if (context->GetOwnPropertyNames(&ptab, &plen, iterables,
                                   JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK) < 0)
            goto failAll;
        for (i = 0; i < plen; i++) {
            JSAtom key = ptab[i].atom;
            int r, newcap;
            JSValue *tab, value;
            JSAtom *atab;
            uint8_t *st;

            memset(&descriptor, 0, sizeof(descriptor));
            r = context->GetOwnProperty(&descriptor, iterables, key);
            if (r < 0)
                goto failIters;
            if (r > 0) {
                int enumerable = descriptor.flags & JS_PROP_ENUMERABLE;
                context->FreeValue(descriptor.value);
                context->FreeValue(descriptor.getter);
                context->FreeValue(descriptor.setter);
                if (!enumerable)
                    continue;
            }
            value = context->GetProperty(iterables, key);
            if (JS_IsException(value))
                goto failIters;
            if (JS_IsUndefined(value)) {
                continue;
            }
            iterator = jsGetIteratorFlattenable(context, value, &next, FALSE);
            context->FreeValue(value);
            if (JS_IsException(iterator)) {
                goto failIters;
            }
            if (count == cap) {
                newcap = cap ? cap * 2 : 4;
                tab = (JSValue *)context->ReallocArray(iters, newcap, sizeof(*tab), NULL);
                if (!tab)
                    goto failIters;
                iters = tab;
                tab = (JSValue *)context->ReallocArray(nexts, newcap, sizeof(*tab), NULL);
                if (!tab)
                    goto failIters;
                nexts = tab;
                atab = (JSAtom *)context->ReallocArray(keys, newcap, sizeof(*atab), NULL);
                if (!atab)
                    goto failIters;
                keys = atab;
                st = (uint8_t *)context->Realloc(state, newcap);
                if (!st)
                    goto failIters;
                state = st;
                cap = newcap;
            }
            keys[count] = context->DupAtom(key);
            iters[count] = iterator;
            nexts[count] = next;
            state[count] = ZIP_OPEN;
            iterator = JS_UNDEFINED;
            next = JS_UNDEFINED;
            count++;
        }
        context->FreePropertyEnum(ptab, plen);
        ptab = NULL;
    }

    /* padding values */
    padding = (JSValue *)context->MallocArray(count + 1, sizeof(*padding));
    if (!padding)
        goto failIters;
    for (i = 0; i <= count; i++)
        padding[i] = JS_UNDEFINED;
    if (mode == ZIP_MODE_LONGEST && !JS_IsUndefined(paddingOption)) {
        if (!keyed) {
            paddingIter = context->GetIterator(paddingOption, FALSE);
            if (JS_IsException(paddingIter))
                goto failIters;
            paddingNext = context->GetProperty(paddingIter, JS_ATOM_next);
            if (JS_IsException(paddingNext))
                goto failIters;
            usingIterator = TRUE;
            while (padCount < count) {
                int done;
                JSValue item;
                item = context->IteratorNext(paddingIter, paddingNext, &done);
                if (JS_IsException(item))
                    goto failIters;
                if (done) {
                    context->FreeValue(item);
                    item = JS_UNDEFINED;
                    usingIterator = FALSE;
                    break;
                }
                padding[padCount++] = item;
            }
            if (usingIterator) {
                if (context->IteratorClose(paddingIter, FALSE) < 0)
                    goto failIters;
            }
        } else {
            for (i = 0; i < count; i++) {
                JSValue value = context->GetProperty(paddingOption, keys[i]);
                if (JS_IsException(value))
                    goto failIters;
                padding[padCount++] = value;
            }
        }
    }

    /* create the iterator object */
    object = context->NewObjectClass(JS_CLASS_ITERATOR_ZIP);
    if (JS_IsException(object))
        goto failIters;
    it = (JSIteratorZipData *)context->Malloc(sizeof(*it));
    if (!it) {
        context->FreeValue(object);
        goto failIters;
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
    JS_SetOpaque(object, it);
    context->FreeValue(inputIter);
    context->FreeValue(inputNext);
    context->FreeValue(paddingIter);
    context->FreeValue(paddingNext);
    context->FreeValue(paddingOption);
    return object;

 failIters:
    /* an exception is pending: close the collected iterators */
    zipCloseRange(context, iters, count, TRUE);
    if (closeInput)
        context->IteratorClose(inputIter, TRUE);
 failAll:
    context->FreeValue(iterator);
    context->FreeValue(next);
    for (i = 0; i < count; i++) {
        context->FreeValue(iters[i]);
        context->FreeValue(nexts[i]);
        if (keys)
            context->FreeAtom(keys[i]);
    }
    context->Free(iters);
    context->Free(nexts);
    if (padding) {
        for (i = 0; i < padCount; i++)
            context->FreeValue(padding[i]);
        context->Free(padding);
    }
    context->Free(keys);
    context->Free(state);
    context->FreePropertyEnum(ptab, plen);
    context->FreeValue(inputIter);
    context->FreeValue(inputNext);
    context->FreeValue(paddingIter);
    context->FreeValue(paddingNext);
    context->FreeValue(paddingOption);
    return JS_EXCEPTION;
}

static JSValue jsCreateIteratorHelper(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValueConst func;
    JSValue object, method;
    int64_t count;
    JSIteratorHelperData *it;
    BOOL allowPartial;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    func = JS_UNDEFINED;
    count = 0;
    allowPartial = FALSE;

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
            if (JS_IsNumber(argumentValues[0]) && context->ToFloat64(&d, argumentValues[0]))
                goto fail;
            if (!isfinite(d) || trunc(d) != d) {
                context->ThrowTypeError("%s is not an integral number", name);
                goto fail;
            }
            if (d < 1 || d > UINT32_MAX) {
                context->ThrowRangeError("%s out of range", name);
                goto fail;
            }
            count = (int64_t)d;
            if (magic == JS_ITERATOR_HELPER_KIND_WINDOWS && argumentCount > 1 &&
                !JS_IsUndefined(argumentValues[1])) {
                ok = FALSE;
                if (JS_IsString(argumentValues[1])) {
                    const char *str = context->ToCString(argumentValues[1]);
                    if (!str)
                        goto fail;
                    allowPartial = !strcmp(str, "allow-partial");
                    ok = allowPartial || !strcmp(str, "only-full");
                    context->FreeCString(str);
                }
                if (!ok) {
                    context->ThrowTypeError("bad undersized option");
                    goto fail;
                }
            }
        }
        break;
    case JS_ITERATOR_HELPER_KIND_DROP:
    case JS_ITERATOR_HELPER_KIND_TAKE:
        {
            int returnValue;
            returnValue = JS_ToInt64SatF(context, &count, argumentValues[0]);
            if (returnValue < 0)
                goto fail;
            if (returnValue == JS_TO_INT64_SAT_NAN || count < 0)
                goto range_error;
            if (count > MAX_SAFE_INTEGER) {
                /* XXX: not strictly compliant e.g. for 2**31-1 + 0.5 */
                if (returnValue != JS_TO_INT64_SAT_INF)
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
            func = argumentValues[0];
            if (checkFunction(context, func))
                goto fail;
        }
        break;
    default:
        context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_create_iterator_helper: unhandled magic");
        goto fail;
    }

    method = context->GetProperty(thisValue, JS_ATOM_next);
    if (JS_IsException(method))
        goto fail;
    object = context->NewObjectClass(JS_CLASS_ITERATOR_HELPER);
    if (JS_IsException(object)) {
        context->FreeValue(method);
        goto fail;
    }
    it = (JSIteratorHelperData *)context->Malloc(sizeof(*it));
    if (!it) {
        context->FreeValue(object);
        context->FreeValue(method);
        goto fail;
    }
    it->kind = (JSIteratorHelperKindEnum)magic;
    it->object = context->DupValue(thisValue);
    it->func = context->DupValue(func);
    it->next = method;
    it->inner = JS_UNDEFINED;
    it->innerNext = JS_UNDEFINED;
    it->buffer = NULL;
    it->count = count;
    it->bufferCount = 0;
    it->buf_size = 0;
    it->executing = 0;
    it->done = 0;
    it->allowPartial = allowPartial;
    JS_SetOpaque(object, it);
    return object;
range_error:
    context->ThrowRangeError("must be positive");
fail:
    context->IteratorClose(thisValue, TRUE);
    return JS_EXCEPTION;
}

static JSValue jsIteratorPrototypeFunction(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSValue item, method, returnValue, func, indexValue, r;
    JSValueConst arguments[2];
    int64_t index;
    int done;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    func = JS_UNDEFINED;
    method = JS_UNDEFINED;
    
    if (checkFunction(context, argumentValues[0]))
        goto fail;
    func = context->DupValue(argumentValues[0]);
    method = context->GetProperty(thisValue, JS_ATOM_next);
    if (JS_IsException(method))
        goto failNoClose;

    r = JS_UNDEFINED;

    switch(magic) {
    case JS_ITERATOR_HELPER_KIND_EVERY:
        {
            r = JS_TRUE;
            for (index = 0; /*empty*/; index++) {
                item = context->IteratorNext(thisValue, method, &done);
                if (JS_IsException(item))
                    goto failNoClose;
                if (done)
                    break;
                indexValue = context->NewInt64(index);
                arguments[0] = item;
                arguments[1] = indexValue;
                returnValue = context->Call(func, JS_UNDEFINED, countof(arguments), arguments);
                context->FreeValue(item);
                context->FreeValue(indexValue);
                if (JS_IsException(returnValue))
                    goto fail;
                if (!JS_ToBoolFree(context, returnValue)) {
                    if (context->IteratorClose(thisValue, FALSE) < 0)
                        r = JS_EXCEPTION;
                    else
                        r = JS_FALSE;
                    break;
                }
                indexValue = JS_UNDEFINED;
                returnValue = JS_UNDEFINED;
                item = JS_UNDEFINED;
            }
        }
        break;
    case JS_ITERATOR_HELPER_KIND_FIND:
        {
            for (index = 0; /*empty*/; index++) {
                item = context->IteratorNext(thisValue, method, &done);
                if (JS_IsException(item))
                    goto failNoClose;
                if (done)
                    break;
                indexValue = context->NewInt64(index);
                arguments[0] = item;
                arguments[1] = indexValue;
                returnValue = context->Call(func, JS_UNDEFINED, countof(arguments), arguments);
                context->FreeValue(indexValue);
                if (JS_IsException(returnValue)) {
                    context->FreeValue(item);
                    goto fail;
                }
                if (JS_ToBoolFree(context, returnValue)) {
                    if (context->IteratorClose(thisValue, FALSE) < 0) {
                        context->FreeValue(item);
                        r = JS_EXCEPTION;
                    } else {
                        r = item;
                    }
                    break;
                }
                context->FreeValue(item);
                indexValue = JS_UNDEFINED;
                returnValue = JS_UNDEFINED;
                item = JS_UNDEFINED;
            }
        }
        break;
    case JS_ITERATOR_HELPER_KIND_FOR_EACH:
        {
            for (index = 0; /*empty*/; index++) {
                item = context->IteratorNext(thisValue, method, &done);
                if (JS_IsException(item))
                    goto failNoClose;
                if (done)
                    break;
                indexValue = context->NewInt64(index);
                arguments[0] = item;
                arguments[1] = indexValue;
                returnValue = context->Call(func, JS_UNDEFINED, countof(arguments), arguments);
                context->FreeValue(item);
                context->FreeValue(indexValue);
                if (JS_IsException(returnValue))
                    goto fail;
                context->FreeValue(returnValue);
                indexValue = JS_UNDEFINED;
                returnValue = JS_UNDEFINED;
                item = JS_UNDEFINED;
            }
        }
        break;
    case JS_ITERATOR_HELPER_KIND_SOME:
        {
            r = JS_FALSE;
            for (index = 0; /*empty*/; index++) {
                item = context->IteratorNext(thisValue, method, &done);
                if (JS_IsException(item))
                    goto failNoClose;
                if (done)
                    break;
                indexValue = context->NewInt64(index);
                arguments[0] = item;
                arguments[1] = indexValue;
                returnValue = context->Call(func, JS_UNDEFINED, countof(arguments), arguments);
                context->FreeValue(item);
                context->FreeValue(indexValue);
                if (JS_IsException(returnValue))
                    goto fail;
                if (JS_ToBoolFree(context, returnValue)) {
                    if (context->IteratorClose(thisValue, FALSE) < 0)
                        r = JS_EXCEPTION;
                    else
                        r = JS_TRUE;
                    break;
                }
                indexValue = JS_UNDEFINED;
                returnValue = JS_UNDEFINED;
                item = JS_UNDEFINED;
            }
        }
        break;
    default:
        context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_iterator_proto_func: unhandled magic");
        goto fail;
    }

    context->FreeValue(func);
    context->FreeValue(method);
    return r;
 fail:
    context->IteratorClose(thisValue, TRUE);
 failNoClose:
    context->FreeValue(func);
    context->FreeValue(method);
    return JS_EXCEPTION;
}

static JSValue jsIteratorPrototypeIncludes(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues)
{
    JSValue item, method;
    int64_t toSkip, skipped;
    double d;
    int done;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();

    // skippedElements is deliberately not coerced: anything that isn't an
    // integral Number (or +/-Infinity) is a TypeError, and the underlying
    // iterator is closed before the error propagates.
    toSkip = 0;
    if (argumentCount > 1 && !JS_IsUndefined(argumentValues[1])) {
        if (!JS_IsNumber(argumentValues[1])) {
            context->ThrowTypeError("not a number");
            goto fail;
        }
        context->ToFloat64(&d, argumentValues[1]); // cannot fail
        if (isnan(d) || (isfinite(d) && trunc(d) != d)) {
            context->ThrowTypeError("not an integral number");
            goto fail;
        }
        if (d < 0 || (isfinite(d) && d > MAX_SAFE_INTEGER)) {
            context->ThrowRangeError("must be positive");
            goto fail;
        }
        // +Infinity means "skip everything"; use MAX_SAFE_INTEGER
        toSkip = isfinite(d) ? (int64_t)d : MAX_SAFE_INTEGER;
    }

    // Note: a failure here propagates without closing the iterator.
    method = context->GetProperty(thisValue, JS_ATOM_next);
    if (JS_IsException(method))
        return JS_EXCEPTION;

    for (skipped = 0; /*empty*/; /*empty*/) {
        item = context->IteratorNext(thisValue, method, &done);
        if (JS_IsException(item)) {
            // IteratorStepValue marks the iterator done, it does not close it.
            context->FreeValue(method);
            return JS_EXCEPTION;
        }
        if (done) {
            context->FreeValue(method);
            return JS_FALSE;
        }
        if (skipped < toSkip) {
            skipped++;
        } else if (jsSameValueZero(context, item, argumentValues[0])) {
            context->FreeValue(item);
            context->FreeValue(method);
            if (context->IteratorClose(thisValue, FALSE) < 0)
                return JS_EXCEPTION;
            return JS_TRUE;
        }
        context->FreeValue(item);
    }
fail:
    context->IteratorClose(thisValue, TRUE);
    return JS_EXCEPTION;
}

static JSValue jsIteratorPrototypeReduce(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    JSValue item, method, returnValue, func, indexValue, acc;
    JSValueConst arguments[3];
    int64_t index;
    int done;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    acc = JS_UNDEFINED;
    func = JS_UNDEFINED;
    method = JS_UNDEFINED;
    if (checkFunction(context, argumentValues[0]))
        goto exception;
    func = context->DupValue(argumentValues[0]);
    method = context->GetProperty(thisValue, JS_ATOM_next);
    if (JS_IsException(method))
        goto exception;
    if (argumentCount > 1) {
        acc = context->DupValue(argumentValues[1]);
        index = 0;
    } else {
        acc = context->IteratorNext(thisValue, method, &done);
        if (JS_IsException(acc))
            goto exceptionNoClose;
        if (done) {
            context->ThrowTypeError("empty iterator");
            goto exceptionNoClose;
        }
        index = 1;
    }
    for (/* empty */; /*empty*/; index++) {
        item = context->IteratorNext(thisValue, method, &done);
        if (JS_IsException(item))
            goto exceptionNoClose;
        if (done)
            break;
        indexValue = context->NewInt64(index);
        arguments[0] = acc;
        arguments[1] = item;
        arguments[2] = indexValue;
        returnValue = context->Call(func, JS_UNDEFINED, countof(arguments), arguments);
        context->FreeValue(item);
        context->FreeValue(indexValue);
        if (JS_IsException(returnValue))
            goto exception;
        context->FreeValue(acc);
        acc = returnValue;
        indexValue = JS_UNDEFINED;
        returnValue = JS_UNDEFINED;
        item = JS_UNDEFINED;
    }
    context->FreeValue(func);
    context->FreeValue(method);
    return acc;
 exception:
    context->IteratorClose(thisValue, TRUE);
 exceptionNoClose:
    context->FreeValue(acc);
    context->FreeValue(func);
    context->FreeValue(method);
    return JS_EXCEPTION;
}

static JSValue js_iterator_proto_toArray(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    JSValue item, method, result;
    int64_t index;
    int done;

    result = JS_UNDEFINED;
    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    method = context->GetProperty(thisValue, JS_ATOM_next);
    if (JS_IsException(method))
        return JS_EXCEPTION;
    result = context->NewArray();
    if (JS_IsException(result))
        goto exception;
    for (index = 0; /*empty*/; index++) {
        item = context->IteratorNext(thisValue, method, &done);
        if (JS_IsException(item))
            goto exception;
        if (done)
            break;
        if (JS_DefinePropertyValueInt64(context, result, index, item,
                                        JS_PROP_C_W_E | JS_PROP_THROW) < 0)
            goto exception;
    }
    if (context->SetProperty(result, JS_ATOM_length, context->NewUint32(index)) < 0)
        goto exception;
    context->FreeValue(method);
    return result;
exception:
    context->FreeValue(result);
    context->FreeValue(method);
    return JS_EXCEPTION;
}

static JSValue jsIteratorPrototypeJoin(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSValue item, method, sep = JS_UNDEFINED;
    StringBuffer bS, *b = &bS;
    JSString *p = NULL;
    BOOL first;
    int c, done;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    c = ',';    /* default separator */
    if (!JS_IsUndefined(argumentValues[0])) {
        sep = context->ToString(argumentValues[0]);
        if (JS_IsException(sep)) {
            context->IteratorClose(thisValue, /*is_exception_pending*/TRUE);
            return JS_EXCEPTION;
        }
        p = JS_VALUE_GET_STRING(sep);
        if (p->length == 1 && !p->isWideChar)
            c = p->u.str8[0];
        else
            c = -1;
    }
    method = context->GetProperty(thisValue, JS_ATOM_next);
    if (JS_IsException(method)) {
        context->FreeValue(sep);
        return JS_EXCEPTION;
    }
    stringBufferInitialize(context, b, 0);
    for (first = TRUE; /*empty*/; first = FALSE) {
        item = context->IteratorNext(thisValue, method, &done);
        if (JS_IsException(item))
            goto fail;
        if (done)
            break;
        if (!first) {
            if (c >= 0)
                stringBufferPutc8(b, c);
            else
                stringBufferConcat(b, p, 0, p->length);
        }
        /* nullish values contribute the empty string */
        if (JS_IsNull(item) || JS_IsUndefined(item)) {
            context->FreeValue(item);
            continue;
        }
        if (stringBufferConcatValueFree(b, item))
            goto close;
    }
    context->FreeValue(method);
    context->FreeValue(sep);
    return stringBufferEnd(b);

close:
    context->IteratorClose(thisValue, /*is_exception_pending*/TRUE);
fail:
    stringBufferFree(b);
    context->FreeValue(method);
    context->FreeValue(sep);
    return JS_EXCEPTION;
}

JSValue jsIteratorPrototypeIterator(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues)
{
    return context->DupValue(thisValue);
}


static JSValue jsIteratorPrototypeDispose(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    JSValue method;

    method = context->GetProperty(thisValue, JS_ATOM_return);
    if (JS_IsException(method))
        return JS_EXCEPTION;
    if (JS_IsUndefined(method) || JS_IsNull(method))
        return JS_UNDEFINED;
    return JS_CallFree(context, method, thisValue, 0, NULL);
}

JSValue jsAsyncIteratorPrototypeDispose(JSContext *context,
                                               JSValueConst thisValue,
                                               int argumentCount, JSValueConst *argumentValues)
{
    JSValue method, returnValue, promise, undefFunction, thenArguments[1], result;
    JSValue undef = JS_UNDEFINED;

    method = context->GetProperty(thisValue, JS_ATOM_return);
    if (JS_IsException(method)) {
        JSValue exc = context->GetException();
        JSValue p = jsPromiseResolve(context, context->promiseConstructor, 1, vc(&exc), 1);
        context->FreeValue(exc);
        return p;
    }
    if (JS_IsUndefined(method) || JS_IsNull(method)) {
        return jsPromiseResolve(context, context->promiseConstructor, 1, vc(&undef), 0);
    }
    returnValue = JS_CallFree(context, method, thisValue, 0, NULL);
    if (JS_IsException(returnValue)) {
        JSValue exc = context->GetException();
        JSValue p = jsPromiseResolve(context, context->promiseConstructor, 1, vc(&exc), 1);
        context->FreeValue(exc);
        return p;
    }
    /* Wrap in Promise.resolve(ret).then(() => undefined) */
    promise = jsPromiseResolve(context, context->promiseConstructor, 1, vc(&returnValue), 0);
    context->FreeValue(returnValue);
    if (JS_IsException(promise))
        return promise;
    undefFunction = context->NewCFunctionData(jsAsyncDisposeToUndef, 0, 0, 0,
                                   NULL);
    if (JS_IsException(undefFunction)) {
        context->FreeValue(promise);
        return JS_EXCEPTION;
    }
    thenArguments[0] = undefFunction;
    result = context->Invoke(promise, JS_ATOM_then, 1, vc(thenArguments));
    context->FreeValue(undefFunction);
    context->FreeValue(promise);
    return result;
}

static JSValue js_iterator_proto_get_toStringTag(JSContext *context, JSValueConst thisValue)
{
    return context->AtomToString(JS_ATOM_Iterator);
}

static JSValue js_iterator_proto_set_toStringTag(JSContext *context, JSValueConst thisValue, JSValueConst value)
{
    int result;

    if (!JS_IsObject(thisValue))
        return context->ThrowTypeErrorNotAnObject();
    if (jsSameValue(context, thisValue, context->classPrototype[JS_CLASS_ITERATOR]))
        return context->ThrowTypeError("Cannot assign to read only property");
    result = context->GetOwnProperty(NULL, thisValue, JS_ATOM_Symbol_toStringTag);
    if (result < 0)
        return JS_EXCEPTION;
    if (result) {
        if (context->SetProperty(thisValue, JS_ATOM_Symbol_toStringTag, context->DupValue(value)) < 0)
            return JS_EXCEPTION;
    } else {
        if (JS_DefinePropertyValueC(context, thisValue, JS_ATOM_Symbol_toStringTag, value, JS_PROP_C_W_E | JS_PROP_THROW) < 0)
            return JS_EXCEPTION;
    }
    return JS_UNDEFINED;
}

/* Iterator Helper */

void jsIteratorHelperFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSIteratorHelperData *it = p->u.iteratorHelperData;
    if (it) {
        runtime->FreeValue(it->object);
        runtime->FreeValue(it->func);
        runtime->FreeValue(it->next);
        runtime->FreeValue(it->inner);
        runtime->FreeValue(it->innerNext);
        while (it->bufferCount > 0)
            runtime->FreeValue(it->buffer[--it->bufferCount]);
        runtime->Free(it->buffer);
        runtime->Free(it);
    }
}

void jsIteratorHelperMark(JSRuntime *runtime, JSValueConst value,
                                   JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSIteratorHelperData *it = p->u.iteratorHelperData;
    if (it) {
        runtime->MarkValue(it->object, markFunction);
        runtime->MarkValue(it->func, markFunction);
        runtime->MarkValue(it->next, markFunction);
        runtime->MarkValue(it->inner, markFunction);
        runtime->MarkValue(it->innerNext, markFunction);
        for (int i = 0; i < it->bufferCount; i++)
            runtime->MarkValue(it->buffer[i], markFunction);
    }
}

static JSValue jsIteratorHelperNext(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues,
                                      int *pdone, int magic)
{
    JSIteratorHelperData *it;
    JSValue returnValue;

    *pdone = FALSE;

    if (thisValue.tag() != JS_TAG_OBJECT)
        return context->ThrowTypeErrorNotAnObject();
    if (JS_VALUE_GET_OBJ(thisValue)->class_id == JS_CLASS_ITERATOR_ZIP)
        return jsIteratorZipNext(context, thisValue, argumentCount, argumentValues, pdone, magic);
    if (JS_VALUE_GET_OBJ(thisValue)->class_id == JS_CLASS_ITERATOR_CONCAT)
        return jsIteratorConcatNext(context, thisValue, argumentCount, argumentValues, pdone, magic);
    
    it = (JSIteratorHelperData *)context->GetOpaque2(thisValue, JS_CLASS_ITERATOR_HELPER);
    if (!it)
        return JS_EXCEPTION;
    if (it->executing)
        return context->ThrowTypeError("cannot invoke a running iterator");
    if (it->done) {
        *pdone = TRUE;
        return JS_UNDEFINED;
    }

    it->executing = 1;

    if (magic == GEN_MAGIC_RETURN) {
        *pdone = TRUE;
        returnValue = JS_UNDEFINED;
        
        if (!JS_IsUndefined(it->inner)) {
            if (context->IteratorClose(it->inner, FALSE))
                returnValue = JS_EXCEPTION;
            context->FreeValue(it->inner);
            context->FreeValue(it->innerNext);
            it->inner = JS_UNDEFINED;
            it->innerNext = JS_UNDEFINED;
        }
        if (context->IteratorClose(it->object, JS_IsException(returnValue)))
            returnValue = JS_EXCEPTION;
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
                item = context->IteratorNext(it->object, it->next, pdone);
                if (JS_IsException(item))
                    goto failNoClose;
                if (*pdone) {
                    context->FreeValue(item);
                    /* the underlying iterator is done: yield what's left in
                       the buffer, if anything, then stop */
                    it->done = TRUE;
                    returnValue = JS_UNDEFINED;
                    if (it->bufferCount < 1)
                        break;
                    if (windows) {
                        /* a full window was already yielded */
                        if (!it->allowPartial || it->bufferCount >= it->count)
                            break;
                        returnValue = jsCreateArray(context, it->bufferCount, (JSValueConst *)it->buffer);
                    } else {
                        returnValue = jsCreateArrayFree(context, it->bufferCount, it->buffer);
                        it->bufferCount = 0; // ownership transferred
                    }
                    if (JS_IsException(returnValue))
                        goto failNoClose;
                    *pdone = FALSE;
                    goto done;
                }
                if (windows && it->bufferCount == it->count) {
                    /* slide the window */
                    context->FreeValue(it->buffer[0]);
                    it->bufferCount--;
                    memmove(it->buffer, &it->buffer[1],
                            it->bufferCount * sizeof(*it->buffer));
                }
                if (jsExpandArray(context, &it->buffer,
                                    &it->buf_size, it->bufferCount + 1)) {
                    context->FreeValue(item);
                    goto failNoClose;
                }
                it->buffer[it->bufferCount++] = item;
                if (it->bufferCount == it->count) {
                    if (windows) {
                        returnValue = jsCreateArray(context, it->bufferCount, (JSValueConst *)it->buffer);
                    } else {
                        returnValue = jsCreateArrayFree(context, it->bufferCount, it->buffer);
                        it->bufferCount = 0; // ownership transferred
                    }
                    if (JS_IsException(returnValue))
                        goto failNoClose;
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
                item = JS_IteratorNext2(context, it->object, it->next, 0, NULL, pdone);
                if (JS_IsException(item))
                    goto failNoClose;
                if (*pdone == 2) {
                    JSValue doneValue;
                    doneValue = context->GetProperty(item, JS_ATOM_done);
                    if (JS_IsException(doneValue)) {
                        context->FreeValue(item);
                        goto failNoClose;
                    }
                    *pdone = JS_ToBoolFree(context, doneValue);
                }
                context->FreeValue(item);
                if (*pdone) {
                    returnValue = JS_UNDEFINED;
                    goto doneDrop;
                }
            }

            item = context->IteratorNext(it->object, it->next, pdone);
            if (JS_IsException(item))
                goto failNoClose;
            returnValue = item;
        doneDrop: ;
        }
        break;
    case JS_ITERATOR_HELPER_KIND_FILTER:
        {
            JSValue item, selected, indexValue;
            JSValueConst arguments[2];
            for(;;) {
                item = context->IteratorNext(it->object, it->next, pdone);
                if (JS_IsException(item))
                    goto failNoClose;
                if (*pdone) {
                    returnValue = item;
                    break;
                }
                indexValue = context->NewInt64(it->count++);
                arguments[0] = item;
                arguments[1] = indexValue;
                selected = context->Call(it->func, JS_UNDEFINED, countof(arguments), arguments);
                context->FreeValue(indexValue);
                if (JS_IsException(selected)) {
                    context->FreeValue(item);
                    goto fail;
                }
                if (JS_ToBoolFree(context, selected)) {
                    returnValue = item;
                    break;
                }
                context->FreeValue(item);
            }
        }
        break;
    case JS_ITERATOR_HELPER_KIND_FLAT_MAP:
        {
            JSValue item, method, indexValue, iterator;
            JSValueConst arguments[2];
            for(;;) {
                if (JS_IsUndefined(it->inner)) {
                    item = context->IteratorNext(it->object, it->next, pdone);
                    if (JS_IsException(item))
                        goto failNoClose;
                    if (*pdone) {
                        returnValue = item;
                        break;
                    }
                    indexValue = context->NewInt64(it->count++);
                    arguments[0] = item;
                    arguments[1] = indexValue;
                    returnValue = context->Call(it->func, JS_UNDEFINED, countof(arguments), arguments);
                    context->FreeValue(item);
                    context->FreeValue(indexValue);
                    if (JS_IsException(returnValue))
                        goto fail;
                    iterator = jsGetIteratorFlattenable(context, returnValue, &method, FALSE);
                    context->FreeValue(returnValue);
                    if (JS_IsException(iterator)) {
                        goto fail;
                    }
                    it->inner = iterator;
                    it->innerNext = method;
                }

                item = context->IteratorNext(it->inner, it->innerNext, pdone);
                if (JS_IsException(item)) {
                    /* the inner iterator is only marked done, the outer one is
                       closed by the |fail| label */
                    context->FreeValue(it->inner);
                    context->FreeValue(it->innerNext);
                    it->inner = JS_UNDEFINED;
                    it->innerNext = JS_UNDEFINED;
                    goto fail;
                }
                if (!*pdone) {
                    returnValue = item;
                    break;
                }
                *pdone = FALSE; // The outer iterator must continue.
                context->IteratorClose(it->inner, FALSE);
                context->FreeValue(it->inner);
                context->FreeValue(it->innerNext);
                it->inner = JS_UNDEFINED;
                it->innerNext = JS_UNDEFINED;
            }
        }
        break;
    case JS_ITERATOR_HELPER_KIND_MAP:
        {
            JSValue item, indexValue;
            JSValueConst arguments[2];
            item = context->IteratorNext(it->object, it->next, pdone);
            if (JS_IsException(item))
                goto failNoClose;
            if (*pdone) {
                returnValue = item;
                break;
            }
            indexValue = context->NewInt64(it->count++);
            arguments[0] = item;
            arguments[1] = indexValue;
            returnValue = context->Call(it->func, JS_UNDEFINED, countof(arguments), arguments);
            context->FreeValue(indexValue);
            context->FreeValue(item);
            if (JS_IsException(returnValue))
                goto fail;
        }
        break;
    case JS_ITERATOR_HELPER_KIND_TAKE:
        {
            JSValue item;
            if (it->count > 0) {
                it->count--;
                item = context->IteratorNext(it->object, it->next, pdone);
                if (JS_IsException(item))
                    goto failNoClose;
                returnValue = item;
            } else {
                *pdone = TRUE;
                if (context->IteratorClose(it->object, FALSE))
                    returnValue = JS_EXCEPTION;
                else
                    returnValue = JS_UNDEFINED;
            }
        }
        break;
    default:
        context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_iterator_helper_next: unhandled magic");
        goto fail;
    }

    it->done = *pdone;
 done:
    it->executing = 0;
    if (it->done && it->buffer) {
        while (it->bufferCount > 0)
            context->FreeValue(it->buffer[--it->bufferCount]);
        context->Free(it->buffer);
        it->buffer = NULL;
        it->buf_size = 0;
    }
    return returnValue;
 fail:
    /* close the iterator object, preserving pending exception */
    context->IteratorClose(it->object, TRUE);
 failNoClose:
    returnValue = JS_EXCEPTION;
    it->done = TRUE;
    goto done;
}

const JSCFunctionListEntry jsIteratorFunctions[] = {
    JS_CFUNC_DEF("concat", 0, jsIteratorConcat ),
    JS_CFUNC_DEF("from", 1, jsIteratorFrom ),
    JS_CFUNC_MAGIC_DEF("zip", 1, jsIteratorZip, 0 ),
    JS_CFUNC_MAGIC_DEF("zipKeyed", 1, jsIteratorZip, 1 ),
};

const JSCFunctionListEntry jsIteratorPrototypeFunctions[] = {
    JS_CFUNC_MAGIC_DEF("chunks", 1, jsCreateIteratorHelper, JS_ITERATOR_HELPER_KIND_CHUNKS ),
    JS_CFUNC_MAGIC_DEF("drop", 1, jsCreateIteratorHelper, JS_ITERATOR_HELPER_KIND_DROP ),
    JS_CFUNC_MAGIC_DEF("filter", 1, jsCreateIteratorHelper, JS_ITERATOR_HELPER_KIND_FILTER ),
    JS_CFUNC_MAGIC_DEF("flatMap", 1, jsCreateIteratorHelper, JS_ITERATOR_HELPER_KIND_FLAT_MAP ),
    JS_CFUNC_MAGIC_DEF("map", 1, jsCreateIteratorHelper, JS_ITERATOR_HELPER_KIND_MAP ),
    JS_CFUNC_MAGIC_DEF("take", 1, jsCreateIteratorHelper, JS_ITERATOR_HELPER_KIND_TAKE ),
    JS_CFUNC_MAGIC_DEF("windows", 1, jsCreateIteratorHelper, JS_ITERATOR_HELPER_KIND_WINDOWS ),
    JS_CFUNC_MAGIC_DEF("every", 1, jsIteratorPrototypeFunction, JS_ITERATOR_HELPER_KIND_EVERY ),
    JS_CFUNC_MAGIC_DEF("find", 1, jsIteratorPrototypeFunction, JS_ITERATOR_HELPER_KIND_FIND),
    JS_CFUNC_MAGIC_DEF("forEach", 1, jsIteratorPrototypeFunction, JS_ITERATOR_HELPER_KIND_FOR_EACH ),
    JS_CFUNC_MAGIC_DEF("some", 1, jsIteratorPrototypeFunction, JS_ITERATOR_HELPER_KIND_SOME ),
    JS_CFUNC_DEF("includes", 1, jsIteratorPrototypeIncludes ),
    JS_CFUNC_DEF("join", 1, jsIteratorPrototypeJoin ),
    JS_CFUNC_DEF("reduce", 1, jsIteratorPrototypeReduce ),
    JS_CFUNC_DEF("toArray", 0, js_iterator_proto_toArray ),
    JS_CFUNC_DEF("[Symbol.dispose]", 0, jsIteratorPrototypeDispose ),
    JS_CFUNC_DEF("[Symbol.iterator]", 0, jsIteratorPrototypeIterator ),
    JS_CGETSET_DEF("[Symbol.toStringTag]", js_iterator_proto_get_toStringTag, js_iterator_proto_set_toStringTag),
};

const JSCFunctionListEntry jsIteratorHelperPrototypeFunctions[] = {
    JS_ITERATOR_NEXT_DEF("next", 0, jsIteratorHelperNext, GEN_MAGIC_NEXT ),
    JS_ITERATOR_NEXT_DEF("return", 0, jsIteratorHelperNext, GEN_MAGIC_RETURN ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Iterator Helper", JS_PROP_CONFIGURABLE ),
};

static const JSCFunctionListEntry jsArrayUnscopablesFunctions[] = {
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

const JSCFunctionListEntry jsArrayPrototypeFunctions[] = {
    JS_CFUNC_DEF("at", 1, jsArrayAt ),
    JS_CFUNC_DEF("with", 2, jsArrayWith ),
    JS_CFUNC_DEF("concat", 1, jsArrayConcat ),
    JS_CFUNC_MAGIC_DEF("every", 1, jsArrayEvery, specialEvery ),
    JS_CFUNC_MAGIC_DEF("some", 1, jsArrayEvery, specialSome ),
    JS_CFUNC_MAGIC_DEF("forEach", 1, jsArrayEvery, special_forEach ),
    JS_CFUNC_MAGIC_DEF("map", 1, jsArrayEvery, specialMap ),
    JS_CFUNC_MAGIC_DEF("filter", 1, jsArrayEvery, specialFilter ),
    JS_CFUNC_MAGIC_DEF("reduce", 1, jsArrayReduce, specialReduce ),
    JS_CFUNC_MAGIC_DEF("reduceRight", 1, jsArrayReduce, special_reduceRight ),
    JS_CFUNC_DEF("fill", 1, jsArrayFill ),
    JS_CFUNC_MAGIC_DEF("find", 1, jsArrayFind, ArrayFind ),
    JS_CFUNC_MAGIC_DEF("findIndex", 1, jsArrayFind, ArrayFindIndex ),
    JS_CFUNC_MAGIC_DEF("findLast", 1, jsArrayFind, ArrayFindLast ),
    JS_CFUNC_MAGIC_DEF("findLastIndex", 1, jsArrayFind, ArrayFindLastIndex ),
    JS_CFUNC_DEF("indexOf", 1, js_array_indexOf ),
    JS_CFUNC_DEF("lastIndexOf", 1, js_array_lastIndexOf ),
    JS_CFUNC_DEF("includes", 1, jsArrayIncludes ),
    JS_CFUNC_MAGIC_DEF("join", 1, jsArrayJoin, 0 ),
    JS_CFUNC_DEF("toString", 0, js_array_toString ),
    JS_CFUNC_MAGIC_DEF("toLocaleString", 0, jsArrayJoin, 1 ),
    JS_CFUNC_MAGIC_DEF("pop", 0, jsArrayPop, 0 ),
    JS_CFUNC_MAGIC_DEF("push", 1, jsArrayPush, 0 ),
    JS_CFUNC_MAGIC_DEF("shift", 0, jsArrayPop, 1 ),
    JS_CFUNC_MAGIC_DEF("unshift", 1, jsArrayPush, 1 ),
    JS_CFUNC_DEF("reverse", 0, jsArrayReverse ),
    JS_CFUNC_DEF("toReversed", 0, js_array_toReversed ),
    JS_CFUNC_DEF("sort", 1, jsArraySort ),
    JS_CFUNC_DEF("toSorted", 1, js_array_toSorted ),
    JS_CFUNC_DEF("slice", 2, jsArraySlice ),
    JS_CFUNC_DEF("splice", 2, jsArraySplice ),
    JS_CFUNC_DEF("toSpliced", 2, js_array_toSpliced ),
    JS_CFUNC_DEF("copyWithin", 2, js_array_copyWithin ),
    JS_CFUNC_MAGIC_DEF("flatMap", 1, jsArrayFlatten, 1 ),
    JS_CFUNC_MAGIC_DEF("flat", 0, jsArrayFlatten, 0 ),
    JS_CFUNC_MAGIC_DEF("values", 0, jsCreateArrayIterator, JS_ITERATOR_KIND_VALUE ),
    JS_ALIAS_DEF("[Symbol.iterator]", "values" ),
    JS_CFUNC_MAGIC_DEF("keys", 0, jsCreateArrayIterator, JS_ITERATOR_KIND_KEY ),
    JS_CFUNC_MAGIC_DEF("entries", 0, jsCreateArrayIterator, JS_ITERATOR_KIND_KEY_AND_VALUE ),
    JS_OBJECT_DEF("[Symbol.unscopables]", jsArrayUnscopablesFunctions, countof(jsArrayUnscopablesFunctions), JS_PROP_CONFIGURABLE ),
};

const JSCFunctionListEntry jsArrayIteratorPrototypeFunctions[] = {
    JS_ITERATOR_NEXT_DEF("next", 0, jsArrayIteratorNext, 0 ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Array Iterator", JS_PROP_CONFIGURABLE ),
};
