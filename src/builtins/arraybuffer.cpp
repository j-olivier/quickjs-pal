/*
 * QuickJS Javascript Engine
 *
 * ArrayBuffer
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* Typed Arrays */

const uint8_t typedArraySizeLog2[JS_TYPED_ARRAY_COUNT] = {
    0, 0, 0, 1, 1, 2, 2,
    3, 3,                   // BigInt64Array, BigUint64Array
    1, 2, 3                 // Float16Array, Float32Array, Float64Array
};

JSValue jsArrayBufferConstructor3(JSContext *context,
                                            JSValueConst new_target,
                                            uint64_t length, uint64_t *max_len,
                                            JSClassID class_id,
                                            uint8_t *buffer,
                                            JSFreeArrayBufferDataFunc *free_func,
                                            void *opaque, BOOL allocateFlag)
{
    JSRuntime *runtime = context->runtime;
    JSValue object;
    JSArrayBuffer *abuf = NULL;
    uint64_t sharedArrayBufferAllocateLength;

    if (!allocateFlag && buffer && max_len && free_func != jsArrayBufferFree) {
        // not observable from JS land, only through C API misuse;
        // JS code cannot create externally managed buffers directly
        return context->ThrowInternalError("resizable ArrayBuffers not supported "
                                     "for externally managed buffers");
    }
    object = context->CreateFromConstructor(new_target, class_id);
    if (JS_IsException(object))
        return object;
    /* XXX: we are currently limited to 2 GB */
    if (length > INT32_MAX) {
        context->ThrowRangeError("invalid array buffer length");
        goto fail;
    }
    if (max_len && *max_len > INT32_MAX) {
        context->ThrowRangeError("invalid max array buffer length");
        goto fail;
    }
    abuf = (JSArrayBuffer *)context->Malloc(sizeof(*abuf));
    if (!abuf)
        goto fail;
    abuf->byte_length = length;
    abuf->maximumByteLength = max_len ? *max_len : -1;
    if (allocateFlag) {
        if (class_id == JS_CLASS_SHARED_ARRAY_BUFFER &&
            runtime->sharedArrayBufferFunctions.sharedArrayBufferAllocate) {
            // TOOD(bnoordhuis) resizing backing memory for SABs atomically
            // is hard so we cheat and allocate |maxByteLength| bytes upfront
            sharedArrayBufferAllocateLength = max_len ? *max_len : length;
            abuf->data = (uint8_t *)runtime->sharedArrayBufferFunctions.sharedArrayBufferAllocate(runtime->sharedArrayBufferFunctions.sharedArrayBufferOpaque,
                                                 maximumInt(sharedArrayBufferAllocateLength, 1));
            if (!abuf->data)
                goto fail;
            memset(abuf->data, 0, sharedArrayBufferAllocateLength);
        } else {
            /* the allocation must be done after the object creation */
            abuf->data = (uint8_t *)context->Mallocz(maximumInt(length, 1));
            if (!abuf->data)
                goto fail;
        }
    } else {
        if (class_id == JS_CLASS_SHARED_ARRAY_BUFFER &&
            runtime->sharedArrayBufferFunctions.sharedArrayBufferDuplicate) {
            runtime->sharedArrayBufferFunctions.sharedArrayBufferDuplicate(runtime->sharedArrayBufferFunctions.sharedArrayBufferOpaque, buffer);
        }
        abuf->data = buffer;
    }
    initializeListHead(&abuf->arrayList);
    abuf->detached = FALSE;
    abuf->immutable = FALSE;
    abuf->shared = (class_id == JS_CLASS_SHARED_ARRAY_BUFFER);
    abuf->opaque = opaque;
    abuf->free_func = free_func;
    if (allocateFlag && buffer)
        memcpy(abuf->data, buffer, length);
    JS_SetOpaque(object, abuf);
    return object;
 fail:
    context->FreeValue(object);
    context->Free(abuf);
    return JS_EXCEPTION;
}

void jsArrayBufferFree(JSRuntime *runtime, void *opaque, void *pointer)
{
    runtime->Free(pointer);
}

