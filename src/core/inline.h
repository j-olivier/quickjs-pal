/*
 * QuickJS Javascript Engine
 *
 * small inline functions shared between the separately compiled files
 *
 * Internal header of the engine implementation: include "src/internal.h"
 * instead of this file (see quickjs.c for the license).
 */

#ifndef QUICKJS_INLINE_H
#define QUICKJS_INLINE_H

/* from core/proto.h */
static inline JSValueConst *vc(JSValue *vals)
{
    return (JSValueConst *)vals;
}


/* from core/malloc.c */
static inline JSMallocBlockHeader *jsRegisterCode(void *pointer)
{
    return containerOf(pointer, JSMallocBlockHeader, user_data);
}


/* from core/runtime.c */
/* resize the array and update its size if req_size > *psize. The
   array is allocated with at least 'min_size' elements */
static inline int __js_expand_array(JSContext *context, void **parray, int elementSize,
                                   int *psize, int reqSize, int min_size)
{
    if (unlikely(reqSize > *psize))
        return __js_expand_array_realloc(context, parray, elementSize, psize, reqSize, min_size);
    else
        return 0;
}

/* resize the array and update its size if req_size > *psize. The
   array is allocated with at least 'min_size' elements. It is assumed
   that '*parray' is initially the statically allocated buffer
   'static_buf' of size '*psize' */
static inline int __js_expand_array_static(JSContext *context, void **parray, int elementSize,
                                           int *psize, int reqSize, void *staticBuffer)
{
    if (unlikely(reqSize > *psize))
        return __js_expand_array_static_realloc(context, parray, elementSize, psize, reqSize, staticBuffer);
    else
        return 0;
}

static inline int stringGet(const JSString *p, int index) {
    return p->isWideChar ? p->u.str16[index] : p->u.str8[index];
}

static inline BOOL atomIsFree(const JSAtomStruct *p)
{
    return (uintptr_t)p & 1;
}

/* set the new value and free the old value after (freeing the value
   can reallocate the object data) */
static inline void set_value(JSContext *context, JSValue *pval, JSValue new_val)
{
    JSValue old_val;
    old_val = *pval;
    *pval = new_val;
    context->FreeValue(old_val);
}

static inline BOOL isStrictMode(JSContext *context)
{
    JSStackFrame *frame = context->runtime->currentStackFrame;
    return (frame && (frame->jsMode & JS_MODE_STRICT));
}


/* from core/atom.c */
static inline BOOL __JS_AtomIsTaggedInt(JSAtom v)
{
    return (v & JS_ATOM_TAG_INT) != 0;
}

static inline uint32_t __JS_AtomToUInt32(JSAtom atom)
{
    return atom & ~JS_ATOM_TAG_INT;
}

static inline BOOL JS_IsEmptyString(JSValueConst v)
{
    return v.tag() == JS_TAG_STRING && JS_VALUE_GET_STRING(v)->length == 0;
}


/* from core/string.c */
static inline int stringBufferInitialize(JSContext *context, StringBuffer *s, int size)
{
    return stringBufferInit2(context, s, size, 0);
}

/* 0 <= c <= 0x10ffff */
static inline int stringBufferPutc(StringBuffer *s, uint32_t c)
{
    if (likely(s->length < s->size)) {
        if (s->isWideChar) {
            if (c < 0x10000) {
                s->str->u.str16[s->length++] = c;
                return 0;
            } else if (likely((s->length + 1) < s->size)) {
                s->str->u.str16[s->length++] = getHiSurrogate(c);
                s->str->u.str16[s->length++] = getLoSurrogate(c);
                return 0;
            }
        } else if (c < 0x100) {
            s->str->u.str8[s->length++] = c;
            return 0;
        }
    }
    return stringBufferPutcSlow(s, c);
}


/* from core/shape.c */
static inline size_t getShapeSize(size_t hashSize, size_t propertySize)
{
    return jsFlexSize(sizeof(JSShape) + jsArraySize(hashSize, sizeof(uint32_t)), propertySize, sizeof(JSShapeProperty));
}

static inline JSShapeProperty *getShapeProperty(JSShape *shape)
{
    return (JSShapeProperty *)((uint32_t *)(shape + 1) + shape->propertyHashMask + 1);
}

