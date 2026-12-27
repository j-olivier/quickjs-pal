/*
 * QuickJS Javascript Engine
 *
 * SharedArrayBuffer, TypedArray, DataView and Atomics
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* forward declarations */
static JSValue jsTypedArrayConstructorTypedArray(JSContext *context,
                                             JSValueConst new_target,
                                             JSValueConst sourceObject,
                                             int classid, uint32_t length);
static JSValue jsArrayFromIterator(JSContext *context, uint32_t *plen,
                                      JSValueConst object, JSValueConst method);
static int typedArrayInitialize(JSContext *context, JSValueConst object,
                            JSValue buffer, uint64_t offset, uint64_t length,
                            BOOL trackRab);

/* SharedArrayBuffer */

static const JSCFunctionListEntry jsSharedArrayBufferFunctions[] = {
    JS_CGETSET_DEF("[Symbol.species]", jsGetThis, NULL ),
};

static const JSCFunctionListEntry jsSharedArrayBufferPrototypeFunctions[] = {
    JS_CGETSET_MAGIC_DEF("byteLength", js_array_buffer_get_byteLength, NULL, JS_CLASS_SHARED_ARRAY_BUFFER ),
    JS_CGETSET_MAGIC_DEF("maxByteLength", js_array_buffer_get_maxByteLength, NULL, JS_CLASS_SHARED_ARRAY_BUFFER ),
    JS_CGETSET_MAGIC_DEF("growable", jsArrayBufferGetResizable, NULL, JS_CLASS_SHARED_ARRAY_BUFFER ),
    JS_CFUNC_MAGIC_DEF("grow", 1, jsArrayBufferResize, JS_CLASS_SHARED_ARRAY_BUFFER ),
    JS_CFUNC_MAGIC_DEF("slice", 2, jsArrayBufferSlice, 2 ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "SharedArrayBuffer", JS_PROP_CONFIGURABLE ),
};

static JSObject *getTypedArray(JSContext *context, JSValueConst thisValue)
{
    JSObject *p;
    if (thisValue.tag() != JS_TAG_OBJECT)
        goto fail;
    p = JS_VALUE_GET_OBJ(thisValue);
    if (!(p->class_id >= JS_CLASS_UINT8C_ARRAY &&
          p->class_id <= JS_CLASS_FLOAT64_ARRAY)) {
    fail:
        context->ThrowTypeError("not a TypedArray");
        return NULL;
    }
    return p;
}

// |p| must be a typed array, *not* a DataView
static BOOL typedArrayIsImmutable(JSObject *p)
{
    JSArrayBuffer *abuf;
    JSTypedArray *ta;

    assert(p->class_id >= JS_CLASS_UINT8C_ARRAY);
    assert(p->class_id <= JS_CLASS_FLOAT64_ARRAY);
    ta = p->u.typedArray;
    abuf = ta->buffer->u.arrayBuffer;
    return abuf->immutable;
}

// is the typed array detached or out of bounds relative to its RAB?
// |p| must be a typed array, *not* a DataView
BOOL typedArrayIsOob(JSObject *p)
{
    JSArrayBuffer *abuf;
    JSTypedArray *ta;
    int length, sizeElement;
    int64_t end;

    assert(p->class_id >= JS_CLASS_UINT8C_ARRAY);
    assert(p->class_id <= JS_CLASS_FLOAT64_ARRAY);

    ta = p->u.typedArray;
    abuf = ta->buffer->u.arrayBuffer;
    if (abuf->detached)
        return TRUE;
    length = abuf->byte_length;
    if (ta->offset > length)
        return TRUE;
    if (ta->trackRab)
        return FALSE;
    if (length < (int64_t)ta->offset + ta->length)
        return TRUE;
    sizeElement = 1 << typedArraySizeLog2(p->class_id);
    end = (int64_t)ta->offset + (int64_t)p->u.array.count * sizeElement;
    return end > length;
}

// Be *very* careful if you touch the typed array's memory directly:
// the length is only valid until the next call into JS land because
// JS code can detach or resize the backing array buffer. Functions
// like JS_GetProperty and JS_ToIndex call JS code.
//
// Exclusively reading or writing elements with JS_GetProperty,
// JS_GetPropertyInt64, JS_SetProperty, etc. is safe because they
// perform bounds checks, as does js_get_fast_array_element.
int jsTypedArrayGetLengthUnsafe(JSContext *context, JSValueConst object)
{
    JSObject *p;
    p = getTypedArray(context, object);
    if (!p)
        return -1;
    if (typedArrayIsOob(p)) {
        context->ThrowTypeErrorArrayBufferOOB();
        return -1;
    }
    return p->u.array.count;
}

static int validateTypedArray2(JSContext *context, JSObject *p, BOOL is_write)
{
    if (is_write && typedArrayIsImmutable(p)) {
        context->ThrowTypeErrorImmutableArrayBuffer();
        return -1;
    }
    if (typedArrayIsOob(p)) {
        context->ThrowTypeErrorArrayBufferOOB();
        return -1;
    }
    return 0;
}

static int validateTypedArray(JSContext *context, JSValueConst thisValue)
{
    JSObject *p;
    p = getTypedArray(context, thisValue);
    if (!p)
        return -1;
    return validateTypedArray2(context, p, FALSE);
}