static JSValue jsArrayBufferConstructor2(JSContext *context,
                                            JSValueConst new_target,
                                            uint64_t length, uint64_t *max_len,
                                            JSClassID class_id)
{
    return jsArrayBufferConstructor3(context, new_target, length, max_len, class_id,
                                        NULL, jsArrayBufferFree, NULL,
                                        TRUE);
}

JSValue jsArrayBufferConstructor1(JSContext *context,
                                            JSValueConst new_target,
                                            uint64_t length, uint64_t *max_len)
{
    return jsArrayBufferConstructor2(context, new_target, length, max_len,
                                        JS_CLASS_ARRAY_BUFFER);
}

JSValue JSContext::NewArrayBuffer(uint8_t *buffer, size_t length, JSFreeArrayBufferDataFunc *free_func, void *opaque, BOOL isShared)
{
    JSContext *context = this;
    JSClassID class_id =
        isShared ? JS_CLASS_SHARED_ARRAY_BUFFER : JS_CLASS_ARRAY_BUFFER;
    return jsArrayBufferConstructor3(context, JS_UNDEFINED, length, NULL, class_id,
                                        buffer, free_func, opaque, FALSE);
}

/* create a new ArrayBuffer of length 'len' and copy 'buf' to it */
JSValue JSContext::NewArrayBufferCopy(const uint8_t *buffer, size_t length)
{
    JSContext *context = this;
    return jsArrayBufferConstructor3(context, JS_UNDEFINED, length, NULL,
                                        JS_CLASS_ARRAY_BUFFER,
                                        (uint8_t *)buffer,
                                        jsArrayBufferFree, NULL,
                                        TRUE);
}

BOOL JS_IsArrayBuffer(JSValueConst object)
{
    return JS_GetClassID(object) == JS_CLASS_ARRAY_BUFFER;
}

static JSValue jsArrayBufferConstructor0(JSContext *context, JSValueConst new_target,
                                            int argumentCount, JSValueConst *argumentValues,
                                            JSClassID class_id)
 {
    uint64_t length, max_len, *pmaxLength = NULL;
    JSValue object, value;
    int returnValue;
    
    if (context->ToIndex(&length, argumentValues[0]))
        return JS_EXCEPTION;
    if (argumentCount < 2)
        goto next;
    if (!JS_IsObject(argumentValues[1]))
        goto next;
    object = context->ToObject(argumentValues[1]);
    if (JS_IsException(object))
        return JS_EXCEPTION;
    value = context->GetProperty(object, JS_ATOM_maxByteLength);
    context->FreeValue(object);
    if (JS_IsException(value))
        return JS_EXCEPTION;
    if (JS_IsUndefined(value))
        goto next;
    returnValue = context->ToIndex(&max_len, value);
    context->FreeValue(value);
    if (returnValue)
        return JS_EXCEPTION;
    if (length > max_len)
        return context->ThrowRangeError("invalid array buffer max length");
    pmaxLength = &max_len;
next:
    return jsArrayBufferConstructor2(context, new_target, length, pmaxLength,
                                        class_id);
}

JSValue jsArrayBufferConstructor(JSContext *context,
                                           JSValueConst new_target,
                                           int argumentCount, JSValueConst *argumentValues)
{
    return jsArrayBufferConstructor0(context, new_target, argumentCount, argumentValues,
                                        JS_CLASS_ARRAY_BUFFER);
}

JSValue jsSharedArrayBufferConstructor(JSContext *context,
                                                  JSValueConst new_target,
                                                  int argumentCount, JSValueConst *argumentValues)
{
    return jsArrayBufferConstructor0(context, new_target, argumentCount, argumentValues,
                                        JS_CLASS_SHARED_ARRAY_BUFFER);
}