static forceInline JSShapeProperty *findOwnProperty(JSProperty **ppr,
                                                       JSObject *p,
                                                       JSAtom atom)
{
    JSShape *shape;
    JSShapeProperty *propertySlot, *property;
    intptr_t h;
    shape = p->shape;
    h = (uintptr_t)atom & shape->propertyHashMask;
    h = shape->hash_table[h];
    property = getShapeProperty(shape);
    while (h) {
        propertySlot = &property[h - 1];
        if (likely(propertySlot->atom == atom)) {
            *ppr = &p->property[h - 1];
            /* the compiler should be able to assume that pr != NULL here */
            return propertySlot;
        }
        h = propertySlot->hashNext;
    }
    *ppr = NULL;
    return NULL;
}


/* from core/exception.c */
static inline __exception int jsPollInterrupts(JSContext *context)
{
    if (unlikely(--context->interruptCounter <= 0)) {
        return __js_poll_interrupts(context);
    } else {
        return 0;
    }
}


/* from core/property.c */
/* return true if an element can be added to a fast array without further tests */
static forceInline BOOL canExtendFastArray(JSObject *p)
{
    JSObject *prototype;
    if (!p->extensible)
        return FALSE;
    prototype = p->shape->prototype;
    if (!prototype)
        return TRUE;
    return prototype->isStdArrayPrototype;
}


/* from core/bigint.c */
/* return 0 or 1 depending on the sign */
static inline int jsBigintSign(const JSBigInt *a)
{
    return a->tab[a->length - 1] >> (JS_LIMB_BITS - 1);
}


/* from core/convert.c */
static inline int JS_ToFloat64Free(JSContext *context, double *pres, JSValue value)
{
    uint32_t tag;

    tag = value.tag();
    if (tag <= JS_TAG_NULL) {
        *pres = value.as_int();
        return 0;
    } else if (JS_TAG_IS_FLOAT64(tag)) {
        *pres = value.asFloat64();
        return 0;
    } else {
        return __JS_ToFloat64Free(context, pres, value);
    }
}

static inline int JS_ToUint32Free(JSContext *context, uint32_t *pres, JSValue value)
{
    return JS_ToInt32Free(context, (int32_t *)pres, value);
}


/* from vm/serialize.c */
static inline BOOL isBe(void)
{
    union {
        uint16_t a;
        uint8_t  b;
    } u = {0x100};
    return u.b;
}


/* from core/runtime.c */
#if !defined(CONFIG_STACK_CHECK)
/* no stack limitation */
static inline uintptr_t jsGetStackPointer(void)
{
    return 0;
}

inline BOOL JSRuntime::CheckStackOverflow(size_t allocaSize)
{
    return FALSE;
}
#else
/* Note: OS and CPU dependent */
static inline uintptr_t jsGetStackPointer(void)
{
    return (uintptr_t)__builtin_frame_address(0);
}

inline BOOL JSRuntime::CheckStackOverflow(size_t allocaSize)
{
    JSRuntime *runtime = this;
    uintptr_t stackPointer;
    stackPointer = jsGetStackPointer() - allocaSize;
    return unlikely(stackPointer < runtime->stackLimit);
}
#endif

/* JSContext value helpers */
forceInline JSValue JSContext::NewBool(JS_BOOL value)
{
    return JS_MKVAL(JS_TAG_BOOL, (value != 0));
}

forceInline JSValue JSContext::NewInt32(int32_t value)
{
    return JS_MKVAL(JS_TAG_INT, value);
}

forceInline JSValue JSContext::NewCatchOffset(int32_t value)
{
    return JS_MKVAL(JS_TAG_CATCH_OFFSET, value);
}

forceInline JSValue JSContext::NewInt64(int64_t value)
{
    JSContext *context = this;
    JSValue v;
    if (value == (int32_t)value) {
        v = context->NewInt32(value);
    } else {
        v = __JS_NewFloat64(context, value);
    }
    return v;
}

forceInline JSValue JSContext::NewUint32(uint32_t value)
{
    JSContext *context = this;
    JSValue v;
    if (value <= 0x7fffffff) {
        v = context->NewInt32(value);
    } else {
        v = __JS_NewFloat64(context, value);
    }
    return v;
}

forceInline JSValue JSContext::NewFloat64(double d)
{
    JSContext *context = this;
    int32_t value;
    union {
        double d;
        uint64_t u;
    } u, t;
    if (d >= INT32_MIN && d <= INT32_MAX) {
        u.d = d;
        value = (int32_t)d;
        t.d = value;
        /* -0 cannot be represented as integer, so we compare the bit
           representation */
        if (u.u == t.u)
            return JS_MKVAL(JS_TAG_INT, value);
    }
    return __JS_NewFloat64(context, d);
}

inline JSValue JSContext::NewString(CString str)
{
    JSContext *context = this;
    return context->NewStringLen(str.p, str.length);
}