static JSValue jsTypedArrayGetLength(JSContext *context,
                                         JSValueConst thisValue)
{
    JSObject *p;
    p = getTypedArray(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    return context->NewInt32(p->u.array.count);
}

static JSValue jsTypedArrayGetBuffer(JSContext *context,
                                         JSValueConst thisValue)
{
    JSObject *p;
    JSTypedArray *ta;
    p = getTypedArray(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    ta = p->u.typedArray;
    return context->DupValue(JS_MKPTR(JS_TAG_OBJECT, ta->buffer));
}

static JSValue js_typed_array_get_byteLength(JSContext *context,
                                             JSValueConst thisValue)
{
    JSObject *p;
    JSTypedArray *ta;
    int sizeLog2;

    p = getTypedArray(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    if (typedArrayIsOob(p))
        return context->NewInt32(0);
    ta = p->u.typedArray;
    if (!ta->trackRab)
        return context->NewUint32(ta->length);
    sizeLog2 = typedArraySizeLog2(p->class_id);
    return context->NewInt64((int64_t)p->u.array.count << sizeLog2);
}

static JSValue js_typed_array_get_byteOffset(JSContext *context,
                                             JSValueConst thisValue)
{
    JSObject *p;
    JSTypedArray *ta;
    p = getTypedArray(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    if (typedArrayIsOob(p))
        return context->NewInt32(0);
    ta = p->u.typedArray;
    return context->NewUint32(ta->offset);
}

JSValue JSContext::NewTypedArray(int argumentCount, JSValueConst *argumentValues, JSTypedArrayEnum type)
{
    JSContext *context = this;
    if (type < JS_TYPED_ARRAY_UINT8C || type > JS_TYPED_ARRAY_FLOAT64)
        return context->ThrowRangeError("invalid typed array type");

    return jsTypedArrayConstructor(context, JS_UNDEFINED, argumentCount, argumentValues,
                                      JS_CLASS_UINT8C_ARRAY + type);
}

/* Return the buffer associated to the typed array or an exception if
   it is not a typed array or if the buffer is detached. pbyte_offset,
   pbyte_length or pbytes_per_element can be NULL. */
JSValue JSContext::GetTypedArrayBuffer(JSValueConst object, size_t *pbyteOffset, size_t *pbyteLength, size_t *pbytesPerElement)
{
    JSContext *context = this;
    JSObject *p;
    JSTypedArray *ta;
    p = getTypedArray(context, object);
    if (!p)
        return JS_EXCEPTION;
    if (typedArrayIsOob(p))
        return context->ThrowTypeErrorArrayBufferOOB();
    ta = p->u.typedArray;
    if (pbyteOffset)
        *pbyteOffset = ta->offset;
    if (pbyteLength)
        *pbyteLength = (size_t)p->u.array.count << typedArraySizeLog2(p->class_id);
    if (pbytesPerElement) {
        *pbytesPerElement = 1 << typedArraySizeLog2(p->class_id);
    }
    return context->DupValue(JS_MKPTR(JS_TAG_OBJECT, ta->buffer));
}

static JSValue js_typed_array_get_toStringTag(JSContext *context,
                                              JSValueConst thisValue)
{
    JSObject *p;
    if (thisValue.tag() != JS_TAG_OBJECT)
        return JS_UNDEFINED;
    p = JS_VALUE_GET_OBJ(thisValue);
    if (!(p->class_id >= JS_CLASS_UINT8C_ARRAY &&
          p->class_id <= JS_CLASS_FLOAT64_ARRAY))
        return JS_UNDEFINED;
    return context->AtomToString(context->runtime->classArray[p->class_id].class_name);
}

static JSValue jsTypedArraySetInternal(JSContext *context,
                                           JSValueConst destination,
                                           JSValueConst source,
                                           JSValueConst off)
{
    JSObject *p;
    JSObject *sourceP;
    uint32_t i;
    int64_t destinationLength, src_len, offset;
    JSValue value, sourceObject = JS_UNDEFINED;

    p = getTypedArray(context, destination);
    if (!p)
        goto fail;
    if (typedArrayIsImmutable(p)) {
        context->ThrowTypeErrorImmutableArrayBuffer();
        goto fail;
    }
    if (JS_ToInt64Sat(context, &offset, off))
        goto fail;
    if (offset < 0)
        goto range_error;
    if (typedArrayIsOob(p)) {
    detached:
        context->ThrowTypeErrorArrayBufferOOB();
        goto fail;
    }
    destinationLength = p->u.array.count;
    sourceObject = context->ToObject(source);
    if (JS_IsException(sourceObject))
        goto fail;
    sourceP = JS_VALUE_GET_OBJ(sourceObject);
    if (sourceP->class_id >= JS_CLASS_UINT8C_ARRAY &&
        sourceP->class_id <= JS_CLASS_FLOAT64_ARRAY) {
        JSTypedArray *destinationTypedArray = p->u.typedArray;
        JSArrayBuffer *destinationArrayBuffer = destinationTypedArray->buffer->u.arrayBuffer;
        JSTypedArray *sourceTypedArray = sourceP->u.typedArray;
        JSArrayBuffer *sourceArrayBuffer = sourceTypedArray->buffer->u.arrayBuffer;
        int shift = typedArraySizeLog2(p->class_id);

        if (typedArrayIsOob(sourceP))
            goto detached;

        src_len = sourceP->u.array.count;
        if (offset > destinationLength - src_len)
            goto range_error;

        /* copying between typed objects */
        if (sourceP->class_id == p->class_id) {
            /* same type, use memmove */
            memmove(destinationArrayBuffer->data + destinationTypedArray->offset + (offset << shift),
                    sourceArrayBuffer->data + sourceTypedArray->offset, src_len << shift);
            goto done;
        }
        if (destinationArrayBuffer->data == sourceArrayBuffer->data) {
            /* copying between the same buffer using different types of mappings
               would require a temporary buffer */
        }
        /* otherwise, default behavior is slow but correct */
    } else {
        // can change |dst| as a side effect; per spec,
        // perform the range check against its old length
        if (jsGetLength64(context, &src_len, sourceObject))
            goto fail;
        if (offset > destinationLength - src_len) {
        range_error:
            context->ThrowRangeError("invalid array length");
            goto fail;
        }
    }
    for(i = 0; i < src_len; i++) {
        value = context->GetPropertyUint32(sourceObject, i);
        if (JS_IsException(value))
            goto fail;
        if (context->SetPropertyUint32(destination, offset + i, value) < 0)
            goto fail;
    }
done:
    context->FreeValue(sourceObject);
    return JS_UNDEFINED;
fail:
    context->FreeValue(sourceObject);
    return JS_EXCEPTION;
}

static JSValue jsTypedArrayAt(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSObject *p;
    int64_t index, length;

    p = getTypedArray(context, thisValue);
    if (!p)
        return JS_EXCEPTION;

    if (typedArrayIsOob(p))
        return context->ThrowTypeErrorDetachedArrayBuffer();
    length = p->u.array.count;

    // note: can change p->u.array.count
    if (JS_ToInt64Sat(context, &index, argumentValues[0]))
        return JS_EXCEPTION;

    if (index < 0)
        index = length + index;

    if (index < 0 || index >= length)
        return JS_UNDEFINED;
    return JS_GetPropertyInt64(context, thisValue, index);
}

static JSValue jsTypedArrayWith(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSValue array, value;
    JSObject *p;
    int64_t index, length;

    p = getTypedArray(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    if (typedArrayIsOob(p))
        return context->ThrowTypeErrorDetachedArrayBuffer();

    length = p->u.array.count;
    if (JS_ToInt64Sat(context, &index, argumentValues[0]))
        return JS_EXCEPTION;

    if (index < 0)
        index = length + index;

    if (p->class_id == JS_CLASS_BIG_INT64_ARRAY || p->class_id == JS_CLASS_BIG_UINT64_ARRAY) {
        value = JS_ToBigInt(context, argumentValues[1]);
    } else {
        value = JS_ToNumber(context, argumentValues[1]);
    }
    if (JS_IsException(value))
        return JS_EXCEPTION;

    if (typedArrayIsOob(p) || index < 0 || index >= p->u.array.count)
        return context->ThrowRangeError("invalid array index");

    /* warning: 'this_val' may have been resized, so 'len' may be
       larger than its length */
    array = jsTypedArrayConstructorTypedArray(context, JS_UNDEFINED, thisValue,
                                        p->class_id, length);
    if (JS_IsException(array)) {
        context->FreeValue(value);
        return JS_EXCEPTION;
    }
    if (context->SetPropertyInt64(array, index, value) < 0) {
        context->FreeValue(array);
        return JS_EXCEPTION;
    }
    return array;
}

static JSValue jsTypedArraySet(JSContext *context,
                                  JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst offset = JS_UNDEFINED;
    if (argumentCount > 1) {
        offset = argumentValues[1];
    }
    return jsTypedArraySetInternal(context, thisValue, argumentValues[0], offset);
}

static JSValue jsCreateTypedArrayIterator(JSContext *context, JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues, int magic)
{
    if (validateTypedArray(context, thisValue))
        return JS_EXCEPTION;
    return jsCreateArrayIterator(context, thisValue, argumentCount, argumentValues, magic);
}

static JSValue jsTypedArrayCreate(JSContext *context, JSValueConst constructor,
                                     int argumentCount, JSValueConst *argumentValues,
                                     BOOL requireMutable)
{
    JSValue returnValue;
    int new_len;
    int64_t length;

    returnValue = context->CallConstructor(constructor, argumentCount, argumentValues);
    if (JS_IsException(returnValue))
        return returnValue;
    /* validate the typed array */
    new_len = jsTypedArrayGetLengthUnsafe(context, returnValue);
    if (new_len < 0)
        goto fail;
    if (requireMutable && typedArrayIsImmutable(JS_VALUE_GET_OBJ(returnValue))) {
        context->ThrowTypeErrorImmutableArrayBuffer();
        goto fail;
    }
    if (argumentCount == 1) {
        /* ensure that it is large enough */
        if (JS_ToLengthFree(context, &length, context->DupValue(argumentValues[0])))
            goto fail;
        if (new_len < length) {
            context->ThrowTypeError("TypedArray length is too small");
        fail:
            context->FreeValue(returnValue);
            return JS_EXCEPTION;
        }
    }
    return returnValue;
}

JSValue js_typed_array___speciesCreate(JSContext *context,
                                              JSValueConst thisValue,
                                              int argumentCount, JSValueConst *argumentValues,
                                              BOOL requireMutable)
{
    JSValueConst object;
    JSObject *p;
    JSValue constructor, returnValue;
    int argc1;

    object = argumentValues[0];
    p = getTypedArray(context, object);
    if (!p)
        return JS_EXCEPTION;
    constructor = JS_SpeciesConstructor(context, object, JS_UNDEFINED);
    if (JS_IsException(constructor))
        return constructor;
    argc1 = maximumInt(argumentCount - 1, 0);
    if (JS_IsUndefined(constructor)) {
        returnValue = jsTypedArrayConstructor(context, JS_UNDEFINED, argc1, argumentValues + 1,
                                         p->class_id);
    } else {
        returnValue = jsTypedArrayCreate(context, constructor, argc1, argumentValues + 1, requireMutable);
        context->FreeValue(constructor);
    }
    return returnValue;
}

static JSValue jsTypedArrayFrom(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    // from(items, mapfn = void 0, this_arg = void 0)
    JSValueConst items = argumentValues[0], mapfn, thisArgument;
    JSValueConst arguments[2];
    JSValue iterator, array, r, v, v2;
    int64_t k, length;
    int mapping;

    mapping = FALSE;
    mapfn = JS_UNDEFINED;
    thisArgument = JS_UNDEFINED;
    r = JS_UNDEFINED;
    array = JS_UNDEFINED;
    iterator = JS_UNDEFINED;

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
        uint32_t len1;
        if (!JS_IsFunction(context, iterator)) {
            context->ThrowTypeError("value is not iterable");
            goto exception;
        }
        array = jsArrayFromIterator(context, &len1, items, iterator);
        if (JS_IsException(array))
            goto exception;
        length = len1;
    } else {
        array = context->ToObject(items);
        if (JS_IsException(array))
            goto exception;
        if (jsGetLength64(context, &length, array) < 0)
            goto exception;
    }
    v = context->NewInt64(length);
    arguments[0] = v;
    r = jsTypedArrayCreate(context, thisValue, 1, arguments, TRUE);
    context->FreeValue(v);
    if (JS_IsException(r))
        goto exception;
    for(k = 0; k < length; k++) {
        v = JS_GetPropertyInt64(context, array, k);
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
        if (context->SetPropertyInt64(r, k, v) < 0)
            goto exception;
    }
    goto done;
 exception:
    context->FreeValue(r);
    r = JS_EXCEPTION;
 done:
    context->FreeValue(array);
    context->FreeValue(iterator);
    return r;
}

static JSValue jsTypedArrayOf(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    JSValueConst arguments[1];
    int i;

    arguments[0] = context->NewInt32(argumentCount);
    object = jsTypedArrayCreate(context, thisValue, 1, arguments, TRUE);
    if (JS_IsException(object))
        return object;

    for(i = 0; i < argumentCount; i++) {
        if (context->SetPropertyUint32(object, i, context->DupValue(argumentValues[i])) < 0) {
            context->FreeValue(object);
            return JS_EXCEPTION;
        }
    }
    return object;
}

static JSValue js_typed_array_copyWithin(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    JSObject *p;
    int length, to, from, final, count, shift, space;

    p = getTypedArray(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    if (validateTypedArray2(context, p, TRUE))
        return JS_EXCEPTION;
    length = p->u.array.count;

    if (JS_ToInt32Clamp(context, &to, argumentValues[0], 0, length, length))
        return JS_EXCEPTION;

    if (JS_ToInt32Clamp(context, &from, argumentValues[1], 0, length, length))
        return JS_EXCEPTION;

    final = length;
    if (argumentCount > 2 && !JS_IsUndefined(argumentValues[2])) {
        if (JS_ToInt32Clamp(context, &final, argumentValues[2], 0, length, length))
            return JS_EXCEPTION;
    }

    if (typedArrayIsOob(p))
        return context->ThrowTypeErrorArrayBufferOOB();

    // RAB may have been resized by evil .valueOf method
    space = p->u.array.count - maximumInt(to, from);
    count = minimumInt(final - from, length - to);
    count = minimumInt(count, space);
    if (count > 0) {
        shift = typedArraySizeLog2(p->class_id);
        memmove(p->u.array.u.uint8Pointer + (to << shift),
                p->u.array.u.uint8Pointer + (from << shift),
                count << shift);
    }
    return context->DupValue(thisValue);
}

static JSValue jsTypedArrayFill(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSObject *p;
    int length, k, final, shift;
    uint64_t v64;

    p = getTypedArray(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    if (validateTypedArray2(context, p, TRUE))
        return JS_EXCEPTION;
    length = p->u.array.count;

    if (p->class_id == JS_CLASS_UINT8C_ARRAY) {
        int32_t v;
        if (JS_ToUint8ClampFree(context, &v, context->DupValue(argumentValues[0])))
            return JS_EXCEPTION;
        v64 = v;
    } else if (p->class_id <= JS_CLASS_UINT32_ARRAY) {
        uint32_t v;
        if (context->ToUint32(&v, argumentValues[0]))
            return JS_EXCEPTION;
        v64 = v;
    } else if (p->class_id <= JS_CLASS_BIG_UINT64_ARRAY) {
        if (context->ToBigInt64((int64_t *)&v64, argumentValues[0]))
            return JS_EXCEPTION;
    } else {
        double d;
        if (context->ToFloat64(&d, argumentValues[0]))
            return JS_EXCEPTION;
        if (p->class_id == JS_CLASS_FLOAT16_ARRAY) {
            v64 = tofp16(d);
        } else if (p->class_id == JS_CLASS_FLOAT32_ARRAY) {
            union {
                float f;
                uint32_t u32;
            } u;
            u.f = d;
            v64 = u.u32;
        } else {
            JSFloat64Union u;
            u.d = d;
            v64 = u.u64;
        }
    }

    k = 0;
    if (argumentCount > 1) {
        if (JS_ToInt32Clamp(context, &k, argumentValues[1], 0, length, length))
            return JS_EXCEPTION;
    }

    final = length;
    if (argumentCount > 2 && !JS_IsUndefined(argumentValues[2])) {
        if (JS_ToInt32Clamp(context, &final, argumentValues[2], 0, length, length))
            return JS_EXCEPTION;
    }

    if (typedArrayIsOob(p))
        return context->ThrowTypeErrorArrayBufferOOB();

    // RAB may have been resized by evil .valueOf method
    final = minimumInt(final, p->u.array.count);
    shift = typedArraySizeLog2(p->class_id);
    switch(shift) {
    case 0:
        if (k < final) {
            memset(p->u.array.u.uint8Pointer + k, v64, final - k);
        }
        break;
    case 1:
        for(; k < final; k++) {
            p->u.array.u.uint16Pointer[k] = v64;
        }
        break;
    case 2:
        for(; k < final; k++) {
            p->u.array.u.uint32Pointer[k] = v64;
        }
        break;
    case 3:
        for(; k < final; k++) {
            p->u.array.u.uint64Pointer[k] = v64;
        }
        break;
    default:
        return context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_typed_array_fill: unhandled shift");
    }
    return context->DupValue(thisValue);
}

static JSValue jsTypedArrayFind(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues, int mode)
{
    JSValueConst func, thisArgument;
    JSValueConst arguments[3];
    JSValue value, indexValue, result;
    int length, k, end;
    int dir;

    value = JS_UNDEFINED;
    length = jsTypedArrayGetLengthUnsafe(context, thisValue);
    if (length < 0)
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

    for(; k != end; k += dir) {
        indexValue = context->NewInt32(k);
        value = JS_GetPropertyValue(context, thisValue, indexValue);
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
                return indexValue;
            } else {
                return value;
            }
        }
        context->FreeValue(value);
    }
    if (mode == ArrayFindIndex || mode == ArrayFindLastIndex)
        return context->NewInt32(-1);
    else
        return JS_UNDEFINED;

exception:
    context->FreeValue(value);
    return JS_EXCEPTION;
}

#define special_indexOf 0
#define special_lastIndexOf 1
#define specialIncludes -1

static JSValue js_typed_array_indexOf(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues, int special)
{
    JSObject *p;
    int length, tag, is_int, isBigint, k, stop, inc, result = -1;
    int64_t v64;
    double d;
    float f;
    uint16_t hf;

    p = getTypedArray(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    if (typedArrayIsOob(p))
        return context->ThrowTypeErrorArrayBufferOOB();
    length = p->u.array.count;

    if (length == 0)
        goto done;

    if (special == special_lastIndexOf) {
        k = length - 1;
        if (argumentCount > 1) {
            int64_t k1;
            if (JS_ToInt64Clamp(context, &k1, argumentValues[1], -1, length - 1, length))
                goto exception;
            k = k1;
            if (k < 0)
                goto done;
        }
        stop = -1;
        inc = -1;
    } else {
        k = 0;
        if (argumentCount > 1) {
            if (JS_ToInt32Clamp(context, &k, argumentValues[1], 0, length, length))
                goto exception;
        }
        stop = length;
        inc = 1;
    }

    /* includes function: 'undefined' can be found if searching out of bounds */
    if (length > p->u.array.count && special == specialIncludes &&
        JS_IsUndefined(argumentValues[0]) && k < length) {
        result = 0;
        goto done;
    }

    // RAB may have been resized by evil .valueOf method
    length = minimumInt(length, p->u.array.count);
    if (length == 0)
        goto done;
    if (special == special_lastIndexOf)
        k = minimumInt(k, length - 1);
    else
        k = minimumInt(k, length);
    stop = minimumInt(stop, length);

    isBigint = 0;
    is_int = 0; /* avoid warning */
    v64 = 0; /* avoid warning */
    tag = argumentValues[0].normTag();
    if (tag == JS_TAG_INT) {
        is_int = 1;
        v64 = argumentValues[0].as_int();
        d = v64;
    } else
    if (tag == JS_TAG_FLOAT64) {
        d = argumentValues[0].asFloat64();
        if (d >= INT64_MIN && d < 0x1p63) {
            v64 = d;
            is_int = (v64 == d);
        }
    } else if (tag == JS_TAG_BIG_INT || tag == JS_TAG_SHORT_BIG_INT) {
        JSBigIntBuf buf1;
        JSBigInt *p1;
        int sz = (64 / JS_LIMB_BITS);
        if (tag == JS_TAG_SHORT_BIG_INT)
            p1 = jsBigintSetShort(&buf1, argumentValues[0]);
        else
            p1 = (JSBigInt *)argumentValues[0].asPointer();
        
        if (p->class_id == JS_CLASS_BIG_INT64_ARRAY) {
            if (p1->length > sz)
                goto done; /* does not fit an int64 : cannot be found */
        } else if (p->class_id == JS_CLASS_BIG_UINT64_ARRAY) {
            if (jsBigintSign(p1))
                goto done; /* v < 0 */
            if (p1->length <= sz) {
                /* OK */
            } else if (p1->length == sz + 1 && p1->tab[sz] == 0) {
                /* 2^63 <= v <= 2^64-1 */
            } else {
                goto done;
            }
        } else {
            goto done;
        }
        if (context->ToBigInt64(&v64, argumentValues[0]))
            goto exception;
        d = 0;
        isBigint = 1;
    } else {
        goto done;
    }

    switch (p->class_id) {
    case JS_CLASS_INT8_ARRAY:
        if (is_int && (int8_t)v64 == v64)
            goto scan8;
        break;
    case JS_CLASS_UINT8C_ARRAY:
    case JS_CLASS_UINT8_ARRAY:
        if (is_int && (uint8_t)v64 == v64) {
            const uint8_t *pv, *pp;
            uint16_t v;
        scan8:
            pv = p->u.array.u.uint8Pointer;
            v = v64;
            if (inc > 0) {
                pp = NULL;
                if (pv)
                    pp = (const uint8_t *)memchr(pv + k, v, length - k);
                if (pp)
                    result = pp - pv;
            } else {
                for (; k != stop; k += inc) {
                    if (pv[k] == v) {
                        result = k;
                        break;
                    }
                }
            }
        }
        break;
    case JS_CLASS_INT16_ARRAY:
        if (is_int && (int16_t)v64 == v64)
            goto scan16;
        break;
    case JS_CLASS_UINT16_ARRAY:
        if (is_int && (uint16_t)v64 == v64) {
            const uint16_t *pv;
            uint16_t v;
        scan16:
            pv = p->u.array.u.uint16Pointer;
            v = v64;
            for (; k != stop; k += inc) {
                if (pv[k] == v) {
                    result = k;
                    break;
                }
            }
        }
        break;
    case JS_CLASS_INT32_ARRAY:
        if (is_int && (int32_t)v64 == v64)
            goto scan32;
        break;
    case JS_CLASS_UINT32_ARRAY:
        if (is_int && (uint32_t)v64 == v64) {
            const uint32_t *pv;
            uint32_t v;
        scan32:
            pv = p->u.array.u.uint32Pointer;
            v = v64;
            for (; k != stop; k += inc) {
                if (pv[k] == v) {
                    result = k;
                    break;
                }
            }
        }
        break;
    case JS_CLASS_FLOAT16_ARRAY:
        if (isBigint)
            break;
        if (isnan(d)) {
            const uint16_t *pv = p->u.array.u.fp16Pointer;
            /* special case: indexOf returns -1, includes finds NaN */
            if (special != specialIncludes)
                goto done;
            for (; k != stop; k += inc) {
                if (isfp16nan(pv[k])) {
                    result = k;
                    break;
                }
            }
        } else if (d == 0) {
            // special case: includes also finds negative zero
            const uint16_t *pv = p->u.array.u.fp16Pointer;
            for (; k != stop; k += inc) {
                if (isfp16zero(pv[k])) {
                    result = k;
                    break;
                }
            }
        } else if (hf = tofp16(d), d == fromfp16(hf)) {
            const uint16_t *pv = p->u.array.u.fp16Pointer;
            for (; k != stop; k += inc) {
                if (pv[k] == hf) {
                    result = k;
                    break;
                }
            }
        }
        break;
    case JS_CLASS_FLOAT32_ARRAY:
        if (isBigint)
            break;
        if (isnan(d)) {
            const float *pv = p->u.array.u.floatPointer;
            /* special case: indexOf returns -1, includes finds NaN */
            if (special != specialIncludes)
                goto done;
            for (; k != stop; k += inc) {
                if (isnan(pv[k])) {
                    result = k;
                    break;
                }
            }
        } else if ((f = (float)d) == d) {
            const float *pv = p->u.array.u.floatPointer;
            for (; k != stop; k += inc) {
                if (pv[k] == f) {
                    result = k;
                    break;
                }
            }
        }
        break;
    case JS_CLASS_FLOAT64_ARRAY:
        if (isBigint)
            break;
        if (isnan(d)) {
            const double *pv = p->u.array.u.doublePointer;
            /* special case: indexOf returns -1, includes finds NaN */
            if (special != specialIncludes)
                goto done;
            for (; k != stop; k += inc) {
                if (isnan(pv[k])) {
                    result = k;
                    break;
                }
            }
        } else {
            const double *pv = p->u.array.u.doublePointer;
            for (; k != stop; k += inc) {
                if (pv[k] == d) {
                    result = k;
                    break;
                }
            }
        }
        break;
    case JS_CLASS_BIG_INT64_ARRAY:
        if (isBigint) {
            goto scan64;
        }
        break;
    case JS_CLASS_BIG_UINT64_ARRAY:
        if (isBigint) {
            const uint64_t *pv;
            uint64_t v;
        scan64:
            pv = p->u.array.u.uint64Pointer;
            v = v64;
            for (; k != stop; k += inc) {
                if (pv[k] == v) {
                    result = k;
                    break;
                }
            }
        }
        break;
    }

done:
    if (special == specialIncludes)
        return context->NewBool(result >= 0);
    else
        return context->NewInt32(result);

exception:
    return JS_EXCEPTION;
}

static JSValue jsTypedArrayJoin(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues, int toLocaleString)
{
    JSValue sep = JS_UNDEFINED, el;
    StringBuffer bS, *b = &bS;
    JSString *s = NULL;
    JSObject *p;
    int i, length, oldlen, newlen;
    int c;

    p = getTypedArray(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    if (typedArrayIsOob(p))
        return context->ThrowTypeErrorArrayBufferOOB();
    length = oldlen = newlen = p->u.array.count;

    c = ',';    /* default separator */
    if (!toLocaleString && argumentCount > 0 && !JS_IsUndefined(argumentValues[0])) {
        sep = context->ToString(argumentValues[0]);
        if (JS_IsException(sep))
            goto exception;
        s = JS_VALUE_GET_STRING(sep);
        if (s->length == 1 && !s->isWideChar)
            c = s->u.str8[0];
        else
            c = -1;
        // ToString(sep) can detach or resize the arraybuffer as a side effect
        newlen = p->u.array.count;
        length = minimumInt(length, newlen);
    }
    stringBufferInitialize(context, b, 0);

    /* XXX: optimize with direct access */
    for(i = 0; i < length; i++) {
        if (i > 0) {
            if (c >= 0) {
                if (stringBufferPutc8(b, c))
                    goto fail;
            } else {
                if (stringBufferConcat(b, s, 0, s->length))
                    goto fail;
            }
        }
        el = context->GetPropertyUint32(thisValue, i);
        /* Can return undefined for example if the typed array is detached */
        if (!JS_IsNull(el) && !JS_IsUndefined(el)) {
            if (JS_IsException(el))
                goto fail;
            if (toLocaleString) {
                el = JS_ToLocaleStringFree(context, el, argumentCount, argumentValues);
            }
            if (stringBufferConcatValueFree(b, el))
                goto fail;
        }
    }

    // add extra separators in case RAB was resized by evil .valueOf method
    i = maximumInt(1, newlen);
    for(/*empty*/; i < oldlen; i++) {
        if (c >= 0) {
            if (stringBufferPutc8(b, c))
                goto fail;
        } else {
            if (stringBufferConcat(b, s, 0, s->length))
                goto fail;
        }
    }

    context->FreeValue(sep);
    return stringBufferEnd(b);

fail:
    stringBufferFree(b);
    context->FreeValue(sep);
exception:
    return JS_EXCEPTION;
}

static JSValue jsTypedArrayReverse(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSObject *p;
    int length;

    p = getTypedArray(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    if (validateTypedArray2(context, p, TRUE))
        return JS_EXCEPTION;
    length = p->u.array.count;

    if (length > 0) {
        p = JS_VALUE_GET_OBJ(thisValue);
        switch (typedArraySizeLog2(p->class_id)) {
        case 0:
            {
                uint8_t *p1 = p->u.array.u.uint8Pointer;
                uint8_t *p2 = p1 + length - 1;
                while (p1 < p2) {
                    uint8_t v = *p1;
                    *p1++ = *p2;
                    *p2-- = v;
                }
            }
            break;
        case 1:
            {
                uint16_t *p1 = p->u.array.u.uint16Pointer;
                uint16_t *p2 = p1 + length - 1;
                while (p1 < p2) {
                    uint16_t v = *p1;
                    *p1++ = *p2;
                    *p2-- = v;
                }
            }
            break;
        case 2:
            {
                uint32_t *p1 = p->u.array.u.uint32Pointer;
                uint32_t *p2 = p1 + length - 1;
                while (p1 < p2) {
                    uint32_t v = *p1;
                    *p1++ = *p2;
                    *p2-- = v;
                }
            }
            break;
        case 3:
            {
                uint64_t *p1 = p->u.array.u.uint64Pointer;
                uint64_t *p2 = p1 + length - 1;
                while (p1 < p2) {
                    uint64_t v = *p1;
                    *p1++ = *p2;
                    *p2-- = v;
                }
            }
            break;
        default:
            return context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_typed_array_reverse: unhandled size_log2");
        }
    }
    return context->DupValue(thisValue);
}

static JSValue js_typed_array_toReversed(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    JSValue array, returnValue;
    JSObject *p;

    p = getTypedArray(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    array = jsTypedArrayConstructorTypedArray(context, JS_UNDEFINED, thisValue,
                                        p->class_id, p->u.array.count);
    if (JS_IsException(array))
        return JS_EXCEPTION;
    returnValue = jsTypedArrayReverse(context, array, argumentCount, argumentValues);
    context->FreeValue(array);
    return returnValue;
}

static void sliceMemcpy(uint8_t *destination, const uint8_t *source, size_t length)
{
    if (destination + length <= source || destination >= source + length) {
        /* no overlap: can use memcpy */
        memcpy(destination, source, length);
    } else {
        /* otherwise the spec mandates byte copy */
        while (length-- != 0)
            *destination++ = *source++;
    }
}

static JSValue jsTypedArraySlice(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst arguments[2];
    JSValue array, value;
    JSObject *p, *p1;
    int n, length, start, final, count, shift, space;

    array = JS_UNDEFINED;
    p = getTypedArray(context, thisValue);
    if (!p)
        goto exception;
    if (typedArrayIsOob(p))
        return context->ThrowTypeErrorArrayBufferOOB();
    length = p->u.array.count;

    if (JS_ToInt32Clamp(context, &start, argumentValues[0], 0, length, length))
        goto exception;
    final = length;
    if (!JS_IsUndefined(argumentValues[1])) {
        if (JS_ToInt32Clamp(context, &final, argumentValues[1], 0, length, length))
            goto exception;
    }
    count = maximumInt(final - start, 0);

    shift = typedArraySizeLog2(p->class_id);

    arguments[0] = thisValue;
    arguments[1] = context->NewInt32(count);
    array = js_typed_array___speciesCreate(context, JS_UNDEFINED, 2, arguments, TRUE);
    if (JS_IsException(array))
        goto exception;

    if (count > 0) {
        if (validateTypedArray(context, thisValue)
        ||  validateTypedArray(context, array))
            goto exception;

        p1 = getTypedArray(context, array);
        space = maximumInt(0, p->u.array.count - start);
        count = minimumInt(count, space);
        if (p1 != NULL && p->class_id == p1->class_id) {
            sliceMemcpy(p1->u.array.u.uint8Pointer,
                         p->u.array.u.uint8Pointer + (start << shift),
                         count << shift);
        } else {
            for (n = 0; n < count; n++) {
                value = JS_GetPropertyValue(context, thisValue, context->NewInt32(start + n));
                if (JS_IsException(value))
                    goto exception;
                if (JS_SetPropertyValue(context, array, context->NewInt32(n), value,
                                        JS_PROP_THROW) < 0)
                    goto exception;
            }
        }
    }
    return array;

 exception:
    context->FreeValue(array);
    return JS_EXCEPTION;
}

static JSValue jsTypedArraySubarray(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst arguments[4];
    JSValue array, typedArrayBuffer;
    JSTypedArray *ta;
    JSObject *p;
    int length, start, final, count, shift, offset;
    BOOL is_auto;
        
    p = getTypedArray(context, thisValue);
    if (!p)
        goto exception;
    length = p->u.array.count;
    if (JS_ToInt32Clamp(context, &start, argumentValues[0], 0, length, length))
        goto exception;

    shift = typedArraySizeLog2(p->class_id);
    ta = p->u.typedArray;
    /* Read byteOffset (ta->offset) even if detached */
    offset = ta->offset + (start << shift);

    final = length;
    if (JS_IsUndefined(argumentValues[1])) {
        is_auto = ta->trackRab;
    } else {
        is_auto = FALSE;
        if (JS_ToInt32Clamp(context, &final, argumentValues[1], 0, length, length))
            goto exception;
    } 
    count = maximumInt(final - start, 0);
    typedArrayBuffer = jsTypedArrayGetBuffer(context, thisValue);
    if (JS_IsException(typedArrayBuffer))
        goto exception;
    arguments[0] = thisValue;
    arguments[1] = typedArrayBuffer;
    arguments[2] = context->NewInt32(offset);
    arguments[3] = context->NewInt32(count);
    array = js_typed_array___speciesCreate(context, JS_UNDEFINED, is_auto ? 3 : 4, arguments, FALSE);
    context->FreeValue(typedArrayBuffer);
    return array;

 exception:
    return JS_EXCEPTION;
}

/* TypedArray.prototype.sort */

static int jsCompareDoubles(double x, double y)
{
    if (isnan(x))    return isnan(y) ? 0 : +1;
    if (isnan(y))    return -1;
    if (x < y)       return -1;
    if (x > y)       return 1;
    if (x != 0)      return 0;
    if (signbit(x))  return signbit(y) ? 0 : -1;
    else             return signbit(y) ? 1 : 0;
}

static int js_TA_cmp_int8(const void *a, const void *b, void *opaque) {
    return *(const int8_t *)a - *(const int8_t *)b;
}

static int js_TA_cmp_uint8(const void *a, const void *b, void *opaque) {
    return *(const uint8_t *)a - *(const uint8_t *)b;
}

static int js_TA_cmp_int16(const void *a, const void *b, void *opaque) {
    return *(const int16_t *)a - *(const int16_t *)b;
}

static int js_TA_cmp_uint16(const void *a, const void *b, void *opaque) {
    return *(const uint16_t *)a - *(const uint16_t *)b;
}

static int js_TA_cmp_int32(const void *a, const void *b, void *opaque) {
    int32_t x = *(const int32_t *)a;
    int32_t y = *(const int32_t *)b;
    return (y < x) - (y > x);
}

static int js_TA_cmp_uint32(const void *a, const void *b, void *opaque) {
    uint32_t x = *(const uint32_t *)a;
    uint32_t y = *(const uint32_t *)b;
    return (y < x) - (y > x);
}

static int js_TA_cmp_int64(const void *a, const void *b, void *opaque) {
    int64_t x = *(const int64_t *)a;
    int64_t y = *(const int64_t *)b;
    return (y < x) - (y > x);
}

static int js_TA_cmp_uint64(const void *a, const void *b, void *opaque) {
    uint64_t x = *(const uint64_t *)a;
    uint64_t y = *(const uint64_t *)b;
    return (y < x) - (y > x);
}

static int js_TA_cmp_float16(const void *a, const void *b, void *opaque) {
    return jsCompareDoubles(fromfp16(*(const uint16_t *)a),
                          fromfp16(*(const uint16_t *)b));
}

static int js_TA_cmp_float32(const void *a, const void *b, void *opaque) {
    return jsCompareDoubles(*(const float *)a, *(const float *)b);
}

static int js_TA_cmp_float64(const void *a, const void *b, void *opaque) {
    return jsCompareDoubles(*(const double *)a, *(const double *)b);
}

static JSValue js_TA_get_int8(JSContext *context, const void *a) {
    return context->NewInt32(*(const int8_t *)a);
}

static JSValue js_TA_get_uint8(JSContext *context, const void *a) {
    return context->NewInt32(*(const uint8_t *)a);
}

static JSValue js_TA_get_int16(JSContext *context, const void *a) {
    return context->NewInt32(*(const int16_t *)a);
}

static JSValue js_TA_get_uint16(JSContext *context, const void *a) {
    return context->NewInt32(*(const uint16_t *)a);
}

static JSValue js_TA_get_int32(JSContext *context, const void *a) {
    return context->NewInt32(*(const int32_t *)a);
}

static JSValue js_TA_get_uint32(JSContext *context, const void *a) {
    return context->NewUint32(*(const uint32_t *)a);
}

static JSValue js_TA_get_int64(JSContext *context, const void *a) {
    return context->NewBigInt64(*(int64_t *)a);
}

static JSValue js_TA_get_uint64(JSContext *context, const void *a) {
    return context->NewBigUint64(*(uint64_t *)a);
}

static JSValue js_TA_get_float16(JSContext *context, const void *a) {
    return __JS_NewFloat64(context, fromfp16(*(const uint16_t *)a));
}

static JSValue js_TA_get_float32(JSContext *context, const void *a) {
    return __JS_NewFloat64(context, *(const float *)a);
}

static JSValue js_TA_get_float64(JSContext *context, const void *a) {
    return __JS_NewFloat64(context, *(const double *)a);
}

struct TA_sort_context {
    JSContext *context;
    int exception; /* 1 = exception, 2 = detached typed array */
    uint8_t *array;
    JSValueConst cmp;
    JSValue (*getfun)(JSContext *context, const void *a);
    int elt_size;
};

static int js_TA_cmp_generic(const void *a, const void *b, void *opaque) {
    struct TA_sort_context *psc = (struct TA_sort_context *)opaque;
    JSContext *context = psc->context;
    uint32_t aIndex, bIndex;
    JSValueConst argumentValues[2];
    JSValue result;
    int cmp;
    
    cmp = 0;
    if (!psc->exception) {
        /* Note: the typed array can be detached without causing an
           error */
        aIndex = *(uint32_t *)a;
        bIndex = *(uint32_t *)b;
        argumentValues[0] = psc->getfun(context, psc->array +
                              aIndex * (size_t)psc->elt_size);
        argumentValues[1] = psc->getfun(context, psc->array +
                              bIndex * (size_t)(psc->elt_size));
        result = context->Call(psc->cmp, JS_UNDEFINED, 2, argumentValues);
        if (JS_IsException(result)) {
            psc->exception = 1;
            goto done;
        }
        if (result.tag() == JS_TAG_INT) {
            int value = result.as_int();
            cmp = (value > 0) - (value < 0);
        } else {
            double value;
            if (JS_ToFloat64Free(context, &value, result) < 0) {
                psc->exception = 1;
                goto done;
            } else {
                cmp = (value > 0) - (value < 0);
            }
        }
        if (cmp == 0) {
            /* make sort stable: compare array offsets */
            cmp = (aIndex > bIndex) - (aIndex < bIndex);
        }
    done:
        context->FreeValue((JSValue)argumentValues[0]);
        context->FreeValue((JSValue)argumentValues[1]);
    }
    return cmp;
}

static JSValue jsTypedArraySort(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSObject *p;
    int length;
    size_t elt_size;
    struct TA_sort_context tsc;
    int (*cmpfun)(const void *a, const void *b, void *opaque);

    tsc.context = context;
    tsc.exception = 0;
    tsc.cmp = argumentValues[0];

    if (!JS_IsUndefined(tsc.cmp) && checkFunction(context, tsc.cmp))
        return JS_EXCEPTION;

    p = getTypedArray(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    if (validateTypedArray2(context, p, TRUE))
        return JS_EXCEPTION;
    length = p->u.array.count;

    if (length > 1) {
        p = JS_VALUE_GET_OBJ(thisValue);
        switch (p->class_id) {
        case JS_CLASS_INT8_ARRAY:
            tsc.getfun = js_TA_get_int8;
            cmpfun = js_TA_cmp_int8;
            break;
        case JS_CLASS_UINT8C_ARRAY:
        case JS_CLASS_UINT8_ARRAY:
            tsc.getfun = js_TA_get_uint8;
            cmpfun = js_TA_cmp_uint8;
            break;
        case JS_CLASS_INT16_ARRAY:
            tsc.getfun = js_TA_get_int16;
            cmpfun = js_TA_cmp_int16;
            break;
        case JS_CLASS_UINT16_ARRAY:
            tsc.getfun = js_TA_get_uint16;
            cmpfun = js_TA_cmp_uint16;
            break;
        case JS_CLASS_INT32_ARRAY:
            tsc.getfun = js_TA_get_int32;
            cmpfun = js_TA_cmp_int32;
            break;
        case JS_CLASS_UINT32_ARRAY:
            tsc.getfun = js_TA_get_uint32;
            cmpfun = js_TA_cmp_uint32;
            break;
        case JS_CLASS_BIG_INT64_ARRAY:
            tsc.getfun = js_TA_get_int64;
            cmpfun = js_TA_cmp_int64;
            break;
        case JS_CLASS_BIG_UINT64_ARRAY:
            tsc.getfun = js_TA_get_uint64;
            cmpfun = js_TA_cmp_uint64;
            break;
        case JS_CLASS_FLOAT16_ARRAY:
            tsc.getfun = js_TA_get_float16;
            cmpfun = js_TA_cmp_float16;
            break;
        case JS_CLASS_FLOAT32_ARRAY:
            tsc.getfun = js_TA_get_float32;
            cmpfun = js_TA_cmp_float32;
            break;
        case JS_CLASS_FLOAT64_ARRAY:
            tsc.getfun = js_TA_get_float64;
            cmpfun = js_TA_cmp_float64;
            break;
        default:
            return context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_typed_array_sort: unhandled class_id");
        }
        elt_size = 1 << typedArraySizeLog2(p->class_id);
        if (!JS_IsUndefined(tsc.cmp)) {
            uint32_t *arrayIndex;
            void *array;
            size_t i, j;

            /* the array must be copied because the comparison
               function may modify it */
            array = context->MallocArray(length, elt_size);
            if (!array)
                return JS_EXCEPTION;
            memcpy(array, p->u.array.u.pointer, length * elt_size);
            
            /* array_idx is needed to have a stable sort */
            arrayIndex = (uint32_t *)context->MallocArray(length, sizeof(arrayIndex[0]));
            if (!arrayIndex) {
                context->Free(array);
                return JS_EXCEPTION;
            }
            for(i = 0; i < length; i++)
                arrayIndex[i] = i;
            tsc.elt_size = elt_size;
            tsc.array = (uint8_t *)array;
            rqsort(arrayIndex, length, sizeof(arrayIndex[0]),
                   js_TA_cmp_generic, &tsc);
            if (tsc.exception) {
                if (tsc.exception == 1) {
                    context->Free(arrayIndex);
                    context->Free(array);
                    return JS_EXCEPTION;
                }
                /* detached typed array during the sort: no error */
            } else {
                void *arrayPointer = p->u.array.u.pointer;
                length = minimumInt(length, p->u.array.count);
                switch(elt_size) {
                case 1:
                    for(i = 0; i < length; i++) {
                        j = arrayIndex[i];
                        ((uint8_t *)arrayPointer)[i] = ((uint8_t *)array)[j];
                    }
                    break;
                case 2:
                    for(i = 0; i < length; i++) {
                        j = arrayIndex[i];
                        ((uint16_t *)arrayPointer)[i] = ((uint16_t *)array)[j];
                    }
                    break;
                case 4:
                    for(i = 0; i < length; i++) {
                        j = arrayIndex[i];
                        ((uint32_t *)arrayPointer)[i] = ((uint32_t *)array)[j];
                    }
                    break;
                case 8:
                    for(i = 0; i < length; i++) {
                        j = arrayIndex[i];
                        ((uint64_t *)arrayPointer)[i] = ((uint64_t *)array)[j];
                    }
                    break;
                default:
                    context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_typed_array_sort: unhandled elt_size");
                    context->Free(arrayIndex);
                    context->Free(array);
                    return JS_EXCEPTION;
                }
            }
            context->Free(arrayIndex);
            context->Free(array);
        } else {
            rqsort(p->u.array.u.pointer, length, elt_size, cmpfun, &tsc);
            if (tsc.exception)
                return JS_EXCEPTION;
        }
    }
    return context->DupValue(thisValue);
}

static JSValue js_typed_array_toSorted(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    JSValue array, returnValue;
    JSObject *p;

    p = getTypedArray(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    array = jsTypedArrayConstructorTypedArray(context, JS_UNDEFINED, thisValue,
                                        p->class_id, p->u.array.count);
    if (JS_IsException(array))
        return JS_EXCEPTION;
    returnValue = jsTypedArraySort(context, array, argumentCount, argumentValues);
    context->FreeValue(array);
    return returnValue;
}

/* Uint8Array base64/hex (tc39 proposal-arraybuffer-base64) */

enum {
    B64_ALPHABET_BASE64 = 0,
    B64_ALPHABET_BASE64URL = 1,
};

enum {
    B64_LAST_LOOSE = 0,
    B64_LAST_STRICT = 1,
    B64_LAST_STOP_BEFORE_PARTIAL = 2,
};

static const unsigned char b64Enc[64] = {
    'A','B','C','D','E','F','G','H','I','J','K','L','M','N','O','P',
    'Q','R','S','T','U','V','W','X','Y','Z',
    'a','b','c','d','e','f','g','h','i','j','k','l','m','n','o','p',
    'q','r','s','t','u','v','w','x','y','z',
    '0','1','2','3','4','5','6','7','8','9',
    '+','/'
};

static const unsigned char b64urlEnc[64] = {
    'A','B','C','D','E','F','G','H','I','J','K','L','M','N','O','P',
    'Q','R','S','T','U','V','W','X','Y','Z',
    'a','b','c','d','e','f','g','h','i','j','k','l','m','n','o','p',
    'q','r','s','t','u','v','w','x','y','z',
    '0','1','2','3','4','5','6','7','8','9',
    '-','_'
};

#define K_WS 64
#define K_ER 65

static const uint8_t b64Dec[256] = {
 [  0]=K_ER, [  1]=K_ER, [  2]=K_ER, [  3]=K_ER, [  4]=K_ER, [  5]=K_ER, [  6]=K_ER, [  7]=K_ER,
 [  8]=K_ER, [  9]=K_WS, [ 10]=K_WS, [ 11]=K_ER, [ 12]=K_WS, [ 13]=K_WS, [ 14]=K_ER, [ 15]=K_ER,
 [ 16]=K_ER, [ 17]=K_ER, [ 18]=K_ER, [ 19]=K_ER, [ 20]=K_ER, [ 21]=K_ER, [ 22]=K_ER, [ 23]=K_ER,
 [ 24]=K_ER, [ 25]=K_ER, [ 26]=K_ER, [ 27]=K_ER, [ 28]=K_ER, [ 29]=K_ER, [ 30]=K_ER, [ 31]=K_ER,
 [' ']=K_WS, ['!']=K_ER, ['"']=K_ER, ['#']=K_ER, ['$']=K_ER, ['%']=K_ER, ['&']=K_ER, [ 39]=K_ER,
 ['(']=K_ER, [')']=K_ER, ['*']=K_ER, ['+']=  62, [',']=K_ER, ['-']=K_ER, ['.']=K_ER, ['/']=  63,
 ['0']=  52, ['1']=  53, ['2']=  54, ['3']=  55, ['4']=  56, ['5']=  57, ['6']=  58, ['7']=  59,
 ['8']=  60, ['9']=  61, [':']=K_ER, [';']=K_ER, ['<']=K_ER, ['=']=K_ER, ['>']=K_ER, ['?']=K_ER,
 ['@']=K_ER, ['A']=   0, ['B']=   1, ['C']=   2, ['D']=   3, ['E']=   4, ['F']=   5, ['G']=   6,
 ['H']=   7, ['I']=   8, ['J']=   9, ['K']=  10, ['L']=  11, ['M']=  12, ['N']=  13, ['O']=  14,
 ['P']=  15, ['Q']=  16, ['R']=  17, ['S']=  18, ['T']=  19, ['U']=  20, ['V']=  21, ['W']=  22,
 ['X']=  23, ['Y']=  24, ['Z']=  25, ['[']=K_ER, [ 92]=K_ER, [']']=K_ER, ['^']=K_ER, ['_']=K_ER,
 ['`']=K_ER, ['a']=  26, ['b']=  27, ['c']=  28, ['d']=  29, ['e']=  30, ['f']=  31, ['g']=  32,
 ['h']=  33, ['i']=  34, ['j']=  35, ['k']=  36, ['l']=  37, ['m']=  38, ['n']=  39, ['o']=  40,
 ['p']=  41, ['q']=  42, ['r']=  43, ['s']=  44, ['t']=  45, ['u']=  46, ['v']=  47, ['w']=  48,
 ['x']=  49, ['y']=  50, ['z']=  51, ['{']=K_ER, ['|']=K_ER, ['}']=K_ER, ['~']=K_ER, [127]=K_ER,
 [128]=K_ER, [129]=K_ER, [130]=K_ER, [131]=K_ER, [132]=K_ER, [133]=K_ER, [134]=K_ER, [135]=K_ER,
 [136]=K_ER, [137]=K_ER, [138]=K_ER, [139]=K_ER, [140]=K_ER, [141]=K_ER, [142]=K_ER, [143]=K_ER,
 [144]=K_ER, [145]=K_ER, [146]=K_ER, [147]=K_ER, [148]=K_ER, [149]=K_ER, [150]=K_ER, [151]=K_ER,
 [152]=K_ER, [153]=K_ER, [154]=K_ER, [155]=K_ER, [156]=K_ER, [157]=K_ER, [158]=K_ER, [159]=K_ER,
 [160]=K_ER, [161]=K_ER, [162]=K_ER, [163]=K_ER, [164]=K_ER, [165]=K_ER, [166]=K_ER, [167]=K_ER,
 [168]=K_ER, [169]=K_ER, [170]=K_ER, [171]=K_ER, [172]=K_ER, [173]=K_ER, [174]=K_ER, [175]=K_ER,
 [176]=K_ER, [177]=K_ER, [178]=K_ER, [179]=K_ER, [180]=K_ER, [181]=K_ER, [182]=K_ER, [183]=K_ER,
 [184]=K_ER, [185]=K_ER, [186]=K_ER, [187]=K_ER, [188]=K_ER, [189]=K_ER, [190]=K_ER, [191]=K_ER,
 [192]=K_ER, [193]=K_ER, [194]=K_ER, [195]=K_ER, [196]=K_ER, [197]=K_ER, [198]=K_ER, [199]=K_ER,
 [200]=K_ER, [201]=K_ER, [202]=K_ER, [203]=K_ER, [204]=K_ER, [205]=K_ER, [206]=K_ER, [207]=K_ER,
 [208]=K_ER, [209]=K_ER, [210]=K_ER, [211]=K_ER, [212]=K_ER, [213]=K_ER, [214]=K_ER, [215]=K_ER,
 [216]=K_ER, [217]=K_ER, [218]=K_ER, [219]=K_ER, [220]=K_ER, [221]=K_ER, [222]=K_ER, [223]=K_ER,
 [224]=K_ER, [225]=K_ER, [226]=K_ER, [227]=K_ER, [228]=K_ER, [229]=K_ER, [230]=K_ER, [231]=K_ER,
 [232]=K_ER, [233]=K_ER, [234]=K_ER, [235]=K_ER, [236]=K_ER, [237]=K_ER, [238]=K_ER, [239]=K_ER,
 [240]=K_ER, [241]=K_ER, [242]=K_ER, [243]=K_ER, [244]=K_ER, [245]=K_ER, [246]=K_ER, [247]=K_ER,
 [248]=K_ER, [249]=K_ER, [250]=K_ER, [251]=K_ER, [252]=K_ER, [253]=K_ER, [254]=K_ER, [255]=K_ER,
};

static const uint8_t b64urlDec[256] = {
 [  0]=K_ER, [  1]=K_ER, [  2]=K_ER, [  3]=K_ER, [  4]=K_ER, [  5]=K_ER, [  6]=K_ER, [  7]=K_ER,
 [  8]=K_ER, [  9]=K_WS, [ 10]=K_WS, [ 11]=K_ER, [ 12]=K_WS, [ 13]=K_WS, [ 14]=K_ER, [ 15]=K_ER,
 [ 16]=K_ER, [ 17]=K_ER, [ 18]=K_ER, [ 19]=K_ER, [ 20]=K_ER, [ 21]=K_ER, [ 22]=K_ER, [ 23]=K_ER,
 [ 24]=K_ER, [ 25]=K_ER, [ 26]=K_ER, [ 27]=K_ER, [ 28]=K_ER, [ 29]=K_ER, [ 30]=K_ER, [ 31]=K_ER,
 [' ']=K_WS, ['!']=K_ER, ['"']=K_ER, ['#']=K_ER, ['$']=K_ER, ['%']=K_ER, ['&']=K_ER, [ 39]=K_ER,
 ['(']=K_ER, [')']=K_ER, ['*']=K_ER, ['+']=K_ER, [',']=K_ER, ['-']=  62, ['.']=K_ER, ['/']=K_ER,
 ['0']=  52, ['1']=  53, ['2']=  54, ['3']=  55, ['4']=  56, ['5']=  57, ['6']=  58, ['7']=  59,
 ['8']=  60, ['9']=  61, [':']=K_ER, [';']=K_ER, ['<']=K_ER, ['=']=K_ER, ['>']=K_ER, ['?']=K_ER,
 ['@']=K_ER, ['A']=   0, ['B']=   1, ['C']=   2, ['D']=   3, ['E']=   4, ['F']=   5, ['G']=   6,
 ['H']=   7, ['I']=   8, ['J']=   9, ['K']=  10, ['L']=  11, ['M']=  12, ['N']=  13, ['O']=  14,
 ['P']=  15, ['Q']=  16, ['R']=  17, ['S']=  18, ['T']=  19, ['U']=  20, ['V']=  21, ['W']=  22,
 ['X']=  23, ['Y']=  24, ['Z']=  25, ['[']=K_ER, [ 92]=K_ER, [']']=K_ER, ['^']=K_ER, ['_']=  63,
 ['`']=K_ER, ['a']=  26, ['b']=  27, ['c']=  28, ['d']=  29, ['e']=  30, ['f']=  31, ['g']=  32,
 ['h']=  33, ['i']=  34, ['j']=  35, ['k']=  36, ['l']=  37, ['m']=  38, ['n']=  39, ['o']=  40,
 ['p']=  41, ['q']=  42, ['r']=  43, ['s']=  44, ['t']=  45, ['u']=  46, ['v']=  47, ['w']=  48,
 ['x']=  49, ['y']=  50, ['z']=  51, ['{']=K_ER, ['|']=K_ER, ['}']=K_ER, ['~']=K_ER, [127]=K_ER,
 [128]=K_ER, [129]=K_ER, [130]=K_ER, [131]=K_ER, [132]=K_ER, [133]=K_ER, [134]=K_ER, [135]=K_ER,
 [136]=K_ER, [137]=K_ER, [138]=K_ER, [139]=K_ER, [140]=K_ER, [141]=K_ER, [142]=K_ER, [143]=K_ER,
 [144]=K_ER, [145]=K_ER, [146]=K_ER, [147]=K_ER, [148]=K_ER, [149]=K_ER, [150]=K_ER, [151]=K_ER,
 [152]=K_ER, [153]=K_ER, [154]=K_ER, [155]=K_ER, [156]=K_ER, [157]=K_ER, [158]=K_ER, [159]=K_ER,
 [160]=K_ER, [161]=K_ER, [162]=K_ER, [163]=K_ER, [164]=K_ER, [165]=K_ER, [166]=K_ER, [167]=K_ER,
 [168]=K_ER, [169]=K_ER, [170]=K_ER, [171]=K_ER, [172]=K_ER, [173]=K_ER, [174]=K_ER, [175]=K_ER,
 [176]=K_ER, [177]=K_ER, [178]=K_ER, [179]=K_ER, [180]=K_ER, [181]=K_ER, [182]=K_ER, [183]=K_ER,
 [184]=K_ER, [185]=K_ER, [186]=K_ER, [187]=K_ER, [188]=K_ER, [189]=K_ER, [190]=K_ER, [191]=K_ER,
 [192]=K_ER, [193]=K_ER, [194]=K_ER, [195]=K_ER, [196]=K_ER, [197]=K_ER, [198]=K_ER, [199]=K_ER,
 [200]=K_ER, [201]=K_ER, [202]=K_ER, [203]=K_ER, [204]=K_ER, [205]=K_ER, [206]=K_ER, [207]=K_ER,
 [208]=K_ER, [209]=K_ER, [210]=K_ER, [211]=K_ER, [212]=K_ER, [213]=K_ER, [214]=K_ER, [215]=K_ER,
 [216]=K_ER, [217]=K_ER, [218]=K_ER, [219]=K_ER, [220]=K_ER, [221]=K_ER, [222]=K_ER, [223]=K_ER,
 [224]=K_ER, [225]=K_ER, [226]=K_ER, [227]=K_ER, [228]=K_ER, [229]=K_ER, [230]=K_ER, [231]=K_ER,
 [232]=K_ER, [233]=K_ER, [234]=K_ER, [235]=K_ER, [236]=K_ER, [237]=K_ER, [238]=K_ER, [239]=K_ER,
 [240]=K_ER, [241]=K_ER, [242]=K_ER, [243]=K_ER, [244]=K_ER, [245]=K_ER, [246]=K_ER, [247]=K_ER,
 [248]=K_ER, [249]=K_ER, [250]=K_ER, [251]=K_ER, [252]=K_ER, [253]=K_ER, [254]=K_ER, [255]=K_ER,
};
 
static size_t b64Encode(const uint8_t *source, size_t length, char *destination,
                         const unsigned char *alpha)
{
    size_t i, j;

    for (i = 0, j = 0; i + 3 <= length; i += 3, j += 4) {
        uint32_t v = 65536*source[i] + 256*source[i + 1] + source[i + 2];
        destination[j + 0] = alpha[(v >> 18) & 63];
        destination[j + 1] = alpha[(v >> 12) & 63];
        destination[j + 2] = alpha[(v >> 6) & 63];
        destination[j + 3] = alpha[v & 63];
    }

    size_t rem = length - i;
    if (rem == 1) {
        uint32_t v = 65536*source[i];
        destination[j++] = alpha[(v >> 18) & 63];
        destination[j++] = alpha[(v >> 12) & 63];
        destination[j++] = '=';
        destination[j++] = '=';
    } else if (rem == 2) {
        uint32_t v = 65536*source[i] + 256*source[i + 1];
        destination[j++] = alpha[(v >> 18) & 63];
        destination[j++] = alpha[(v >> 12) & 63];
        destination[j++] = alpha[(v >> 6) & 63];
        destination[j++] = '=';
    }
    return j;
}

static size_t b64SkipWs(const char *source, size_t length, size_t index,
                          const uint8_t *decTable)
{
    while (index < length && decTable[(unsigned char)source[index]] == K_WS)
        index++;
    return index;
}

/* Implements the FromBase64 abstract operation.
   src/src_len: the input string (must be ASCII/latin1)
   dst/max_len: output buffer
   flags: b64_flags or b64_flags_url (selects valid characters)
   last_chunk: B64_LAST_LOOSE, B64_LAST_STRICT, or B64_LAST_STOP_BEFORE_PARTIAL
   *p_read: set to number of input characters consumed
   *p_err: set to 1 on error, 0 on success
   Returns: number of bytes written to dst */
static size_t fromBase64(const char *source, size_t src_len,
                          uint8_t *destination, size_t max_len,
                          const uint8_t *decTable, int lastChunk,
                          size_t *pRead, int *pError)
{
    size_t read = 0, written = 0;
    uint32_t v, acc = 0;
    int seen = 0;
    size_t index = 0;
    uint8_t ch;
    
    *pError = 0;

    if (max_len == 0) {
        *pRead = 0;
        return 0;
    }

    for (;;) {
        if (seen == 0) {
            /* Fast path: decode complete groups of 4 valid characters.
               Breaks out on whitespace, padding, invalid chars, or capacity. */
            while (index + 4 <= src_len && written + 3 <= max_len) {
                uint32_t v0, v1, v2, v3;
                v0 = decTable[(unsigned char)source[index]];
                v1 = decTable[(unsigned char)source[index + 1]];
                v2 = decTable[(unsigned char)source[index + 2]];
                v3 = decTable[(unsigned char)source[index + 3]];
                if ((v0 | v1 | v2 | v3) >= 64)
                    break;
                v = (v0 << 18) | (v1 << 12) | (v2 << 6) | v3;
                destination[written]     = (uint8_t)(v >> 16);
                destination[written + 1] = (uint8_t)(v >> 8);
                destination[written + 2] = (uint8_t)(v);
                written += 3;
                index += 4;
            }
            read = index;
            
            if (written >= max_len) {
                *pRead = read;
                return written;
            }
        }
        
        /* Slow path: handle whitespace, padding, partial groups, capacity. */
        index = b64SkipWs(source, src_len, index, decTable);

        if (index == src_len) {
            if (seen > 0) {
                if (lastChunk == B64_LAST_STOP_BEFORE_PARTIAL) {
                    *pRead = read;
                    return written;
                }
                if (lastChunk == B64_LAST_STRICT) {
                    *pError = 1;
                    return 0;
                }
                /* loose */
                if (seen == 1) {
                    *pError = 1;
                    return 0;
                }
                break;
            }
            *pRead = src_len;
            return written;
        }

        ch = source[index++];

        if (ch == '=') {
            if (seen < 2) {
                *pError = 1;
                return 0;
            }
            index = b64SkipWs(source, src_len, index, decTable);
            if (seen == 2) {
                if (index == src_len) {
                    if (lastChunk == B64_LAST_STOP_BEFORE_PARTIAL) {
                        *pRead = read;
                        return written;
                    }
                    *pError = 1;
                    return 0;
                }
                if (source[index] == '=') {
                    index++;
                    index = b64SkipWs(source, src_len, index, decTable);
                } else {
                    *pError = 1;
                    return 0;
                }
            }
            /* After padding, only whitespace is allowed */
            if (index != src_len) {
                *pError = 1;
                return 0;
            }
            if (lastChunk == B64_LAST_STRICT) {
                uint32_t mask = (seen == 2) ? 0xF : 0x3;
                if (acc & mask) {
                    *pError = 1;
                    return 0;
                }
            }
            break;
        }

        v = decTable[ch];
        if (v >= 64) {
            *pError = 1;
            return 0;
        }

        /* Check remaining capacity before committing to this group */
        {
            size_t remaining = max_len - written;
            if ((remaining == 1 && seen == 2) ||
                    (remaining == 2 && seen == 3)) {
                *pRead = read;
                return written;
            }
        }

        acc = (acc << 6) | v;
        seen++;

        if (seen == 4) {
            destination[written]     = (uint8_t)(acc >> 16);
            destination[written + 1] = (uint8_t)(acc >> 8);
            destination[written + 2] = (uint8_t)(acc);
            written += 3;
            acc = 0;
            seen = 0;
            read = index;
            if (written >= max_len) {
                *pRead = read;
                return written;
            }
        }
    }

    if (seen == 2) {
        destination[written++] = (uint8_t)(acc >> 4);
    } else if (seen == 3) {
        destination[written]     = (uint8_t)(acc >> 10);
        destination[written + 1] = (uint8_t)(acc >> 2);
        written += 2;
    }
    *pRead = src_len;
    return written;
}

/* Hex helpers */
static const char u8aHexDigits[] = "0123456789abcdef";

static size_t u8aHexEncode(const uint8_t *source, size_t length, char *destination)
{
    for (size_t i = 0; i < length; i++) {
        destination[i * 2]     = u8aHexDigits[source[i] >> 4];
        destination[i * 2 + 1] = u8aHexDigits[source[i] & 0xF];
    }
    return length * 2;
}

/* Decode hex string to bytes.
   Returns bytes written. Sets *p_read to chars consumed, *p_err on error. */
static size_t u8aHexDecode(const char *source, size_t src_len,
                             uint8_t *destination, size_t max_len,
                             size_t *pRead, int *pError)
{
    size_t written = 0, i = 0;
    *pError = 0;

    if (src_len & 1) {
        *pError = 1;
        return 0;
    }

    while (i < src_len && written < max_len) {
        int hi = fromHex(source[i]);
        int lo = fromHex(source[i + 1]);
        if (hi < 0 || lo < 0) {
            *pError = 1;
            return 0;
        }
        destination[written++] = (uint8_t)((hi << 4) | lo);
        i += 2;
    }

    *pRead = i;
    return written;
}

static JSValue jsNewUint8array(JSContext *context, JSValue buffer)
{
    JSValue object;
    JSArrayBuffer *abuf;

    object = context->CreateFromConstructor(JS_UNDEFINED, JS_CLASS_UINT8_ARRAY);
    if (JS_IsException(object)) {
        context->FreeValue(buffer);
        return JS_EXCEPTION;
    }
    abuf = jsGetArrayBuffer(context, buffer);
    assert(abuf != NULL);
    if (typedArrayInitialize(context, object, buffer, 0, abuf->byte_length, /*track_rab*/FALSE)) {
        // 'buffer' is freed on error above.
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    return object;
}

JSValue JSContext::NewUint8Array(uint8_t *buffer, size_t length, JSFreeArrayBufferDataFunc *free_func, void *opaque, BOOL isShared)
{
    JSContext *context = this;
    JSClassID class_id =
        isShared ? JS_CLASS_SHARED_ARRAY_BUFFER : JS_CLASS_ARRAY_BUFFER;
    JSValue arrayBufferValue = jsArrayBufferConstructor3(context, JS_UNDEFINED, length, NULL,
                                                  class_id, buffer, free_func,
                                                  opaque, FALSE);
    if (JS_IsException(arrayBufferValue))
        return JS_EXCEPTION;
    return jsNewUint8array(context, arrayBufferValue);
}

JSValue JSContext::NewUint8ArrayCopy2(const uint8_t *buffer, size_t length, BOOL isImmutable)
{
    JSContext *context = this;
    JSValue arrayBufferValue = jsArrayBufferConstructor3(context, JS_UNDEFINED, length, NULL,
                                                  JS_CLASS_ARRAY_BUFFER,
                                                  (uint8_t *)buffer,
                                                  jsArrayBufferFree, NULL,
                                                  TRUE);
    if (JS_IsException(arrayBufferValue))
        return JS_EXCEPTION;
    if (isImmutable) {
        JS_SetImmutableArrayBuffer(arrayBufferValue, TRUE);
    }
    return jsNewUint8array(context, arrayBufferValue);
}

JSValue JSContext::NewUint8ArrayCopy(const uint8_t *buffer, size_t length)
{
    JSContext *context = this;
    return context->NewUint8ArrayCopy2(buffer, length, FALSE);
}

int JS_GetTypedArrayType(JSValueConst object)
{
    JSClassID class_id = JS_GetClassID(object);
    if (class_id >= JS_CLASS_UINT8C_ARRAY && class_id <= JS_CLASS_FLOAT64_ARRAY)
        return class_id - JS_CLASS_UINT8C_ARRAY;
    else
        return -1;
}

/* Validate that this_val is a Uint8Array (type check only, no detach check).
   Returns the JSObject pointer or NULL on error (throws). */
static JSObject *checkUint8array(JSContext *context, JSValueConst thisValue, BOOL is_write)
{
    JSObject *p;

    if (thisValue.tag() != JS_TAG_OBJECT)
        goto fail;
    p = JS_VALUE_GET_OBJ(thisValue);
    if (p->class_id != JS_CLASS_UINT8_ARRAY)
        goto fail;
    if (is_write && typedArrayIsImmutable(p)) {
        context->ThrowTypeErrorImmutableArrayBuffer();
        return NULL;
    }
    return p;
fail:
    context->ThrowTypeError("not a Uint8Array");
    return NULL;
}

/* Get the data pointer and length of a Uint8Array, checking for detached
   buffers. Must be called after options are read (per spec ordering).
   Returns 0 on success, -1 on error (throws). */
static int getUint8arrayBytes(JSContext *context, JSObject *p,
                                uint8_t **pdata, size_t *plen)
{
    if (typedArrayIsOob(p)) {
        context->ThrowTypeErrorArrayBufferOOB();
        *pdata = NULL; /* fail safe */
        *plen = 0;
        return -1;
    }
    *pdata = p->u.array.u.uint8Pointer;
    *plen = p->u.array.count;
    return 0;
}

/* Validate options is undefined or an object (GetOptionsObject).
   Returns 0 on success, -1 on error (throws). */
static int checkOptionsObject(JSContext *context, JSValueConst options)
{
    if (JS_IsUndefined(options))
        return 0;
    if (!JS_IsObject(options)) {
        context->ThrowTypeError("options must be an object");
        return -1;
    }
    return 0;
}

/* Parse the 'alphabet' option from an options object.
   Returns B64_ALPHABET_BASE64 or B64_ALPHABET_BASE64URL, or -1 on error. */
static int parseAlphabetOption(JSContext *context, JSValueConst options)
{
    JSValue value;
    const char *str;
    int returnValue;

    if (JS_IsUndefined(options))
        return B64_ALPHABET_BASE64;

    value = context->GetProperty(options, JS_ATOM_alphabet);
    if (JS_IsException(value))
        return -1;
    if (JS_IsUndefined(value))
        return B64_ALPHABET_BASE64;
    if (!JS_IsString(value)) {
        context->FreeValue(value);
        context->ThrowTypeError("expected string for alphabet");
        return -1;
    }

    str = context->ToCString(value);
    context->FreeValue(value);
    if (!str)
        return -1;

    if (!strcmp(str, "base64"))
        returnValue = B64_ALPHABET_BASE64;
    else if (!strcmp(str, "base64url"))
        returnValue = B64_ALPHABET_BASE64URL;
    else {
        context->ThrowTypeError("invalid alphabet");
        returnValue = -1;
    }
    context->FreeCString(str);
    return returnValue;
}

/* Parse the 'lastChunkHandling' option. Returns mode or -1 on error. */
static int parseLastChunkOption(JSContext *context, JSValueConst options)
{
    JSValue value;
    const char *str;
    int returnValue;

    if (JS_IsUndefined(options))
        return B64_LAST_LOOSE;

    value = context->GetProperty(options, JS_ATOM_lastChunkHandling);
    if (JS_IsException(value))
        return -1;
    if (JS_IsUndefined(value))
        return B64_LAST_LOOSE;
    if (!JS_IsString(value)) {
        context->FreeValue(value);
        context->ThrowTypeError("expected string for lastChunkHandling");
        return -1;
    }

    str = context->ToCString(value);
    context->FreeValue(value);
    if (!str)
        return -1;

    if (!strcmp(str, "loose"))
        returnValue = B64_LAST_LOOSE;
    else if (!strcmp(str, "strict"))
        returnValue = B64_LAST_STRICT;
    else if (!strcmp(str, "stop-before-partial"))
        returnValue = B64_LAST_STOP_BEFORE_PARTIAL;
    else {
        context->ThrowTypeError("invalid lastChunkHandling option");
        returnValue = -1;
    }
    context->FreeCString(str);
    return returnValue;
}

/* Uint8Array.prototype.toBase64([options]) */
static JSValue jsUint8arrayToBase64(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues)
{
    uint8_t *data;
    size_t length;
    JSValueConst options;
    JSObject *p;
    int alphabet, omitPadding;
    size_t outLength, written;
    JSString *ostr;
    char *destination;

    p = checkUint8array(context, thisValue, FALSE);
    if (!p)
        return JS_EXCEPTION;

    options = argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED;
    if (checkOptionsObject(context, options))
        return JS_EXCEPTION;
    alphabet = parseAlphabetOption(context, options);
    if (alphabet < 0)
        return JS_EXCEPTION;

    omitPadding = 0;
    if (!JS_IsUndefined(options)) {
        JSValue operationValue = context->GetProperty(options, JS_ATOM_omitPadding);
        if (JS_IsException(operationValue))
            return JS_EXCEPTION;
        omitPadding = context->ToBool(operationValue);
        context->FreeValue(operationValue);
    }

    if (getUint8arrayBytes(context, p, &data, &length))
        return JS_EXCEPTION;

    outLength = 4 * ((length + 2) / 3);

    if (unlikely(outLength > JS_STRING_LEN_MAX))
        return context->ThrowRangeError("output too large");

    ostr = jsAllocateString(context, outLength, 0);
    if (!ostr)
        return JS_EXCEPTION;

    destination = (char *)ostr->u.str8;
    written = b64Encode(data, length, destination,
                         alphabet == B64_ALPHABET_BASE64URL ? b64urlEnc : b64Enc);
    if (omitPadding) {
        while (written > 0 && destination[written - 1] == '=')
            written--;
    }
    destination[written] = '\0';

    ostr->length = written;
    return JS_MKPTR(JS_TAG_STRING, ostr);
}

/* Uint8Array.prototype.toHex() */
static JSValue jsUint8arrayToHex(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    uint8_t *data;
    size_t length, outLength;
    JSObject *p;
    JSString *ostr;

    p = checkUint8array(context, thisValue, FALSE);
    if (!p)
        return JS_EXCEPTION;
    if (getUint8arrayBytes(context, p, &data, &length))
        return JS_EXCEPTION;

    outLength = length * 2;
    if (unlikely(outLength > JS_STRING_LEN_MAX))
        return context->ThrowRangeError("output too large");

    ostr = jsAllocateString(context, outLength, 0);
    if (!ostr)
        return JS_EXCEPTION;

    u8aHexEncode(data, length, (char *)ostr->u.str8);
    ostr->u.str8[outLength] = '\0';
    return JS_MKPTR(JS_TAG_STRING, ostr);
}

/* Uint8Array.fromBase64(string[, options]) */
static JSValue jsUint8arrayFromBase64(JSContext *context, JSValueConst thisValue,
                                         int argumentCount, JSValueConst *argumentValues)
{
    const char *str;
    size_t str_len, readPosition, decodedLength, outCap;
    int alphabet, lastChunk, error;
    uint8_t *buffer;
    JSValue result;
    JSValueConst options;
    
    if (!JS_IsString(argumentValues[0]))
        return context->ThrowTypeError("expected string");

    str = context->ToCStringLen(&str_len, argumentValues[0]);
    if (!str)
        return JS_EXCEPTION;

    options = argumentCount > 1 ? argumentValues[1] : JS_UNDEFINED;
    if (checkOptionsObject(context, options)) {
        context->FreeCString(str);
        return JS_EXCEPTION;
    }
    alphabet = parseAlphabetOption(context, options);
    if (alphabet < 0) {
        context->FreeCString(str);
        return JS_EXCEPTION;
    }
    lastChunk = parseLastChunkOption(context, options);
    if (lastChunk < 0) {
        context->FreeCString(str);
        return JS_EXCEPTION;
    }

    outCap = (str_len / 4) * 3 + 3;
    buffer = (uint8_t *)context->Malloc(outCap);
    if (!buffer) {
        context->FreeCString(str);
        return JS_EXCEPTION;
    }

    decodedLength = fromBase64(str, str_len, buffer, outCap,
                              alphabet == B64_ALPHABET_BASE64URL
                                  ? b64urlDec : b64Dec,
                              lastChunk, &readPosition, &error);
    context->FreeCString(str);

    if (error) {
        context->Free(buffer);
        return context->ThrowSyntaxError("invalid base64 string");
    }

    result = context->NewUint8ArrayCopy(buffer, decodedLength);
    context->Free(buffer);
    return result;
}

/* Uint8Array.fromHex(string) */
static JSValue jsUint8arrayFromHex(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues)
{
    const char *str;
    size_t str_len, readPosition, decodedLength, outCap;
    int error;
    uint8_t *buffer;
    JSValue result;

    if (!JS_IsString(argumentValues[0]))
        return context->ThrowTypeError("expected string");

    str = context->ToCStringLen(&str_len, argumentValues[0]);
    if (!str)
        return JS_EXCEPTION;

    outCap = str_len / 2 + 1;
    buffer = (uint8_t *)context->Malloc(outCap);
    if (!buffer) {
        context->FreeCString(str);
        return JS_EXCEPTION;
    }

    decodedLength = u8aHexDecode(str, str_len, buffer, outCap, &readPosition, &error);
    context->FreeCString(str);

    if (error) {
        context->Free(buffer);
        return context->ThrowSyntaxError("invalid hex string");
    }

    /* XXX: could avoid the copy */
    result = context->NewUint8ArrayCopy(buffer, decodedLength);
    context->Free(buffer);
    return result;
}

/* Return a { read, written } result object */
static JSValue jsMakeReadWritten(JSContext *context, size_t read, size_t written)
{
    JSValue object = context->NewObject();
    if (JS_IsException(object))
        return JS_EXCEPTION;
    if (context->DefinePropertyValueStr(object, CSTR("read"),
                                  context->NewUint32(read), JS_PROP_C_W_E) < 0)
        goto fail;
    if (context->DefinePropertyValueStr(object, CSTR("written"),
                                  context->NewUint32(written), JS_PROP_C_W_E) < 0)
        goto fail;
    return object;
fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

/* Uint8Array.prototype.setFromBase64(string[, options]) */
static JSValue jsUint8arraySetFromBase64(JSContext *context,
                                             JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues)
{
    uint8_t *data;
    size_t length;
    const char *str;
    size_t str_len, readPosition, decodedLength;
    JSObject *p;
    int alphabet, lastChunk, error;
    JSValueConst options;

    p = checkUint8array(context, thisValue, TRUE);
    if (!p)
        return JS_EXCEPTION;

    if (!JS_IsString(argumentValues[0]))
        return context->ThrowTypeError("expected string");

    str = context->ToCStringLen(&str_len, argumentValues[0]);
    if (!str)
        return JS_EXCEPTION;

    options = argumentCount > 1 ? argumentValues[1] : JS_UNDEFINED;
    if (checkOptionsObject(context, options)) {
        context->FreeCString(str);
        return JS_EXCEPTION;
    }
    alphabet = parseAlphabetOption(context, options);
    if (alphabet < 0) {
        context->FreeCString(str);
        return JS_EXCEPTION;
    }
    lastChunk = parseLastChunkOption(context, options);
    if (lastChunk < 0) {
        context->FreeCString(str);
        return JS_EXCEPTION;
    }

    if (getUint8arrayBytes(context, p, &data, &length)) {
        context->FreeCString(str);
        return JS_EXCEPTION;
    }

    decodedLength = fromBase64(str, str_len, data, length,
                              alphabet == B64_ALPHABET_BASE64URL
                                  ? b64urlDec : b64Dec,
                              lastChunk, &readPosition, &error);
    context->FreeCString(str);

    if (error)
        return context->ThrowSyntaxError("invalid base64 string");

    return jsMakeReadWritten(context, readPosition, decodedLength);
}

/* Uint8Array.prototype.setFromHex(string) */
static JSValue jsUint8arraySetFromHex(JSContext *context,
                                          JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues)
{
    uint8_t *data;
    size_t length;
    const char *str;
    size_t str_len, readPosition, decodedLength;
    JSObject *p;
    int error;

    p = checkUint8array(context, thisValue, TRUE);
    if (!p)
        return JS_EXCEPTION;

    if (!JS_IsString(argumentValues[0]))
        return context->ThrowTypeError("expected string");

    str = context->ToCStringLen(&str_len, argumentValues[0]);
    if (!str)
        return JS_EXCEPTION;

    if (getUint8arrayBytes(context, p, &data, &length)) {
        context->FreeCString(str);
        return JS_EXCEPTION;
    }

    decodedLength = u8aHexDecode(str, str_len, data, length, &readPosition, &error);
    context->FreeCString(str);

    if (error)
        return context->ThrowSyntaxError("invalid hex string");

    return jsMakeReadWritten(context, readPosition, decodedLength);
}

static const JSCFunctionListEntry jsTypedArrayBaseFunctions[] = {
    JS_CFUNC_DEF("from", 1, jsTypedArrayFrom ),
    JS_CFUNC_DEF("of", 0, jsTypedArrayOf ),
    JS_CGETSET_DEF("[Symbol.species]", jsGetThis, NULL ),
};

static const JSCFunctionListEntry jsTypedArrayBasePrototypeFunctions[] = {
    JS_CGETSET_DEF("length", jsTypedArrayGetLength, NULL ),
    JS_CFUNC_DEF("at", 1, jsTypedArrayAt ),
    JS_CFUNC_DEF("with", 2, jsTypedArrayWith ),
    JS_CGETSET_DEF("buffer", jsTypedArrayGetBuffer, NULL ),
    JS_CGETSET_DEF("byteLength", js_typed_array_get_byteLength, NULL ),
    JS_CGETSET_DEF("byteOffset", js_typed_array_get_byteOffset, NULL ),
    JS_CFUNC_DEF("set", 1, jsTypedArraySet ),
    JS_CFUNC_MAGIC_DEF("values", 0, jsCreateTypedArrayIterator, JS_ITERATOR_KIND_VALUE ),
    JS_ALIAS_DEF("[Symbol.iterator]", "values" ),
    JS_CFUNC_MAGIC_DEF("keys", 0, jsCreateTypedArrayIterator, JS_ITERATOR_KIND_KEY ),
    JS_CFUNC_MAGIC_DEF("entries", 0, jsCreateTypedArrayIterator, JS_ITERATOR_KIND_KEY_AND_VALUE ),
    JS_CGETSET_DEF("[Symbol.toStringTag]", js_typed_array_get_toStringTag, NULL ),
    JS_CFUNC_DEF("copyWithin", 2, js_typed_array_copyWithin ),
    JS_CFUNC_MAGIC_DEF("every", 1, jsArrayEvery, specialEvery | special_TA ),
    JS_CFUNC_MAGIC_DEF("some", 1, jsArrayEvery, specialSome | special_TA ),
    JS_CFUNC_MAGIC_DEF("forEach", 1, jsArrayEvery, special_forEach | special_TA ),
    JS_CFUNC_MAGIC_DEF("map", 1, jsArrayEvery, specialMap | special_TA ),
    JS_CFUNC_MAGIC_DEF("filter", 1, jsArrayEvery, specialFilter | special_TA ),
    JS_CFUNC_MAGIC_DEF("reduce", 1, jsArrayReduce, specialReduce | special_TA ),
    JS_CFUNC_MAGIC_DEF("reduceRight", 1, jsArrayReduce, special_reduceRight | special_TA ),
    JS_CFUNC_DEF("fill", 1, jsTypedArrayFill ),
    JS_CFUNC_MAGIC_DEF("find", 1, jsTypedArrayFind, ArrayFind ),
    JS_CFUNC_MAGIC_DEF("findIndex", 1, jsTypedArrayFind, ArrayFindIndex ),
    JS_CFUNC_MAGIC_DEF("findLast", 1, jsTypedArrayFind, ArrayFindLast ),
    JS_CFUNC_MAGIC_DEF("findLastIndex", 1, jsTypedArrayFind, ArrayFindLastIndex ),
    JS_CFUNC_DEF("reverse", 0, jsTypedArrayReverse ),
    JS_CFUNC_DEF("toReversed", 0, js_typed_array_toReversed ),
    JS_CFUNC_DEF("slice", 2, jsTypedArraySlice ),
    JS_CFUNC_DEF("subarray", 2, jsTypedArraySubarray ),
    JS_CFUNC_DEF("sort", 1, jsTypedArraySort ),
    JS_CFUNC_DEF("toSorted", 1, js_typed_array_toSorted ),
    JS_CFUNC_MAGIC_DEF("join", 1, jsTypedArrayJoin, 0 ),
    JS_CFUNC_MAGIC_DEF("toLocaleString", 0, jsTypedArrayJoin, 1 ),
    JS_CFUNC_MAGIC_DEF("indexOf", 1, js_typed_array_indexOf, special_indexOf ),
    JS_CFUNC_MAGIC_DEF("lastIndexOf", 1, js_typed_array_indexOf, special_lastIndexOf ),
    JS_CFUNC_MAGIC_DEF("includes", 1, js_typed_array_indexOf, specialIncludes ),
    //JS_ALIAS_BASE_DEF("toString", "toString", 2 /* Array.prototype. */), @@@
};

static const JSCFunctionListEntry jsTypedArrayFunctions[] = {
    JS_PROP_INT32_DEF("BYTES_PER_ELEMENT", 1, 0),
    JS_PROP_INT32_DEF("BYTES_PER_ELEMENT", 2, 0),
    JS_PROP_INT32_DEF("BYTES_PER_ELEMENT", 4, 0),
    JS_PROP_INT32_DEF("BYTES_PER_ELEMENT", 8, 0),
};

static const JSCFunctionListEntry jsUint8arrayPrototypeFunctions[] = {
    JS_PROP_INT32_DEF("BYTES_PER_ELEMENT", 1, 0),
    JS_CFUNC_DEF("toBase64", 0, jsUint8arrayToBase64),
    JS_CFUNC_DEF("toHex", 0, jsUint8arrayToHex),
    JS_CFUNC_DEF("setFromBase64", 1, jsUint8arraySetFromBase64),
    JS_CFUNC_DEF("setFromHex", 1, jsUint8arraySetFromHex),
};

static const JSCFunctionListEntry jsUint8arrayFunctions[] = {
    JS_PROP_INT32_DEF("BYTES_PER_ELEMENT", 1, 0),
    JS_CFUNC_DEF("fromBase64", 1, jsUint8arrayFromBase64),
    JS_CFUNC_DEF("fromHex", 1, jsUint8arrayFromHex),
};

static JSValue jsTypedArrayBaseConstructor(JSContext *context,
                                               JSValueConst thisValue,
                                               int argumentCount, JSValueConst *argumentValues)
{
    return context->ThrowTypeError("cannot be called");
}

/* 'obj' must be an allocated typed array object */
static int typedArrayInitialize(JSContext *context, JSValueConst object,
                            JSValue buffer, uint64_t offset, uint64_t length,
                            BOOL trackRab)
{
    JSTypedArray *ta;
    JSObject *p, *pbuffer;
    JSArrayBuffer *abuf;
    int sizeLog2;

    p = JS_VALUE_GET_OBJ(object);
    sizeLog2 = typedArraySizeLog2(p->class_id);
    ta = (JSTypedArray *)context->Malloc(sizeof(*ta));
    if (!ta) {
        context->FreeValue(buffer);
        return -1;
    }
    pbuffer = JS_VALUE_GET_OBJ(buffer);
    abuf = pbuffer->u.arrayBuffer;
    ta->object = p;
    ta->buffer = pbuffer;
    ta->offset = offset;
    ta->length = length << sizeLog2;
    ta->trackRab = trackRab;
    listAddTail(&ta->link, &abuf->arrayList);
    p->u.typedArray = ta;
    p->u.array.count = length;
    p->u.array.u.pointer = abuf->data + offset;
    ta->immutable = abuf->immutable;
    return 0;
}


static JSValue jsArrayFromIterator(JSContext *context, uint32_t *plen,
                                      JSValueConst object, JSValueConst method)
{
    JSValue array, iterator, nextMethod = JS_UNDEFINED, value;
    BOOL done;
    uint32_t k;

    *plen = 0;
    array = context->NewArray();
    if (JS_IsException(array))
        return array;
    iterator = JS_GetIterator2(context, object, method);
    if (JS_IsException(iterator))
        goto fail;
    nextMethod = context->GetProperty(iterator, JS_ATOM_next);
    if (JS_IsException(nextMethod))
        goto fail;
    k = 0;
    for(;;) {
        value = context->IteratorNext(iterator, nextMethod, &done);
        if (JS_IsException(value))
            goto fail;
        if (done)
            break;
        if (JS_CreateDataPropertyUint32(context, array, k, value, JS_PROP_THROW) < 0)
            goto fail;
        k++;
    }
    context->FreeValue(nextMethod);
    context->FreeValue(iterator);
    *plen = k;
    return array;
 fail:
    context->FreeValue(nextMethod);
    context->FreeValue(iterator);
    context->FreeValue(array);
    return JS_EXCEPTION;
}

static JSValue jsTypedArrayConstructorObject(JSContext *context,
                                              JSValueConst new_target,
                                              JSValueConst object,
                                              int classid)
{
    JSValue iterator, returnValue, array = JS_UNDEFINED, value, buffer;
    uint32_t i;
    int sizeLog2;
    int64_t length;

    sizeLog2 = typedArraySizeLog2(classid);
    returnValue = context->CreateFromConstructor(new_target, classid);
    if (JS_IsException(returnValue))
        return JS_EXCEPTION;

    iterator = context->GetProperty(object, JS_ATOM_Symbol_iterator);
    if (JS_IsException(iterator))
        goto fail;
    if (!JS_IsUndefined(iterator) && !JS_IsNull(iterator)) {
        uint32_t len1;
        array = jsArrayFromIterator(context, &len1, object, iterator);
        context->FreeValue(iterator);
        if (JS_IsException(array))
            goto fail;
        length = len1;
    } else {
        if (jsGetLength64(context, &length, object))
            goto fail;
        array = context->DupValue(object);
    }

    buffer = jsArrayBufferConstructor1(context, JS_UNDEFINED,
                                          length << sizeLog2,
                                          NULL);
    if (JS_IsException(buffer))
        goto fail;
    if (typedArrayInitialize(context, returnValue, buffer, 0, length, /*track_rab*/FALSE))
        goto fail;

    for(i = 0; i < length; i++) {
        value = context->GetPropertyUint32(array, i);
        if (JS_IsException(value))
            goto fail;
        if (context->SetPropertyUint32(returnValue, i, value) < 0)
            goto fail;
    }
    context->FreeValue(array);
    return returnValue;
 fail:
    context->FreeValue(array);
    context->FreeValue(returnValue);
    return JS_EXCEPTION;
}

static JSValue jsTypedArrayConstructorTypedArray(JSContext *context,
                                             JSValueConst new_target,
                                             JSValueConst sourceObject,
                                             int classid, uint32_t length)
{
    JSObject *p, *src_buffer;
    JSTypedArray *ta;
    JSValue object, buffer;
    uint32_t i;
    int sizeLog2;
    JSArrayBuffer *sourceArrayBuffer, *abuf;

    object = context->CreateFromConstructor(new_target, classid);
    if (JS_IsException(object))
        return object;
    p = JS_VALUE_GET_OBJ(sourceObject);
    if (typedArrayIsOob(p)) {
        context->ThrowTypeErrorArrayBufferOOB();
        goto fail;
    }
    sizeLog2 = typedArraySizeLog2(classid);
    buffer = jsArrayBufferConstructor1(context, JS_UNDEFINED,
                                          (uint64_t)length << sizeLog2,
                                          NULL);
    if (JS_IsException(buffer))
        goto fail;
    /* necessary because it could have been detached */
    if (typedArrayIsOob(p)) {
        context->FreeValue(buffer);
        context->ThrowTypeErrorArrayBufferOOB();
        goto fail;
    }
    abuf = (JSArrayBuffer *)JS_GetOpaque(buffer, JS_CLASS_ARRAY_BUFFER);
    if (typedArrayInitialize(context, object, buffer, 0, length, /*track_rab*/FALSE))
        goto fail;
    ta = p->u.typedArray;
    src_buffer = ta->buffer;
    sourceArrayBuffer = src_buffer->u.arrayBuffer;
    if (p->class_id == classid &&
        (int64_t)ta->offset + (int64_t)abuf->byte_length <= sourceArrayBuffer->byte_length) {
        /* same type and no overflow: copy the content */
        memcpy(abuf->data, sourceArrayBuffer->data + ta->offset, abuf->byte_length);
    } else {
        for(i = 0; i < length; i++) {
            JSValue value;
            value = context->GetPropertyUint32(sourceObject, i);
            if (JS_IsException(value))
                goto fail;
            if (context->SetPropertyUint32(object, i, value) < 0)
                goto fail;
        }
    }
    return object;
 fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue jsTypedArrayConstructor(JSContext *context,
                                          JSValueConst new_target,
                                          int argumentCount, JSValueConst *argumentValues,
                                          int classid)
{
    BOOL trackRab = FALSE;
    JSValue buffer, object;
    JSArrayBuffer *abuf;
    int sizeLog2;
    uint64_t length, offset;

    sizeLog2 = typedArraySizeLog2(classid);
    if (argumentValues[0].tag() != JS_TAG_OBJECT) {
        if (context->ToIndex(&length, argumentValues[0]))
            return JS_EXCEPTION;
        object = context->CreateFromConstructor(new_target, classid);
        if (JS_IsException(object))
            return JS_EXCEPTION;
        buffer = jsArrayBufferConstructor1(context, JS_UNDEFINED,
                                              length << sizeLog2,
                                              NULL);
        if (JS_IsException(buffer))
            goto fail;
        offset = 0;
    } else {
        JSObject *p = JS_VALUE_GET_OBJ(argumentValues[0]);
        if (p->class_id == JS_CLASS_ARRAY_BUFFER ||
            p->class_id == JS_CLASS_SHARED_ARRAY_BUFFER) {
            object = context->CreateFromConstructor(new_target, classid);
            if (JS_IsException(object))
                return JS_EXCEPTION;
            if (context->ToIndex(&offset, argumentValues[1]))
                goto fail;
            if ((offset & ((1 << sizeLog2) - 1)) != 0)
                goto invalidOffset;
            abuf = p->u.arrayBuffer;
            if (JS_IsUndefined(argumentValues[2])) {
                if (abuf->detached) {
                    context->ThrowTypeErrorDetachedArrayBuffer();
                    goto fail;
                }
                if (offset > abuf->byte_length) {
                invalidOffset:
                    context->ThrowRangeError("invalid offset");
                    goto fail;
                }
                trackRab = arrayBufferIsResizable(abuf);
                if (!trackRab) {
                    if ((abuf->byte_length & ((1 << sizeLog2) - 1)) != 0)
                        goto invalidLength;
                }
                length = (abuf->byte_length - offset) >> sizeLog2;
            } else {
                if (context->ToIndex(&length, argumentValues[2]))
                    goto fail;
                if (abuf->detached) {
                    context->ThrowTypeErrorDetachedArrayBuffer();
                    goto fail;
                }
                if ((offset + (length << sizeLog2)) > abuf->byte_length) {
                invalidLength:
                    context->ThrowRangeError("invalid length");
                    goto fail;
                }
            }
            buffer = context->DupValue(argumentValues[0]);
        } else {
            if (p->class_id >= JS_CLASS_UINT8C_ARRAY &&
                p->class_id <= JS_CLASS_FLOAT64_ARRAY) {
                return jsTypedArrayConstructorTypedArray(context, new_target, argumentValues[0],
                                                     classid, p->u.array.count);
            } else {
                return jsTypedArrayConstructorObject(context, new_target, argumentValues[0], classid);
            }
        }
    }
    if (typedArrayInitialize(context, object, buffer, offset, length, trackRab))
        goto fail;
    return object;
 fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

void jsTypedArrayFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSTypedArray *ta = p->u.typedArray;
    if (ta) {
        /* during the GC the finalizers are called in an arbitrary
           order so the ArrayBuffer finalizer may have been called */
        if (ta->link.next) {
            listDel(&ta->link);
        }
        runtime->FreeValue(JS_MKPTR(JS_TAG_OBJECT, ta->buffer));
        runtime->Free(ta);
    }
}

void jsTypedArrayMark(JSRuntime *runtime, JSValueConst value,
                                JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSTypedArray *ta = p->u.typedArray;
    if (ta) {
        runtime->MarkValue(JS_MKPTR(JS_TAG_OBJECT, ta->buffer), markFunction);
    }
}

static JSValue jsDataviewConstructor(JSContext *context,
                                       JSValueConst new_target,
                                       int argumentCount, JSValueConst *argumentValues)
{
    BOOL recomputeLength = FALSE;
    BOOL trackRab = FALSE;
    JSArrayBuffer *abuf;
    uint64_t offset;
    uint32_t length;
    JSValueConst buffer;
    JSValue object;
    JSTypedArray *ta;
    JSObject *p;

    buffer = argumentValues[0];
    abuf = jsGetArrayBuffer(context, buffer);
    if (!abuf)
        return JS_EXCEPTION;
    offset = 0;
    if (argumentCount > 1) {
        if (context->ToIndex(&offset, argumentValues[1]))
            return JS_EXCEPTION;
    }
    if (abuf->detached)
        return context->ThrowTypeErrorDetachedArrayBuffer();
    if (offset > abuf->byte_length)
        return context->ThrowRangeError("invalid byteOffset");
    length = abuf->byte_length - offset;
    if (argumentCount > 2 && !JS_IsUndefined(argumentValues[2])) {
        uint64_t l;
        if (context->ToIndex(&l, argumentValues[2]))
            return JS_EXCEPTION;
        if (l > length)
            return context->ThrowRangeError("invalid byteLength");
        length = l;
    } else {
        recomputeLength = TRUE;
        trackRab = arrayBufferIsResizable(abuf);
    }

    object = context->CreateFromConstructor(new_target, JS_CLASS_DATAVIEW);
    if (JS_IsException(object))
        return JS_EXCEPTION;
    if (abuf->detached) {
        /* could have been detached in JS_CreateFromConstructor() */
        context->ThrowTypeErrorDetachedArrayBuffer();
        goto fail;
    }
    // RAB could have been resized in JS_CreateFromConstructor()
    if (offset > abuf->byte_length) {
        goto outOfBound;
    } else if (recomputeLength) {
        length = abuf->byte_length - offset;
    } else if (offset + length > abuf->byte_length) {
    outOfBound:
        context->ThrowRangeError("invalid byteOffset or byteLength");
        goto fail;
    }
    ta = (JSTypedArray *)context->Malloc(sizeof(*ta));
    if (!ta) {
    fail:
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    p = JS_VALUE_GET_OBJ(object);
    ta->object = p;
    ta->buffer = JS_VALUE_GET_OBJ(context->DupValue(buffer));
    ta->offset = offset;
    ta->length = length;
    ta->trackRab = trackRab;
    listAddTail(&ta->link, &abuf->arrayList);
    p->u.typedArray = ta;
    return object;
}

// is the DataView out of bounds relative to its parent arraybuffer?
static BOOL dataviewIsOob(JSObject *p)
{
    JSArrayBuffer *abuf;
    JSTypedArray *ta;

    assert(p->class_id == JS_CLASS_DATAVIEW);
    ta = p->u.typedArray;
    abuf = ta->buffer->u.arrayBuffer;
    if (abuf->detached)
        return TRUE;
    if (ta->offset > abuf->byte_length)
        return TRUE;
    if (ta->trackRab)
        return FALSE;
    return (int64_t)ta->offset + ta->length > abuf->byte_length;
}

static JSObject *getDataview(JSContext *context, JSValueConst thisValue)
{
    JSObject *p;
    if (thisValue.tag() != JS_TAG_OBJECT)
        goto fail;
    p = JS_VALUE_GET_OBJ(thisValue);
    if (p->class_id != JS_CLASS_DATAVIEW) {
    fail:
        context->ThrowTypeError("not a DataView");
        return NULL;
    }
    return p;
}

static JSValue jsDataviewGetBuffer(JSContext *context, JSValueConst thisValue)
{
    JSObject *p;
    JSTypedArray *ta;
    p = getDataview(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    ta = p->u.typedArray;
    return context->DupValue(JS_MKPTR(JS_TAG_OBJECT, ta->buffer));
}

static JSValue js_dataview_get_byteLength(JSContext *context, JSValueConst thisValue)
{
    JSArrayBuffer *abuf;
    JSTypedArray *ta;
    JSObject *p;

    p = getDataview(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    if (dataviewIsOob(p))
        return context->NewInt32(0);
    ta = p->u.typedArray;
    if (ta->trackRab) {
        abuf = ta->buffer->u.arrayBuffer;
        return context->NewUint32(abuf->byte_length - ta->offset);
    }
    return context->NewUint32(ta->length);
}

static JSValue js_dataview_get_byteOffset(JSContext *context, JSValueConst thisValue)
{
    JSTypedArray *ta;
    JSObject *p;

    p = getDataview(context, thisValue);
    if (!p)
        return JS_EXCEPTION;
    if (dataviewIsOob(p))
        return context->NewInt32(0);
    ta = p->u.typedArray;
    return context->NewUint32(ta->offset);
}

static JSValue js_dataview_getValue(JSContext *context,
                                    JSValueConst this_obj,
                                    int argumentCount, JSValueConst *argumentValues, int class_id)
{
    JSTypedArray *ta;
    JSArrayBuffer *abuf;
    BOOL littleEndian, isSwap;
    int size;
    uint8_t *pointer;
    uint32_t v;
    uint64_t position;

    ta = (JSTypedArray *)context->GetOpaque2(this_obj, JS_CLASS_DATAVIEW);
    if (!ta)
        return JS_EXCEPTION;
    size = 1 << typedArraySizeLog2(class_id);
    if (context->ToIndex(&position, argumentValues[0]))
        return JS_EXCEPTION;
    littleEndian = argumentCount > 1 && context->ToBool(argumentValues[1]);
    isSwap = littleEndian ^ !isBe();
    abuf = ta->buffer->u.arrayBuffer;
    if (abuf->detached)
        return context->ThrowTypeErrorDetachedArrayBuffer();
    // order matters: this check should come before the next one
    if ((position + size) > ta->length)
        return context->ThrowRangeError("out of bound");
    // test262 expects a TypeError for this and V8, in its infinite wisdom,
    // throws a "detached array buffer" exception, but IMO that doesn't make
    // sense because the buffer is not in fact detached, it's still there
    if ((int64_t)ta->offset + ta->length > abuf->byte_length)
        return context->ThrowTypeError("out of bound");
    pointer = abuf->data + ta->offset + position;

    switch(class_id) {
    case JS_CLASS_INT8_ARRAY:
        return context->NewInt32(*(int8_t *)pointer);
    case JS_CLASS_UINT8_ARRAY:
        return context->NewInt32(*(uint8_t *)pointer);
    case JS_CLASS_INT16_ARRAY:
        v = getU16(pointer);
        if (isSwap)
            v = bswap16(v);
        return context->NewInt32((int16_t)v);
    case JS_CLASS_UINT16_ARRAY:
        v = getU16(pointer);
        if (isSwap)
            v = bswap16(v);
        return context->NewInt32(v);
    case JS_CLASS_INT32_ARRAY:
        v = getU32(pointer);
        if (isSwap)
            v = bswap32(v);
        return context->NewInt32(v);
    case JS_CLASS_UINT32_ARRAY:
        v = getU32(pointer);
        if (isSwap)
            v = bswap32(v);
        return context->NewUint32(v);
    case JS_CLASS_BIG_INT64_ARRAY:
        {
            uint64_t v;
            v = getU64(pointer);
            if (isSwap)
                v = bswap64(v);
            return context->NewBigInt64(v);
        }
        break;
    case JS_CLASS_BIG_UINT64_ARRAY:
        {
            uint64_t v;
            v = getU64(pointer);
            if (isSwap)
                v = bswap64(v);
            return context->NewBigUint64(v);
        }
        break;
    case JS_CLASS_FLOAT16_ARRAY:
        {
            uint16_t v;
            v = getU16(pointer);
            if (isSwap)
                v = bswap16(v);
            return __JS_NewFloat64(context, fromfp16(v));
        }
    case JS_CLASS_FLOAT32_ARRAY:
        {
            union {
                float f;
                uint32_t i;
            } u;
            v = getU32(pointer);
            if (isSwap)
                v = bswap32(v);
            u.i = v;
            return __JS_NewFloat64(context, u.f);
        }
    case JS_CLASS_FLOAT64_ARRAY:
        {
            union {
                double f;
                uint64_t i;
            } u;
            u.i = getU64(pointer);
            if (isSwap)
                u.i = bswap64(u.i);
            return __JS_NewFloat64(context, u.f);
        }
    default:
        return context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_dataview_getValue: unhandled class_id");
    }
}

static JSValue js_dataview_setValue(JSContext *context,
                                    JSValueConst this_obj,
                                    int argumentCount, JSValueConst *argumentValues, int class_id)
{
    JSTypedArray *ta;
    JSArrayBuffer *abuf;
    BOOL littleEndian, isSwap;
    int size;
    uint8_t *pointer;
    uint64_t v64;
    uint32_t v;
    uint64_t position;
    JSValueConst value;

    ta = (JSTypedArray *)context->GetOpaque2(this_obj, JS_CLASS_DATAVIEW);
    if (!ta)
        return JS_EXCEPTION;
    abuf = ta->buffer->u.arrayBuffer;
    if (abuf->immutable)
        return context->ThrowTypeErrorImmutableArrayBuffer();
    
    size = 1 << typedArraySizeLog2(class_id);
    if (context->ToIndex(&position, argumentValues[0]))
        return JS_EXCEPTION;
    value = argumentValues[1];
    v = 0; /* avoid warning */
    v64 = 0; /* avoid warning */
    if (class_id <= JS_CLASS_UINT32_ARRAY) {
        if (context->ToUint32(&v, value))
            return JS_EXCEPTION;
    } else if (class_id <= JS_CLASS_BIG_UINT64_ARRAY) {
        if (context->ToBigInt64((int64_t *)&v64, value))
            return JS_EXCEPTION;
    } else {
        double d;
        if (context->ToFloat64(&d, value))
            return JS_EXCEPTION;
        if (class_id == JS_CLASS_FLOAT16_ARRAY) {
            v = tofp16(d);
        } else if (class_id == JS_CLASS_FLOAT32_ARRAY) {
            union {
                float f;
                uint32_t i;
            } u;
            u.f = d;
            v = u.i;
        } else {
            JSFloat64Union u;
            u.d = d;
            v64 = u.u64;
        }
    }
    littleEndian = argumentCount > 2 && context->ToBool(argumentValues[2]);
    isSwap = littleEndian ^ !isBe();
    if (abuf->detached)
        return context->ThrowTypeErrorDetachedArrayBuffer();
    // order matters: this check should come before the next one
    if ((position + size) > ta->length)
        return context->ThrowRangeError("out of bound");
    // test262 expects a TypeError for this and V8, in its infinite wisdom,
    // throws a "detached array buffer" exception, but IMO that doesn't make
    // sense because the buffer is not in fact detached, it's still there
    if ((int64_t)ta->offset + ta->length > abuf->byte_length)
        return context->ThrowTypeError("out of bound");
    pointer = abuf->data + ta->offset + position;

    switch(class_id) {
    case JS_CLASS_INT8_ARRAY:
    case JS_CLASS_UINT8_ARRAY:
        *pointer = v;
        break;
    case JS_CLASS_INT16_ARRAY:
    case JS_CLASS_UINT16_ARRAY:
    case JS_CLASS_FLOAT16_ARRAY:
        if (isSwap)
            v = bswap16(v);
        putU16(pointer, v);
        break;
    case JS_CLASS_INT32_ARRAY:
    case JS_CLASS_UINT32_ARRAY:
    case JS_CLASS_FLOAT32_ARRAY:
        if (isSwap)
            v = bswap32(v);
        putU32(pointer, v);
        break;
    case JS_CLASS_BIG_INT64_ARRAY:
    case JS_CLASS_BIG_UINT64_ARRAY:
    case JS_CLASS_FLOAT64_ARRAY:
        if (isSwap)
            v64 = bswap64(v64);
        putU64(pointer, v64);
        break;
    default:
        return context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_dataview_setValue: unhandled class_id");
    }
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry jsDataviewPrototypeFunctions[] = {
    JS_CGETSET_DEF("buffer", jsDataviewGetBuffer, NULL ),
    JS_CGETSET_DEF("byteLength", js_dataview_get_byteLength, NULL ),
    JS_CGETSET_DEF("byteOffset", js_dataview_get_byteOffset, NULL ),
    JS_CFUNC_MAGIC_DEF("getInt8", 1, js_dataview_getValue, JS_CLASS_INT8_ARRAY ),
    JS_CFUNC_MAGIC_DEF("getUint8", 1, js_dataview_getValue, JS_CLASS_UINT8_ARRAY ),
    JS_CFUNC_MAGIC_DEF("getInt16", 1, js_dataview_getValue, JS_CLASS_INT16_ARRAY ),
    JS_CFUNC_MAGIC_DEF("getUint16", 1, js_dataview_getValue, JS_CLASS_UINT16_ARRAY ),
    JS_CFUNC_MAGIC_DEF("getInt32", 1, js_dataview_getValue, JS_CLASS_INT32_ARRAY ),
    JS_CFUNC_MAGIC_DEF("getUint32", 1, js_dataview_getValue, JS_CLASS_UINT32_ARRAY ),
    JS_CFUNC_MAGIC_DEF("getBigInt64", 1, js_dataview_getValue, JS_CLASS_BIG_INT64_ARRAY ),
    JS_CFUNC_MAGIC_DEF("getBigUint64", 1, js_dataview_getValue, JS_CLASS_BIG_UINT64_ARRAY ),
    JS_CFUNC_MAGIC_DEF("getFloat16", 1, js_dataview_getValue, JS_CLASS_FLOAT16_ARRAY ),
    JS_CFUNC_MAGIC_DEF("getFloat32", 1, js_dataview_getValue, JS_CLASS_FLOAT32_ARRAY ),
    JS_CFUNC_MAGIC_DEF("getFloat64", 1, js_dataview_getValue, JS_CLASS_FLOAT64_ARRAY ),
    JS_CFUNC_MAGIC_DEF("setInt8", 2, js_dataview_setValue, JS_CLASS_INT8_ARRAY ),
    JS_CFUNC_MAGIC_DEF("setUint8", 2, js_dataview_setValue, JS_CLASS_UINT8_ARRAY ),
    JS_CFUNC_MAGIC_DEF("setInt16", 2, js_dataview_setValue, JS_CLASS_INT16_ARRAY ),
    JS_CFUNC_MAGIC_DEF("setUint16", 2, js_dataview_setValue, JS_CLASS_UINT16_ARRAY ),
    JS_CFUNC_MAGIC_DEF("setInt32", 2, js_dataview_setValue, JS_CLASS_INT32_ARRAY ),
    JS_CFUNC_MAGIC_DEF("setUint32", 2, js_dataview_setValue, JS_CLASS_UINT32_ARRAY ),
    JS_CFUNC_MAGIC_DEF("setBigInt64", 2, js_dataview_setValue, JS_CLASS_BIG_INT64_ARRAY ),
    JS_CFUNC_MAGIC_DEF("setBigUint64", 2, js_dataview_setValue, JS_CLASS_BIG_UINT64_ARRAY ),
    JS_CFUNC_MAGIC_DEF("setFloat16", 2, js_dataview_setValue, JS_CLASS_FLOAT16_ARRAY ),
    JS_CFUNC_MAGIC_DEF("setFloat32", 2, js_dataview_setValue, JS_CLASS_FLOAT32_ARRAY ),
    JS_CFUNC_MAGIC_DEF("setFloat64", 2, js_dataview_setValue, JS_CLASS_FLOAT64_ARRAY ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "DataView", JS_PROP_CONFIGURABLE ),
};

/* Atomics */
#ifdef CONFIG_ATOMICS

typedef enum AtomicsOpEnum {
    ATOMICS_OP_ADD,
    ATOMICS_OP_AND,
    ATOMICS_OP_OR,
    ATOMICS_OP_SUB,
    ATOMICS_OP_XOR,
    ATOMICS_OP_EXCHANGE,
    ATOMICS_OP_COMPARE_EXCHANGE,
    ATOMICS_OP_LOAD,
} AtomicsOpEnum;

static JSObject *jsAtomicsGetBuffer(JSContext *context, 
                                    JSValueConst object, JSValueConst indexValue,
                                    uint64_t *pidx, int isWaitable, BOOL is_write)
{
    JSObject *p;
    JSTypedArray *ta;
    JSArrayBuffer *abuf;
    uint64_t index;
    BOOL error;
    int old_len;

    if (object.tag() != JS_TAG_OBJECT)
        goto fail;
    p = JS_VALUE_GET_OBJ(object);
    if (isWaitable)
        error = (p->class_id != JS_CLASS_INT32_ARRAY &&
               p->class_id != JS_CLASS_BIG_INT64_ARRAY);
    else
        error = !(p->class_id >= JS_CLASS_INT8_ARRAY &&
                p->class_id <= JS_CLASS_BIG_UINT64_ARRAY);
    if (error) {
    fail:
        context->ThrowTypeError("integer TypedArray expected");
        return NULL;
    }
    ta = p->u.typedArray;
    abuf = ta->buffer->u.arrayBuffer;
    if (is_write && abuf->immutable) {
        context->ThrowTypeErrorImmutableArrayBuffer();
        return NULL;
    }
    if (!abuf->shared) {
        if (isWaitable == 2) {
            context->ThrowTypeError("not a SharedArrayBuffer TypedArray");
            return NULL;
        }
        if (abuf->detached) {
            context->ThrowTypeErrorDetachedArrayBuffer();
            return NULL;
        }
    }
    old_len = p->u.array.count;
    
    if (context->ToIndex(&index, indexValue)) {
        return NULL;
    }

    if (index >= old_len)
        goto oob;

    if (isWaitable != 1) {
        /* RevalidateAtomicAccess() */
        if (typedArrayIsOob(p)) {
            context->ThrowTypeErrorArrayBufferOOB();
            return NULL;
        }
        if (index >= p->u.array.count) {
        oob:
            context->ThrowRangeError("out-of-bound access");
            return NULL;
        }
    }

    *pidx = index;
    return p;
}

static JSValue jsAtomicsOperation(JSContext *context,
                             JSValueConst this_obj,
                             int argumentCount, JSValueConst *argumentValues, int op)
{
    int sizeLog2;
    uint64_t v, a, repValue, index;
    void *pointer;
    JSValue returnValue;
    JSObject *p;
    
    p = jsAtomicsGetBuffer(context, argumentValues[0], argumentValues[1], &index, 0, (op != ATOMICS_OP_LOAD));
    if (!p)
        return JS_EXCEPTION;
    sizeLog2 = typedArraySizeLog2(p->class_id);
    repValue = 0;
    if (op == ATOMICS_OP_LOAD) {
        v = 0;
    } else {
        if (sizeLog2 == 3) {
            int64_t v64;
            if (context->ToBigInt64(&v64, argumentValues[2]))
                return JS_EXCEPTION;
            v = v64;
            if (op == ATOMICS_OP_COMPARE_EXCHANGE) {
                if (context->ToBigInt64(&v64, argumentValues[3]))
                    return JS_EXCEPTION;
                repValue = v64;
            }
        } else {
                uint32_t v32;
                if (context->ToUint32(&v32, argumentValues[2]))
                    return JS_EXCEPTION;
                v = v32;
                if (op == ATOMICS_OP_COMPARE_EXCHANGE) {
                    if (context->ToUint32(&v32, argumentValues[3]))
                        return JS_EXCEPTION;
                    repValue = v32;
                }
        }
        if (typedArrayIsOob(p))
            return context->ThrowTypeErrorDetachedArrayBuffer();
        if (index >= p->u.array.count)
            return context->ThrowRangeError("out-of-bound access");
    }
    pointer = p->u.array.u.uint8Pointer + ((uintptr_t)index << sizeLog2);
    
    switch(op | (sizeLog2 << 3)) {

#define OP(op_name, func_name)                            \
    case ATOMICS_OP_ ## op_name | (0 << 3):               \
       a = jspal_ ## func_name ## _8((uint8_t *)pointer, v);  \
       break;                                             \
    case ATOMICS_OP_ ## op_name | (1 << 3):                 \
        a = jspal_ ## func_name ## _16((uint16_t *)pointer, v); \
        break;                                               \
    case ATOMICS_OP_ ## op_name | (2 << 3):                 \
        a = jspal_ ## func_name ## _32((uint32_t *)pointer, v); \
        break;                                               \
    case ATOMICS_OP_ ## op_name | (3 << 3):                 \
        a = jspal_ ## func_name ## _64((uint64_t *)pointer, v); \
        break;

        OP(ADD, atomic_fetch_add)
        OP(AND, atomic_fetch_and)
        OP(OR, atomic_fetch_or)
        OP(SUB, atomic_fetch_sub)
        OP(XOR, atomic_fetch_xor)
        OP(EXCHANGE, atomic_exchange)
#undef OP

    case ATOMICS_OP_LOAD | (0 << 3):
        a = jspal_atomic_load_8((uint8_t *)pointer);
        break;
    case ATOMICS_OP_LOAD | (1 << 3):
        a = jspal_atomic_load_16((uint16_t *)pointer);
        break;
    case ATOMICS_OP_LOAD | (2 << 3):
        a = jspal_atomic_load_32((uint32_t *)pointer);
        break;
    case ATOMICS_OP_LOAD | (3 << 3):
        a = jspal_atomic_load_64((uint64_t *)pointer);
        break;

    case ATOMICS_OP_COMPARE_EXCHANGE | (0 << 3):
        {
            uint8_t v1 = v;
            jspal_atomic_compare_exchange_8((uint8_t *)pointer, &v1, repValue);
            a = v1;
        }
        break;
    case ATOMICS_OP_COMPARE_EXCHANGE | (1 << 3):
        {
            uint16_t v1 = v;
            jspal_atomic_compare_exchange_16((uint16_t *)pointer, &v1, repValue);
            a = v1;
        }
        break;
    case ATOMICS_OP_COMPARE_EXCHANGE | (2 << 3):
        {
            uint32_t v1 = v;
            jspal_atomic_compare_exchange_32((uint32_t *)pointer, &v1, repValue);
            a = v1;
        }
        break;
    case ATOMICS_OP_COMPARE_EXCHANGE | (3 << 3):
        {
            uint64_t v1 = v;
            jspal_atomic_compare_exchange_64((uint64_t *)pointer, &v1, repValue);
            a = v1;
        }
        break;
    default:
        return context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_atomics_op: unhandled op/size_log2");
    }

    switch(p->class_id) {
    case JS_CLASS_INT8_ARRAY:
        a = (int8_t)a;
        goto done;
    case JS_CLASS_UINT8_ARRAY:
        a = (uint8_t)a;
        goto done;
    case JS_CLASS_INT16_ARRAY:
        a = (int16_t)a;
        goto done;
    case JS_CLASS_UINT16_ARRAY:
        a = (uint16_t)a;
        goto done;
    case JS_CLASS_INT32_ARRAY:
    done:
        returnValue = context->NewInt32(a);
        break;
    case JS_CLASS_UINT32_ARRAY:
        returnValue = context->NewUint32(a);
        break;
    case JS_CLASS_BIG_INT64_ARRAY:
        returnValue = context->NewBigInt64(a);
        break;
    case JS_CLASS_BIG_UINT64_ARRAY:
        returnValue = context->NewBigUint64(a);
        break;
    default:
        return context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_atomics_op: unhandled class_id");
    }
    return returnValue;
}

static JSValue jsAtomicsStore(JSContext *context,
                                JSValueConst this_obj,
                                int argumentCount, JSValueConst *argumentValues)
{
    int sizeLog2;
    void *pointer;
    JSValue returnValue;
    JSObject *p;
    uint64_t index;
    int64_t v;

    p = jsAtomicsGetBuffer(context, argumentValues[0], argumentValues[1], &index, 0, TRUE);
    if (!p)
        return JS_EXCEPTION;
    sizeLog2 = typedArraySizeLog2(p->class_id);
    if (sizeLog2 == 3) {
        returnValue = JS_ToBigIntFree(context, context->DupValue(argumentValues[2]));
        if (JS_IsException(returnValue))
            return returnValue;
        if (context->ToBigInt64(&v, returnValue)) {
            context->FreeValue(returnValue);
            return JS_EXCEPTION;
        }
    } else {
        uint32_t v32;
        /* XXX: spec, would be simpler to return the written value */
        returnValue = JS_ToIntegerFree(context, context->DupValue(argumentValues[2]));
        if (JS_IsException(returnValue))
            return returnValue;
        if (context->ToUint32(&v32, returnValue)) {
            context->FreeValue(returnValue);
            return JS_EXCEPTION;
        }
        v = v32;
    }
    if (typedArrayIsOob(p)) {
        context->FreeValue(returnValue);
        return context->ThrowTypeErrorDetachedArrayBuffer();
    }
    if (index >= p->u.array.count) {
        context->FreeValue(returnValue);
        return context->ThrowRangeError("out-of-bound access");
    }

    pointer = p->u.array.u.uint8Pointer + ((uintptr_t)index << sizeLog2);
    
    switch(sizeLog2) {
    case 0:
        jspal_atomic_store_8((uint8_t *)pointer, v);
        break;
    case 1:
        jspal_atomic_store_16((uint16_t *)pointer, v);
        break;
    case 2:
        jspal_atomic_store_32((uint32_t *)pointer, v);
        break;
    case 3:
        jspal_atomic_store_64((uint64_t *)pointer, v);
        break;
    default:
        context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_atomics_store: unhandled size_log2");
        context->FreeValue(returnValue);
        return JS_EXCEPTION;
    }
    return returnValue;
}

static JSValue js_atomics_isLockFree(JSContext *context,
                                     JSValueConst this_obj,
                                     int argumentCount, JSValueConst *argumentValues)
{
    int v, returnValue;
    if (context->ToInt32Sat(&v, argumentValues[0]))
        return JS_EXCEPTION;
    returnValue = (v == 1 || v == 2 || v == 4 || v == 8);
    return context->NewBool(returnValue);
}

typedef struct JSAtomicsWaiter {
    struct listHead link;
    BOOL linked;
    pthread_cond_t condition;
    int32_t *pointer;
    /* asynchronous waiters (Atomics.waitAsync) */
    BOOL isAsync;
    JSRuntime *ownerRuntime;
    JSValue resolvingFunctions[2];
    int64_t timeoutTime; /* ms since the epoch, INT64_MAX if none */
    int asyncState;      /* 0: waiting, 1: notified, 2: timed out */
} JSAtomicsWaiter;

static pthread_mutex_t jsAtomicsMutex;
static uint32_t jsAtomicsMutexState;
static struct listHead jsAtomicsWaiterList =
    LIST_HEAD_INIT(jsAtomicsWaiterList);
static JS_AtomicsAsyncWaker *jsAtomicsAsyncWakerCallback;
static void *jsAtomicsAsyncWakerOpaque;

#if defined(__aarch64__)
static inline void cpuPause(void)
{
    asm volatile("yield" ::: "memory");
}
#elif defined(__x86_64) || defined(__i386__)
static inline void cpuPause(void)
{
    asm volatile("pause" ::: "memory");
}
#else
static inline void cpuPause(void)
{
}
#endif

// no-op: Atomics.pause() is not allowed to block or yield to another
// thread, only to hint the CPU that it should back off for a bit;
// the amount of work we do here is a good enough substitute
static JSValue jsAtomicsPause(JSContext *context, JSValueConst this_obj,
                                int argumentCount, JSValueConst *argumentValues)
{
    double d;

    if (argumentCount > 0) {
        switch (argumentValues[0].normTag()) {
        case JS_TAG_FLOAT64: // accepted if and only if fraction == 0.0
            d = argumentValues[0].asFloat64();
            if (isfinite(d))
                if (0 == modf(d, &d))
                    break;
            // fallthru
        default:
            return context->ThrowTypeError("not an integral number");
        case JS_TAG_UNDEFINED:
        case JS_TAG_INT:
            break;
        }
    }
    cpuPause();
    return JS_UNDEFINED;
}

static int jsConditionTimedwait(JSPal *pal, pthread_cond_t *condition,
                             pthread_mutex_t *mutex, int64_t timeoutMilliseconds)
{
    JSPalTime ts;
    /* XXX: use clock monotonic */
    jspal_get_time(pal, &ts);
    ts.tv_sec += timeoutMilliseconds / 1000;
    ts.tv_usec += (timeoutMilliseconds % 1000) * 1000;
    if (ts.tv_usec >= 1000000) {
        ts.tv_usec -= 1000000;
        ts.tv_sec++;
    }
    return pthread_cond_timedwait(condition, mutex, &ts);
}

static JSValue jsAtomicsWait(JSContext *context,
                               JSValueConst this_obj,
                               int argumentCount, JSValueConst *argumentValues)
{
    JSObject *p;
    int64_t v;
    int32_t v32;
    uint64_t index;
    void *pointer;
    int64_t timeout;
    JSAtomicsWaiter waiterS, *waiter;
    int returnValue, sizeLog2, result;
    double d;
    JSPal *pal = context->runtime->pal;

    p = jsAtomicsGetBuffer(context, argumentValues[0], argumentValues[1], &index, 2, FALSE);
    if (!p)
        return JS_EXCEPTION;
    sizeLog2 = typedArraySizeLog2(p->class_id);
    pointer = p->u.array.u.uint8Pointer + ((uintptr_t)index << sizeLog2);
    
    /* 'argv[0]' is a SharedArrayBuffer so it cannot be detached nor reduced */
    if (sizeLog2 == 3) {
        if (context->ToBigInt64(&v, argumentValues[2]))
            return JS_EXCEPTION;
    } else {
        if (context->ToInt32(&v32, argumentValues[2]))
            return JS_EXCEPTION;
        v = v32;
    }
    if (context->ToFloat64(&d, argumentValues[3]))
        return JS_EXCEPTION;
    /* must use INT64_MAX + 1 because INT64_MAX cannot be exactly represented as a double */
    if (isnan(d) || d >= 0x1p63)
        timeout = INT64_MAX;
    else if (d < 0)
        timeout = 0;
    else
        timeout = (int64_t)d;
    if (!context->runtime->canBlock)
        return context->ThrowTypeError("cannot block in this thread");

    /* XXX: inefficient if large number of waiters, should hash on
       'ptr' value */
    /* XXX: use Linux futexes when available ? */
    jsPalMutexLazyInitialize(pal, &jsAtomicsMutex, &jsAtomicsMutexState);
    pthread_mutex_lock(&jsAtomicsMutex);
    if (sizeLog2 == 3) {
        result = *(int64_t *)pointer != v;
    } else {
        result = *(int32_t *)pointer != v;
    }
    if (result) {
        pthread_mutex_unlock(&jsAtomicsMutex);
        return context->AtomToString(JS_ATOM_not_equal);
    }

    waiter = &waiterS;
    waiter->pointer = (int32_t *)pointer;
    pthread_cond_init(&waiter->condition, NULL);
    waiter->linked = TRUE;
    waiter->isAsync = FALSE;
    waiter->asyncState = 0;
    listAddTail(&waiter->link, &jsAtomicsWaiterList);

    if (timeout == INT64_MAX) {
        pthread_cond_wait(&waiter->condition, &jsAtomicsMutex);
        returnValue = 0;
    } else {
        returnValue = jsConditionTimedwait(pal, &waiter->condition, &jsAtomicsMutex, timeout);
    }
    if (waiter->linked)
        listDel(&waiter->link);
    pthread_mutex_unlock(&jsAtomicsMutex);
    pthread_cond_destroy(&waiter->condition);
    if (returnValue != 0) {
        return context->AtomToString(JS_ATOM_timed_out);
    } else {
        return context->AtomToString(JS_ATOM_ok);
    }
}

static int64_t jsAtomicsGetTimeMilliseconds(JSPal *pal)
{
    JSPalTime ts;
    jspal_get_time_monotonic(pal, &ts);
    return ts.tv_sec * 1000 + ts.tv_usec / 1000;
}

/* create the { async, value } result object of Atomics.waitAsync() */
static JSValue jsAtomicsWaitResult(JSContext *context, 
                                      BOOL async, JSValue value)
{
    JSValue result_obj;
    result_obj = context->NewObject();
    if (context->DefinePropertyValue(result_obj, JS_ATOM_async,
                               context->NewBool(async),
                               JS_PROP_C_W_E) < 0) {
        context->FreeValue(result_obj);
        context->FreeValue(value);
        return JS_EXCEPTION;
    }
    if (context->DefinePropertyValue(result_obj, JS_ATOM_value,
                               value, JS_PROP_C_W_E) < 0) {
        context->FreeValue(result_obj);
        return JS_EXCEPTION;
    }
    return result_obj;
}

/* Atomics.waitAsync(): DoWait(async, ...) */
static JSValue js_atomics_waitAsync(JSContext *context,
                                    JSValueConst this_obj,
                                    int argumentCount, JSValueConst *argumentValues)
{
    JSObject *p;
    JSValueConst ta, indexValue, expectedValue, timeoutValue;
    JSValue result_obj, promise, resolvingFunctions[2];
    JSAtomicsWaiter *waiter;
    uint64_t index;
    void *pointer;
    int sizeLog2, result;
    int32_t v32;
    int64_t v, timeout, now;
    double d;
    JSPal *pal = context->runtime->pal;

    ta = argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED;
    indexValue = argumentCount > 1 ? argumentValues[1] : JS_UNDEFINED;
    expectedValue = argumentCount > 2 ? argumentValues[2] : JS_UNDEFINED;
    timeoutValue = argumentCount > 3 ? argumentValues[3] : JS_UNDEFINED;

    p = jsAtomicsGetBuffer(context, ta, indexValue, &index, 2, FALSE);
    if (!p)
        return JS_EXCEPTION;
    sizeLog2 = typedArraySizeLog2(p->class_id);
    pointer = p->u.array.u.uint8Pointer + ((uintptr_t)index << sizeLog2);

    if (sizeLog2 == 3) {
        if (context->ToBigInt64(&v, expectedValue))
            return JS_EXCEPTION;
    } else {
        if (context->ToInt32(&v32, expectedValue))
            return JS_EXCEPTION;
        v = v32;
    }
    if (context->ToFloat64(&d, timeoutValue))
        return JS_EXCEPTION;
    if (isnan(d) || d >= 0x1p63)
        timeout = INT64_MAX;
    else if (d < 0)
        timeout = 0;
    else
        timeout = (int64_t)d;


    waiter = (JSAtomicsWaiter *)context->Mallocz(sizeof(*waiter));
    if (!waiter)
        return JS_EXCEPTION;
    
    promise = context->NewPromiseCapability(resolvingFunctions);
    if (JS_IsException(promise)) {
        context->Free(waiter);
        return JS_EXCEPTION;
    }

    result_obj = jsAtomicsWaitResult(context, TRUE, promise);
    if (JS_IsException(result_obj)) {
        context->FreeValue(resolvingFunctions[0]);
        context->FreeValue(resolvingFunctions[1]);
        context->Free(waiter);
        return JS_EXCEPTION;
    }
    
    jsPalMutexLazyInitialize(pal, &jsAtomicsMutex, &jsAtomicsMutexState);
    pthread_mutex_lock(&jsAtomicsMutex);
    if (sizeLog2 == 3) {
        result = *(int64_t *)pointer != v;
    } else {
        result = *(int32_t *)pointer != v;
    }
    if (result || timeout == 0) {
        pthread_mutex_unlock(&jsAtomicsMutex);
        context->FreeValue(result_obj);
        context->FreeValue(resolvingFunctions[0]);
        context->FreeValue(resolvingFunctions[1]);
        context->Free(waiter);
        return jsAtomicsWaitResult(context, FALSE,
                                      context->AtomToString(result ?
                                                      JS_ATOM_not_equal :
                                                      JS_ATOM_timed_out));
    }
    now = jsAtomicsGetTimeMilliseconds(pal);
    waiter->pointer = (int32_t *)pointer;
    waiter->linked = TRUE;
    waiter->isAsync = TRUE;
    waiter->ownerRuntime = context->runtime;
    waiter->resolvingFunctions[0] = resolvingFunctions[0];
    waiter->resolvingFunctions[1] = resolvingFunctions[1];
    waiter->asyncState = 0;
    if (timeout >= INT64_MAX - now)
        waiter->timeoutTime = INT64_MAX;
    else
        waiter->timeoutTime = now + timeout;
    listAddTail(&waiter->link, &jsAtomicsWaiterList);
    pthread_mutex_unlock(&jsAtomicsMutex);

    return result_obj;
}

static void notifyAsyncWaiters(JSContext *context, struct listHead *ready_list)
{
    struct listHead *el, *el1;
    JSAtomicsWaiter *waiter;
    JSValue value, returnValue;

    listForEachSafe(el, el1, ready_list) {
        waiter = listEntry(el, JSAtomicsWaiter, link);
        listDel(&waiter->link);
        value = context->AtomToString(waiter->asyncState == 1 ?
                                JS_ATOM_ok : JS_ATOM_timed_out);
        if (!JS_IsException(value)) {
            returnValue = context->Call(waiter->resolvingFunctions[0], JS_UNDEFINED, 1,
                          vc(&value));
            context->FreeValue(returnValue);
        }
        context->FreeValue(value);
        context->FreeValue(waiter->resolvingFunctions[0]);
        context->FreeValue(waiter->resolvingFunctions[1]);
        context->Free(waiter);
    }
}

/* Resolve the asynchronous waiters of this runtime which were
   notified or whose timeout expired. Return the delay in milliseconds
   before the next call must be done, 0 if promise callbacks were
   called or -1 if there is no asynchronous waiter left for this
   runtime. */
int64_t JSContext::AtomicsPollWaiters()
{
    JSContext *context = this;
    struct listHead *el, *el1, ready_list;
    JSAtomicsWaiter *waiter;
    JSRuntime *runtime = context->runtime;
    JSPal *pal = runtime->pal;
    int64_t now, delay = -1, d;

    now = jsAtomicsGetTimeMilliseconds(pal);
    initializeListHead(&ready_list);
    jsPalMutexLazyInitialize(pal, &jsAtomicsMutex, &jsAtomicsMutexState);
    pthread_mutex_lock(&jsAtomicsMutex);
    listForEachSafe(el, el1, &jsAtomicsWaiterList) {
        waiter = listEntry(el, JSAtomicsWaiter, link);
        if (!waiter->isAsync || waiter->ownerRuntime != runtime)
            continue;
        if (waiter->asyncState == 0) {
            if (waiter->timeoutTime != INT64_MAX) {
                d = waiter->timeoutTime - now;
            } else {
                d = INT64_MAX;
            }
            if (d <= 0) {
                waiter->asyncState = 2;
                goto makeReady;
            } else {
                if (delay < 0 || d < delay)
                    delay = d;
            }
        } else {
        makeReady:
            listDel(&waiter->link);
            waiter->linked = FALSE;
            listAddTail(&waiter->link, &ready_list);
            delay = 0;
        }
    }
    pthread_mutex_unlock(&jsAtomicsMutex);

    if (!listEmpty(&ready_list))
        notifyAsyncWaiters(context, &ready_list);
    
    return delay;
}

/* Set the waker function which is used by Atomics.notify() to wake
   another runtime in the Atomics.waitAsync() case. */
void JSRuntime::AtomicsSetAsyncWaker(JS_AtomicsAsyncWaker *cb, void *opaque)
{
    JSRuntime *runtime = this;
    JSPal *pal = runtime->pal;
    jsPalMutexLazyInitialize(pal, &jsAtomicsMutex, &jsAtomicsMutexState);
    pthread_mutex_lock(&jsAtomicsMutex);
    jsAtomicsAsyncWakerCallback = cb;
    jsAtomicsAsyncWakerOpaque = opaque;
    pthread_mutex_unlock(&jsAtomicsMutex);
}

/* free the asynchronous waiters of a runtime (JS_FreeRuntime) */
void JSRuntime::AtomicsFreeWaiters()
{
    JSRuntime *runtime = this;
    struct listHead *el, *el1;
    JSAtomicsWaiter *waiter;
    JSPal *pal = runtime->pal;

    jsPalMutexLazyInitialize(pal, &jsAtomicsMutex, &jsAtomicsMutexState);
    pthread_mutex_lock(&jsAtomicsMutex);
    listForEachSafe(el, el1, &jsAtomicsWaiterList) {
        waiter = listEntry(el, JSAtomicsWaiter, link);
        if (!waiter->isAsync || waiter->ownerRuntime != runtime)
            continue;
        listDel(&waiter->link);
        waiter->linked = FALSE;
        runtime->FreeValue(waiter->resolvingFunctions[0]);
        runtime->FreeValue(waiter->resolvingFunctions[1]);
        runtime->Free(waiter);
    }
    pthread_mutex_unlock(&jsAtomicsMutex);
}

static JSValue jsAtomicsNotify(JSContext *context,
                                 JSValueConst this_obj,
                                 int argumentCount, JSValueConst *argumentValues)
{
    struct listHead *el, *el1, waiterList, asyncWaiterList;
    int32_t count, n;
    uint64_t index;
    int sizeLog2;
    void *pointer;
    JSAtomicsWaiter *waiter;
    JSArrayBuffer *abuf;
    JSObject *p;
    JSPal *pal = context->runtime->pal;
    
    p = jsAtomicsGetBuffer(context, argumentValues[0], argumentValues[1], &index, 1, FALSE);
    if (!p)
        return JS_EXCEPTION;
    sizeLog2 = typedArraySizeLog2(p->class_id);
    
    if (JS_IsUndefined(argumentValues[2])) {
        count = INT32_MAX;
    } else {
        if (JS_ToInt32Clamp(context, &count, argumentValues[2], 0, INT32_MAX, 0))
            return JS_EXCEPTION;
    }

    n = 0;
    abuf = p->u.typedArray->buffer->u.arrayBuffer;
    if (abuf->shared && count > 0) {
        /* 'argv[0]' is a SharedArrayBuffer so it cannot be detached nor reduced */
        pointer = p->u.array.u.uint8Pointer + ((uintptr_t)index << sizeLog2);
        jsPalMutexLazyInitialize(pal, &jsAtomicsMutex, &jsAtomicsMutexState);
        initializeListHead(&waiterList);
        initializeListHead(&asyncWaiterList);
        pthread_mutex_lock(&jsAtomicsMutex);
        listForEachSafe(el, el1, &jsAtomicsWaiterList) {
            waiter = listEntry(el, JSAtomicsWaiter, link);
            if (waiter->pointer == pointer) {
                if (waiter->isAsync) {
                    /* the waiter stays in the list until its owning
                       thread resolves the promise */
                    if (waiter->asyncState != 0)
                        continue;
                    waiter->asyncState = 1;
                    if (waiter->ownerRuntime != context->runtime) {
                        /* wake the runtime if necessary */
                        if (jsAtomicsAsyncWakerCallback) {
                            jsAtomicsAsyncWakerCallback(waiter->ownerRuntime,
                                                      jsAtomicsAsyncWakerOpaque);
                        }
                    } else {
                        listDel(&waiter->link);
                        waiter->linked = FALSE;
                        listAddTail(&waiter->link, &asyncWaiterList);
                    }
                    n++;
                } else {
                    listDel(&waiter->link);
                    waiter->linked = FALSE;
                    listAddTail(&waiter->link, &waiterList);
                    n++;
                }
                if (n >= count)
                    break;
            }
        }
        listForEach(el, &waiterList) {
            waiter = listEntry(el, JSAtomicsWaiter, link);
            pthread_cond_signal(&waiter->condition);
        }
        pthread_mutex_unlock(&jsAtomicsMutex);

        /* better to resolve the promise outside the mutex */
        if (!listEmpty(&asyncWaiterList))
            notifyAsyncWaiters(context, &asyncWaiterList);
    }
    return context->NewInt32(n);
}

static const JSCFunctionListEntry jsAtomicsFunctions[] = {
    JS_CFUNC_MAGIC_DEF("add", 3, jsAtomicsOperation, ATOMICS_OP_ADD ),
    JS_CFUNC_MAGIC_DEF("and", 3, jsAtomicsOperation, ATOMICS_OP_AND ),
    JS_CFUNC_MAGIC_DEF("or", 3, jsAtomicsOperation, ATOMICS_OP_OR ),
    JS_CFUNC_MAGIC_DEF("sub", 3, jsAtomicsOperation, ATOMICS_OP_SUB ),
    JS_CFUNC_MAGIC_DEF("xor", 3, jsAtomicsOperation, ATOMICS_OP_XOR ),
    JS_CFUNC_MAGIC_DEF("exchange", 3, jsAtomicsOperation, ATOMICS_OP_EXCHANGE ),
    JS_CFUNC_MAGIC_DEF("compareExchange", 4, jsAtomicsOperation, ATOMICS_OP_COMPARE_EXCHANGE ),
    JS_CFUNC_MAGIC_DEF("load", 2, jsAtomicsOperation, ATOMICS_OP_LOAD ),
    JS_CFUNC_DEF("store", 3, jsAtomicsStore ),
    JS_CFUNC_DEF("isLockFree", 1, js_atomics_isLockFree ),
    JS_CFUNC_DEF("pause", 0, jsAtomicsPause ),
    JS_CFUNC_DEF("wait", 4, jsAtomicsWait ),
    JS_CFUNC_DEF("waitAsync", 4, js_atomics_waitAsync ),
    JS_CFUNC_DEF("notify", 3, jsAtomicsNotify ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Atomics", JS_PROP_CONFIGURABLE ),
};

static const JSCFunctionListEntry jsAtomicsObject[] = {
    JS_OBJECT_DEF("Atomics", jsAtomicsFunctions, countof(jsAtomicsFunctions), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE ),
};

static int JS_AddIntrinsicAtomics(JSContext *context)
{
    /* add Atomics as autoinit object */
    return context->SetPropertyFunctionList(context->globalObject, jsAtomicsObject, countof(jsAtomicsObject));
}

#endif /* CONFIG_ATOMICS */

int JSContext::AddIntrinsicTypedArrays()
{
    JSContext *context = this;
    JSValue typedArrayBaseFunction, typedArrayBasePrototype, object;
    int i, returnValue;

    object = context->NewCConstructor(JS_CLASS_ARRAY_BUFFER, CSTR("ArrayBuffer"),
                                    jsArrayBufferConstructor, 1, JS_CFUNC_constructor, 0,
                                    JS_UNDEFINED,
                                    jsArrayBufferFunctions, countof(jsArrayBufferFunctions),
                                    jsArrayBufferPrototypeFunctions, countof(jsArrayBufferPrototypeFunctions),
                                    0);
    if (JS_IsException(object))
        return -1;
    context->FreeValue(object);

    object = context->NewCConstructor(JS_CLASS_SHARED_ARRAY_BUFFER, CSTR("SharedArrayBuffer"),
                                    jsSharedArrayBufferConstructor, 1, JS_CFUNC_constructor, 0,
                                    JS_UNDEFINED,
                                    jsSharedArrayBufferFunctions, countof(jsSharedArrayBufferFunctions),
                                    jsSharedArrayBufferPrototypeFunctions, countof(jsSharedArrayBufferPrototypeFunctions),
                                    0);
    if (JS_IsException(object))
        return -1;
    context->FreeValue(object);


    typedArrayBaseFunction =
        context->NewCConstructor(-1, CSTR("TypedArray"),
                                  jsTypedArrayBaseConstructor, 0, JS_CFUNC_constructor_or_func, 0,
                                  JS_UNDEFINED,
                                  jsTypedArrayBaseFunctions, countof(jsTypedArrayBaseFunctions),
                                  jsTypedArrayBasePrototypeFunctions, countof(jsTypedArrayBasePrototypeFunctions),
                                  JS_NEW_CTOR_NO_GLOBAL);
    if (JS_IsException(typedArrayBaseFunction))
        return -1;

    /* Used to squelch a -Wcast-function-type warning. */
    JSCFunctionType ft = { .generic_magic = jsTypedArrayConstructor };

    /* TypedArray.prototype.toString must be the same object as Array.prototype.toString */
    object = context->GetProperty(context->classPrototype[JS_CLASS_ARRAY], JS_ATOM_toString);
    if (JS_IsException(object))
        goto fail;
    /* XXX: should use alias method in JSCFunctionListEntry */ //@@@
    typedArrayBasePrototype = context->GetProperty(typedArrayBaseFunction, JS_ATOM_prototype);
    if (JS_IsException(typedArrayBasePrototype)) {
        context->FreeValue(object);
        goto fail;
    }
    returnValue = context->DefinePropertyValue(typedArrayBasePrototype, JS_ATOM_toString, object,
                                 JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    context->FreeValue(typedArrayBasePrototype);
    if (returnValue < 0)
        goto fail;

    for(i = JS_CLASS_UINT8C_ARRAY; i < JS_CLASS_UINT8C_ARRAY + JS_TYPED_ARRAY_COUNT; i++) {
        char buffer[ATOM_GET_STR_BUF_SIZE];
        const char *name;
            
        name = JS_AtomGetStr(context, buffer, sizeof(buffer),
                             JS_ATOM_Uint8ClampedArray + i - JS_CLASS_UINT8C_ARRAY);
        if (i == JS_CLASS_UINT8_ARRAY) {
            object = context->NewCConstructor(i, CString::FromNul(name, CSTRING_MAX_LEN),
                                     ft.generic, 3, JS_CFUNC_constructor_magic, i,
                                     typedArrayBaseFunction,
                                     jsUint8arrayFunctions, countof(jsUint8arrayFunctions),
                                     jsUint8arrayPrototypeFunctions, countof(jsUint8arrayPrototypeFunctions),
                                     0);
        } else {
            const JSCFunctionListEntry *bpe = jsTypedArrayFunctions + typedArraySizeLog2(i);
            object = context->NewCConstructor(i, CString::FromNul(name, CSTRING_MAX_LEN),
                                     ft.generic, 3, JS_CFUNC_constructor_magic, i,
                                     typedArrayBaseFunction,
                                     bpe, 1,
                                     bpe, 1,
                                     0);
        }
        if (JS_IsException(object)) {
        fail:
            context->FreeValue(typedArrayBaseFunction);
            return -1;
        }
        context->FreeValue(object);
    }
    context->FreeValue(typedArrayBaseFunction);

    /* DataView */
    object = context->NewCConstructor(JS_CLASS_DATAVIEW, CSTR("DataView"),
                                    jsDataviewConstructor, 1, JS_CFUNC_constructor, 0,
                                    JS_UNDEFINED,
                                    NULL, 0,
                                    jsDataviewPrototypeFunctions, countof(jsDataviewPrototypeFunctions),
                                    0);
    if (JS_IsException(object))
        return -1;
    context->FreeValue(object);

    /* Atomics */
#ifdef CONFIG_ATOMICS
    if (JS_AddIntrinsicAtomics(context))
        return -1;
#endif
    return 0;
}