/* also used for SharedArrayBuffer */
void jsArrayBufferFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSArrayBuffer *abuf = p->u.arrayBuffer;
    struct listHead *el, *el1;

    if (abuf) {
        /* The ArrayBuffer finalizer may be called before the typed
           array finalizers using it, so abuf->array_list is not
           necessarily empty. */
        listForEachSafe(el, el1, &abuf->arrayList) {
            JSTypedArray *ta;
            JSObject *p1;

            ta = listEntry(el, JSTypedArray, link);
            ta->link.prev = NULL;
            ta->link.next = NULL;
            p1 = ta->object;
            /* Note: the typed array length and offset fields are not modified */
            if (p1->class_id != JS_CLASS_DATAVIEW) {
                p1->u.array.count = 0;
                p1->u.array.u.pointer = NULL;
            }
        }
        if (abuf->shared && runtime->sharedArrayBufferFunctions.sharedArrayBufferFree) {
            runtime->sharedArrayBufferFunctions.sharedArrayBufferFree(runtime->sharedArrayBufferFunctions.sharedArrayBufferOpaque, abuf->data);
        } else {
            if (abuf->free_func)
                abuf->free_func(runtime, abuf->opaque, abuf->data);
        }
        runtime->Free(abuf);
    }
}

static JSValue js_array_buffer_isView(JSContext *context,
                                      JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSObject *p;
    BOOL result;
    result = FALSE;
    if (argumentValues[0].tag() == JS_TAG_OBJECT) {
        p = JS_VALUE_GET_OBJ(argumentValues[0]);
        if (p->class_id >= JS_CLASS_UINT8C_ARRAY &&
            p->class_id <= JS_CLASS_DATAVIEW) {
            result = TRUE;
        }
    }
    return context->NewBool(result);
}

const JSCFunctionListEntry jsArrayBufferFunctions[] = {
    JS_CFUNC_DEF("isView", 1, js_array_buffer_isView ),
    JS_CGETSET_DEF("[Symbol.species]", jsGetThis, NULL ),
};

JSValue JSContext::ThrowTypeErrorDetachedArrayBuffer()
{
    JSContext *context = this;
    return context->ThrowTypeError("ArrayBuffer is detached");
}

JSValue JSContext::ThrowTypeErrorImmutableArrayBuffer()
{
    JSContext *context = this;
    return context->ThrowTypeError("ArrayBuffer is immutable");
}

JSValue JSContext::ThrowTypeErrorArrayBufferOOB()
{
    JSContext *context = this;
    return context->ThrowTypeError("ArrayBuffer is detached or resized");
}

// #sec-get-arraybuffer.prototype.detached
static JSValue jsArrayBufferGetDetached(JSContext *context,
                                                 JSValueConst thisValue)
{
    JSArrayBuffer *abuf = (JSArrayBuffer *)context->GetOpaque2(thisValue, JS_CLASS_ARRAY_BUFFER);
    if (!abuf)
        return JS_EXCEPTION;
    if (abuf->shared)
        return context->ThrowTypeError("detached called on SharedArrayBuffer");
    return context->NewBool(abuf->detached);
}

static JSValue jsArrayBufferGetImmutable(JSContext *context,
                                             JSValueConst thisValue)
{
    JSArrayBuffer *abuf = (JSArrayBuffer *)context->GetOpaque2(thisValue, JS_CLASS_ARRAY_BUFFER);
    if (!abuf)
        return JS_EXCEPTION;
    return context->NewBool(abuf->immutable);
}

JSValue js_array_buffer_get_byteLength(JSContext *context,
                                              JSValueConst thisValue,
                                              int class_id)
{
    JSArrayBuffer *abuf = (JSArrayBuffer *)context->GetOpaque2(thisValue, class_id);
    if (!abuf)
        return JS_EXCEPTION;
    /* return 0 if detached */
    return context->NewUint32(abuf->byte_length);
}

JSValue js_array_buffer_get_maxByteLength(JSContext *context,
                                                 JSValueConst thisValue,
                                                 int class_id)
{
    JSArrayBuffer *abuf = (JSArrayBuffer *)context->GetOpaque2(thisValue, class_id);
    if (!abuf)
        return JS_EXCEPTION;
    if (arrayBufferIsResizable(abuf))
        return context->NewUint32(abuf->maximumByteLength);
    return context->NewUint32(abuf->byte_length);
}

JSValue jsArrayBufferGetResizable(JSContext *context,
                                             JSValueConst thisValue,
                                             int class_id)
{
    JSArrayBuffer *abuf = (JSArrayBuffer *)context->GetOpaque2(thisValue, class_id);
    if (!abuf)
        return JS_EXCEPTION;
    return context->NewBool(arrayBufferIsResizable(abuf));
}