inline JS_BOOL JSContext::IsBigInt(JSValueConst v)
{
    int tag = JS_VALUE_GET_TAG(v);
    return tag == JS_TAG_BIG_INT || tag == JS_TAG_SHORT_BIG_INT;
}

inline void JSContext::FreeValue(JSValue v)
{
    JSContext *context = this;
    if (JS_VALUE_HAS_REF_COUNT(v)) {
        JSRefCountHeader *p = __js_rc(JS_VALUE_GET_PTR(v));
        if (--p->ref_count <= 0) {
            __JS_FreeValue(context, v);
        }
    }
}

inline JSValue JSContext::DupValue(JSValueConst v)
{
    if (JS_VALUE_HAS_REF_COUNT(v)) {
        JSRefCountHeader *p = __js_rc(JS_VALUE_GET_PTR(v));
        p->ref_count++;
    }
    return (JSValue)v;
}

inline int JSContext::ToUint32(uint32_t *pres, JSValueConst value)
{
    JSContext *context = this;
    return context->ToInt32((int32_t*)pres, value);
}

inline const char * JSContext::ToCStringLen(size_t *plen, JSValueConst val1)
{
    JSContext *context = this;
    return context->ToCStringLen2(plen, val1, 0);
}

inline const char * JSContext::ToCString(JSValueConst val1)
{
    JSContext *context = this;
    return context->ToCStringLen2(NULL, val1, 0);
}

forceInline JSValue JSContext::GetProperty(JSValueConst this_obj, JSAtom property)
{
    JSContext *context = this;
    return context->GetPropertyInternal(this_obj, property, this_obj, 0);
}

inline int JSContext::SetProperty(JSValueConst this_obj, JSAtom property, JSValue value)
{
    JSContext *context = this;
    return context->SetPropertyInternal(this_obj, property, value, this_obj, JS_PROP_THROW);
}

inline const char * JSContext::AtomToCString(JSAtom atom)
{
    JSContext *context = this;
    return context->AtomToCStringLen(NULL, atom);
}


inline JSValue JSContext::NewCFunction(JSCFunction *func, CString name, int length)
{
    JSContext *context = this;
    return context->NewCFunction2(func, name, length, JS_CFUNC_generic, 0);
}

inline JSValue JSContext::NewCFunctionMagic(JSCFunctionMagic *func, CString name, int length, JSCFunctionEnum cproto, int magic)
{
    JSContext *context = this;
    /* Used to squelch a -Wcast-function-type warning. */
    JSCFunctionType ft = { .generic_magic = func };
    return context->NewCFunction2(ft.generic, name, length, cproto, magic);
}

/* "use types": returns NULL if the value has the static type, else the
   message of the TypeError. Used by the check_type opcode and the chk_*
   register opcodes. */
static inline const char *jsCheckStaticType(JSValueConst v, JSStaticType t)
{
    switch (t) {
    case JSStaticType::JS_TYPE_F64ARR:
        return (v.tag() == JS_TAG_OBJECT && JS_VALUE_GET_OBJ(v)->class_id == JS_CLASS_FLOAT64_ARRAY) ?
            NULL : "Float64Array expected";
    case JSStaticType::JS_TYPE_I32ARR:
        return (v.tag() == JS_TAG_OBJECT && JS_VALUE_GET_OBJ(v)->class_id == JS_CLASS_INT32_ARRAY) ?
            NULL : "Int32Array expected";
    case JSStaticType::JS_TYPE_BOOL:
        return v.tag() == JS_TAG_BOOL ? NULL : "boolean expected";
    case JSStaticType::JS_TYPE_STRING:
        return v.tag() == JS_TAG_STRING ? NULL : "string expected";
    case JSStaticType::JS_TYPE_OBJECT:
        return v.tag() == JS_TAG_OBJECT ? NULL : "object expected";
    default:
        return "unsupported static type";
    }
}

/* JSRuntime helpers */
inline void JSRuntime::FreeValue(JSValue v)
{
    JSRuntime *runtime = this;
    if (JS_VALUE_HAS_REF_COUNT(v)) {
        JSRefCountHeader *p = __js_rc(JS_VALUE_GET_PTR(v));
        if (--p->ref_count <= 0) {
            __JS_FreeValueRT(runtime, v);
        }
    }
}

inline JSValue JSRuntime::DupValue(JSValueConst v)
{
    if (JS_VALUE_HAS_REF_COUNT(v)) {
        JSRefCountHeader *p = __js_rc(JS_VALUE_GET_PTR(v));
        p->ref_count++;
    }
    return (JSValue)v;
}

/* JSRuntime helpers */

#endif /* QUICKJS_INLINE_H */