static void jsArrayBufferUpdateTypedArrays(JSArrayBuffer *abuf)
{
    uint32_t sizeLog2, sizeElement;
    struct listHead *el;
    JSTypedArray *ta;
    JSObject *p;
    uint8_t *data;
    int64_t length;

    length = abuf->byte_length;
    data = abuf->data;
    // update lengths of all typed arrays backed by this array buffer
    listForEach(el, &abuf->arrayList) {
        ta = listEntry(el, JSTypedArray, link);
        p = ta->object;
        if (p->class_id == JS_CLASS_DATAVIEW) {
            if (ta->trackRab) {
                if (ta->offset < length)
                    ta->length = length - ta->offset;
                else
                    ta->length = 0;
            }
        } else {
            p->u.array.count = 0;
            p->u.array.u.pointer = NULL;
            sizeLog2 = typedArraySizeLog2(p->class_id);
            sizeElement = 1 << sizeLog2;
            if (ta->trackRab) {
                if (length >= (int64_t)ta->offset + sizeElement) {
                    p->u.array.count = (length - ta->offset) >> sizeLog2;
                    p->u.array.u.pointer = &data[ta->offset];
                }
            } else {
                if (length >= (int64_t)ta->offset + ta->length) {
                    p->u.array.count = ta->length >> sizeLog2;
                    p->u.array.u.pointer = &data[ta->offset];
                }
            }
            ta->immutable = abuf->immutable;
        }
    }
    
}

void JSContext::DetachArrayBuffer(JSValueConst object)
{
    JSContext *context = this;
    JSArrayBuffer *abuf = (JSArrayBuffer *)JS_GetOpaque(object, JS_CLASS_ARRAY_BUFFER);

    if (!abuf || abuf->detached)
        return;
    if (abuf->free_func) {
        abuf->free_func(context->runtime, abuf->opaque, abuf->data);
        /* The backing data has been released. Do not release it again when
           the detached ArrayBuffer object is later finalized. */
        abuf->free_func = NULL;
        abuf->opaque = NULL;
    }
    abuf->data = NULL;
    abuf->byte_length = 0;
    abuf->detached = TRUE;
    jsArrayBufferUpdateTypedArrays(abuf);
}

int JS_IsImmutableArrayBuffer(JSValueConst object)
{
    JSArrayBuffer *abuf = (JSArrayBuffer *)JS_GetOpaque(object, JS_CLASS_ARRAY_BUFFER);
    if (!abuf)
        return -1;
    return abuf->immutable;
}

int JS_SetImmutableArrayBuffer(JSValueConst object, BOOL immutable)
{
    JSArrayBuffer *abuf = (JSArrayBuffer *)JS_GetOpaque(object, JS_CLASS_ARRAY_BUFFER);
    if (!abuf)
        return -1;
    abuf->immutable = (immutable != 0);
    return 0;
}

/* get an ArrayBuffer or SharedArrayBuffer */
JSArrayBuffer *jsGetArrayBuffer(JSContext *context, JSValueConst object)
{
    JSObject *p;
    if (object.tag() != JS_TAG_OBJECT)
        goto fail;
    p = JS_VALUE_GET_OBJ(object);
    if (p->class_id != JS_CLASS_ARRAY_BUFFER &&
        p->class_id != JS_CLASS_SHARED_ARRAY_BUFFER) {
    fail:
        context->ThrowTypeErrorInvalidClass(JS_CLASS_ARRAY_BUFFER);
        return NULL;
    }
    return p->u.arrayBuffer;
}

/* return NULL if exception. WARNING: any JS call can detach the
   buffer and render the returned pointer invalid */
uint8_t *JSContext::GetArrayBuffer(size_t *psize, JSValueConst object)
{
    JSContext *context = this;
    JSArrayBuffer *abuf = jsGetArrayBuffer(context, object);
    if (!abuf)
        goto fail;
    if (abuf->detached) {
        context->ThrowTypeErrorDetachedArrayBuffer();
        goto fail;
    }
    *psize = abuf->byte_length;
    return abuf->data;
 fail:
    *psize = 0;
    return NULL;
}

BOOL arrayBufferIsResizable(const JSArrayBuffer *abuf)
{
    return abuf->maximumByteLength >= 0;
}

enum {
    JS_ARRAY_BUFFER_TRANSFER,
    JS_ARRAY_BUFFER_TRANSFER_TO_IMMUTABLE,
    JS_ARRAY_BUFFER_TRANSFER_TO_FIXED_LENGTH,
};

// ES #sec-arraybuffer.prototype.transfer
static JSValue jsArrayBufferTransfer(JSContext *context,
                                        JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues,
                                        int magic)
{
    JSArrayBuffer *abuf;
    uint64_t new_len, *pmaxLength, max_len;
    JSValue result;

    abuf = (JSArrayBuffer *)context->GetOpaque2(thisValue, JS_CLASS_ARRAY_BUFFER);
    if (!abuf)
        return JS_EXCEPTION;
    if (abuf->shared)
        return context->ThrowTypeError("cannot transfer a SharedArrayBuffer");
    if (argumentCount < 1 || JS_IsUndefined(argumentValues[0]))
        new_len = abuf->byte_length;
    else if (context->ToIndex(&new_len, argumentValues[0]))
        return JS_EXCEPTION;
    if (abuf->immutable)
        return context->ThrowTypeErrorImmutableArrayBuffer();
    if (abuf->detached)
        return context->ThrowTypeErrorDetachedArrayBuffer();
    pmaxLength = NULL;
    if (magic == JS_ARRAY_BUFFER_TRANSFER) {
        if (arrayBufferIsResizable(abuf)) { // carry over maxByteLength
            max_len = abuf->maximumByteLength;
            if (new_len > max_len)
                return context->ThrowRangeError("invalid array buffer length");
            // TODO(bnoordhuis) support externally managed RABs
            if (abuf->free_func == jsArrayBufferFree)
                pmaxLength = &max_len;
        }
    }

    /* create an empty AB */
    if (new_len == 0) {
        result = jsArrayBufferConstructor2(context, JS_UNDEFINED, 0, pmaxLength, JS_CLASS_ARRAY_BUFFER);
        if (JS_IsException(result))
            return result;
        context->DetachArrayBuffer(thisValue);
    } else {
        uint64_t old_len;
        
        old_len = abuf->byte_length;

        /* if length mismatch, realloc. Otherwise, use the same backing buffer. */
        if (new_len != old_len) {
            /* XXX: we are currently limited to 2 GB */
            if (new_len > INT32_MAX)
                return context->ThrowRangeError("invalid array buffer length");

            if (abuf->free_func != jsArrayBufferFree) {
                JSArrayBuffer *newArrayBuffer;
                /* cannot use js_realloc() because the buffer was
                   allocated with a custom allocator */
                result = jsArrayBufferConstructor2(context, JS_UNDEFINED, new_len, pmaxLength, JS_CLASS_ARRAY_BUFFER);
                if (JS_IsException(result))
                    return result;
                newArrayBuffer = (JSArrayBuffer *)context->GetOpaque2(result, JS_CLASS_ARRAY_BUFFER);
                memcpy(newArrayBuffer->data, abuf->data, minimumInt(old_len, new_len));
                abuf->free_func(context->runtime, abuf->opaque, abuf->data);
            } else {
                JSArrayBuffer *newArrayBuffer;
                uint8_t *newBs;
                /* reallocate the buffer after the new array buffer is
                   created in case the new array buffer creation
                   fails. */
                result = jsArrayBufferConstructor2(context, JS_UNDEFINED, 0, pmaxLength, JS_CLASS_ARRAY_BUFFER);
                if (JS_IsException(result))
                    return result;
                newBs = (uint8_t *)context->Realloc(abuf->data, new_len);
                if (!newBs) {
                    context->FreeValue(result);
                    return JS_EXCEPTION;
                }
                if (new_len > old_len)
                    memset(newBs + old_len, 0, new_len - old_len);
                newArrayBuffer = (JSArrayBuffer *)context->GetOpaque2(result, JS_CLASS_ARRAY_BUFFER);
                context->Free(newArrayBuffer->data);
                newArrayBuffer->data = newBs;
                newArrayBuffer->byte_length = new_len;
            }
        } else {
            /* can keep the custom free function */
            result = jsArrayBufferConstructor3(context, JS_UNDEFINED, new_len, pmaxLength,
                                               JS_CLASS_ARRAY_BUFFER,
                                               abuf->data, abuf->free_func,
                                               abuf->opaque, FALSE);
            if (JS_IsException(result))
                return result;
        }
        /* neuter the backing buffer */
        abuf->data = NULL;
        abuf->byte_length = 0;
        abuf->detached = TRUE;
        abuf->free_func = NULL;
        abuf->opaque = NULL;
        jsArrayBufferUpdateTypedArrays(abuf);
    }
    if (magic == JS_ARRAY_BUFFER_TRANSFER_TO_IMMUTABLE && !JS_IsException(result)) {
        abuf = (JSArrayBuffer *)context->GetOpaque2(result, JS_CLASS_ARRAY_BUFFER);
        if (!abuf)
            return JS_EXCEPTION;
        abuf->immutable = TRUE;
    }
    return result;
}

JSValue jsArrayBufferResize(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues, int class_id)
{
    JSArrayBuffer *abuf;
    uint8_t *data;
    uint64_t length;

    abuf = (JSArrayBuffer *)context->GetOpaque2(thisValue, class_id);
    if (!abuf)
        return JS_EXCEPTION;
    if (abuf->immutable)
        return context->ThrowTypeErrorImmutableArrayBuffer();
    if (context->ToIndex(&length, argumentValues[0]))
        return JS_EXCEPTION;
    if (abuf->detached)
        return context->ThrowTypeErrorDetachedArrayBuffer();
    if (!arrayBufferIsResizable(abuf))
        return context->ThrowTypeError("array buffer is not resizable");
    // TODO(bnoordhuis) support externally managed RABs
    if (abuf->free_func != jsArrayBufferFree)
        return context->ThrowTypeError("external array buffer is not resizable");
    if (length > abuf->maximumByteLength) {
    badLength:
        return context->ThrowRangeError("invalid array buffer length");
    }
    // SABs can only grow and we don't need to realloc because
    // js_array_buffer_constructor3 commits all memory upfront;
    // regular RABs are resizable both ways and realloc
    if (abuf->shared) {
        if (length < abuf->byte_length)
            goto badLength;
        // Note this is off-spec; there's supposed to be a single atomic
        // |byteLength| property that's shared across SABs but we store
        // it per SAB instead. That means when thread A calls sab.grow(2)
        // at time t0, and thread B calls sab.grow(1) at time t1, we don't
        // throw a TypeError in thread B as the spec says we should,
        // instead both threads get their own view of the backing memory,
        // 2 bytes big in A, and 1 byte big in B
        abuf->byte_length = length;
    } else {
        data = (uint8_t *)context->Realloc(abuf->data, maximumInt(length, 1));
        if (!data)
            return JS_EXCEPTION;
        if (length > abuf->byte_length)
            memset(&data[abuf->byte_length], 0, length - abuf->byte_length);
        abuf->byte_length = length;
        abuf->data = data;
    }
    jsArrayBufferUpdateTypedArrays(abuf);
    return JS_UNDEFINED;
}

JSValue jsArrayBufferSlice(JSContext *context,
                                     JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSArrayBuffer *abuf, *newArrayBuffer;
    int64_t length, start, end, new_len;
    JSValue constructor, newObject;
    BOOL immutable;
    int class_id;
    
    immutable = magic & 1;
    if (magic & 2)
        class_id = JS_CLASS_SHARED_ARRAY_BUFFER;
    else
        class_id = JS_CLASS_ARRAY_BUFFER;
    
    abuf = (JSArrayBuffer *)context->GetOpaque2(thisValue, class_id);
    if (!abuf)
        return JS_EXCEPTION;
    if (abuf->detached)
        return context->ThrowTypeErrorDetachedArrayBuffer();
    if (abuf->immutable)
        return context->ThrowTypeErrorImmutableArrayBuffer();
    length = abuf->byte_length;

    if (JS_ToInt64Clamp(context, &start, argumentValues[0], 0, length, length))
        return JS_EXCEPTION;

    end = length;
    if (!JS_IsUndefined(argumentValues[1])) {
        if (JS_ToInt64Clamp(context, &end, argumentValues[1], 0, length, length))
            return JS_EXCEPTION;
    }
    new_len = maximumInt64(end - start, 0);
    if (immutable) {
        constructor = JS_UNDEFINED;
    } else {
        constructor = JS_SpeciesConstructor(context, thisValue, JS_UNDEFINED);
        if (JS_IsException(constructor))
            return constructor;
    }
    if (JS_IsUndefined(constructor)) {
        newObject = jsArrayBufferConstructor2(context, JS_UNDEFINED, new_len,
                                               NULL, class_id);
    } else {
        JSValue arguments[1];
        arguments[0] = context->NewInt64(new_len);
        newObject = context->CallConstructor(constructor, 1, (JSValueConst *)arguments);
        context->FreeValue(constructor);
        context->FreeValue(arguments[0]);
    }
    if (JS_IsException(newObject))
        return newObject;
    newArrayBuffer = (JSArrayBuffer *)context->GetOpaque2(newObject, class_id);
    if (!newArrayBuffer)
        goto fail;
    if (newArrayBuffer->immutable) {
        context->ThrowTypeErrorImmutableArrayBuffer();
        goto fail;
    }
    if (jsSameValue(context, newObject, thisValue)) {
        context->ThrowTypeError("cannot use identical ArrayBuffer");
        goto fail;
    }
    if (newArrayBuffer->detached) {
        context->ThrowTypeErrorDetachedArrayBuffer();
        goto fail;
    }
    if (newArrayBuffer->byte_length < new_len) {
        context->ThrowTypeError("new ArrayBuffer is too small");
        goto fail;
    }
    /* must test again because of side effects */
    if (abuf->detached) {
        context->ThrowTypeErrorDetachedArrayBuffer();
        goto fail;
    }
    if (abuf->byte_length < start + new_len) {
        if (immutable)
            context->ThrowRangeError("invalid array buffer length");
        else
            context->ThrowTypeErrorDetachedArrayBuffer();
        goto fail;
    }
    memcpy(newArrayBuffer->data, abuf->data + start, new_len);
    newArrayBuffer->immutable = immutable;
    return newObject;
 fail:
    context->FreeValue(newObject);
    return JS_EXCEPTION;
}

const JSCFunctionListEntry jsArrayBufferPrototypeFunctions[] = {
    JS_CGETSET_MAGIC_DEF("byteLength", js_array_buffer_get_byteLength, NULL, JS_CLASS_ARRAY_BUFFER ),
    JS_CGETSET_MAGIC_DEF("maxByteLength", js_array_buffer_get_maxByteLength, NULL, JS_CLASS_ARRAY_BUFFER ),
    JS_CGETSET_MAGIC_DEF("resizable", jsArrayBufferGetResizable, NULL, JS_CLASS_ARRAY_BUFFER ),
    JS_CGETSET_DEF("detached", jsArrayBufferGetDetached, NULL ),
    JS_CGETSET_DEF("immutable", jsArrayBufferGetImmutable, NULL ),
    JS_CFUNC_MAGIC_DEF("resize", 1, jsArrayBufferResize, JS_CLASS_ARRAY_BUFFER ),
    JS_CFUNC_MAGIC_DEF("slice", 2, jsArrayBufferSlice, 0 ),
    JS_CFUNC_MAGIC_DEF("sliceToImmutable", 2, jsArrayBufferSlice, 1 ),
    JS_CFUNC_MAGIC_DEF("transfer", 0, jsArrayBufferTransfer, JS_ARRAY_BUFFER_TRANSFER ),
    JS_CFUNC_MAGIC_DEF("transferToImmutable", 0, jsArrayBufferTransfer, JS_ARRAY_BUFFER_TRANSFER_TO_IMMUTABLE ),
    JS_CFUNC_MAGIC_DEF("transferToFixedLength", 0, jsArrayBufferTransfer, JS_ARRAY_BUFFER_TRANSFER_TO_FIXED_LENGTH ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "ArrayBuffer", JS_PROP_CONFIGURABLE ),
};
