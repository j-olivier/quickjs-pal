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
static inline JSMallocBlockHeader *js_rc(void *ptr)
{
    return container_of(ptr, JSMallocBlockHeader, user_data);
}


/* from core/runtime.c */
/* resize the array and update its size if req_size > *psize. The
   array is allocated with at least 'min_size' elements */
static inline int __js_expand_array(JSContext *ctx, void **parray, int elem_size,
                                   int *psize, int req_size, int min_size)
{
    if (unlikely(req_size > *psize))
        return __js_expand_array_realloc(ctx, parray, elem_size, psize, req_size, min_size);
    else
        return 0;
}

/* resize the array and update its size if req_size > *psize. The
   array is allocated with at least 'min_size' elements. It is assumed
   that '*parray' is initially the statically allocated buffer
   'static_buf' of size '*psize' */
static inline int __js_expand_array_static(JSContext *ctx, void **parray, int elem_size,
                                           int *psize, int req_size, void *static_buf)
{
    if (unlikely(req_size > *psize))
        return __js_expand_array_static_realloc(ctx, parray, elem_size, psize, req_size, static_buf);
    else
        return 0;
}

static inline int string_get(const JSString *p, int idx) {
    return p->is_wide_char ? p->u.str16[idx] : p->u.str8[idx];
}

static inline BOOL atom_is_free(const JSAtomStruct *p)
{
    return (uintptr_t)p & 1;
}

/* set the new value and free the old value after (freeing the value
   can reallocate the object data) */
static inline void set_value(JSContext *ctx, JSValue *pval, JSValue new_val)
{
    JSValue old_val;
    old_val = *pval;
    *pval = new_val;
    ctx->FreeValue(old_val);
}

static inline BOOL is_strict_mode(JSContext *ctx)
{
    JSStackFrame *sf = ctx->rt->current_stack_frame;
    return (sf && (sf->js_mode & JS_MODE_STRICT));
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
    return v.tag() == JS_TAG_STRING && JS_VALUE_GET_STRING(v)->len == 0;
}


/* from core/string.c */
static inline int string_buffer_init(JSContext *ctx, StringBuffer *s, int size)
{
    return string_buffer_init2(ctx, s, size, 0);
}

/* 0 <= c <= 0x10ffff */
static inline int string_buffer_putc(StringBuffer *s, uint32_t c)
{
    if (likely(s->len < s->size)) {
        if (s->is_wide_char) {
            if (c < 0x10000) {
                s->str->u.str16[s->len++] = c;
                return 0;
            } else if (likely((s->len + 1) < s->size)) {
                s->str->u.str16[s->len++] = get_hi_surrogate(c);
                s->str->u.str16[s->len++] = get_lo_surrogate(c);
                return 0;
            }
        } else if (c < 0x100) {
            s->str->u.str8[s->len++] = c;
            return 0;
        }
    }
    return string_buffer_putc_slow(s, c);
}


/* from core/shape.c */
static inline size_t get_shape_size(size_t hash_size, size_t prop_size)
{
    return js_flex_size(sizeof(JSShape) + js_array_size(hash_size, sizeof(uint32_t)), prop_size, sizeof(JSShapeProperty));
}

static inline JSShapeProperty *get_shape_prop(JSShape *sh)
{
    return (JSShapeProperty *)((uint32_t *)(sh + 1) + sh->prop_hash_mask + 1);
}

static force_inline JSShapeProperty *find_own_property(JSProperty **ppr,
                                                       JSObject *p,
                                                       JSAtom atom)
{
    JSShape *sh;
    JSShapeProperty *pr, *prop;
    intptr_t h;
    sh = p->shape;
    h = (uintptr_t)atom & sh->prop_hash_mask;
    h = sh->hash_table[h];
    prop = get_shape_prop(sh);
    while (h) {
        pr = &prop[h - 1];
        if (likely(pr->atom == atom)) {
            *ppr = &p->prop[h - 1];
            /* the compiler should be able to assume that pr != NULL here */
            return pr;
        }
        h = pr->hash_next;
    }
    *ppr = NULL;
    return NULL;
}


/* from core/exception.c */
static inline __exception int js_poll_interrupts(JSContext *ctx)
{
    if (unlikely(--ctx->interrupt_counter <= 0)) {
        return __js_poll_interrupts(ctx);
    } else {
        return 0;
    }
}


/* from core/property.c */
/* return true if an element can be added to a fast array without further tests */
static force_inline BOOL can_extend_fast_array(JSObject *p)
{
    JSObject *proto;
    if (!p->extensible)
        return FALSE;
    proto = p->shape->proto;
    if (!proto)
        return TRUE;
    return proto->is_std_array_prototype;
}


/* from core/bigint.c */
/* return 0 or 1 depending on the sign */
static inline int js_bigint_sign(const JSBigInt *a)
{
    return a->tab[a->len - 1] >> (JS_LIMB_BITS - 1);
}


/* from core/convert.c */
static inline int JS_ToFloat64Free(JSContext *ctx, double *pres, JSValue val)
{
    uint32_t tag;

    tag = val.tag();
    if (tag <= JS_TAG_NULL) {
        *pres = val.as_int();
        return 0;
    } else if (JS_TAG_IS_FLOAT64(tag)) {
        *pres = val.as_float64();
        return 0;
    } else {
        return __JS_ToFloat64Free(ctx, pres, val);
    }
}

static inline int JS_ToUint32Free(JSContext *ctx, uint32_t *pres, JSValue val)
{
    return JS_ToInt32Free(ctx, (int32_t *)pres, val);
}


/* from vm/serialize.c */
static inline BOOL is_be(void)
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
static inline uintptr_t js_get_stack_pointer(void)
{
    return 0;
}

inline BOOL JSRuntime::CheckStackOverflow(size_t alloca_size)
{
    return FALSE;
}
#else
/* Note: OS and CPU dependent */
static inline uintptr_t js_get_stack_pointer(void)
{
    return (uintptr_t)__builtin_frame_address(0);
}

inline BOOL JSRuntime::CheckStackOverflow(size_t alloca_size)
{
    JSRuntime *rt = this;
    uintptr_t sp;
    sp = js_get_stack_pointer() - alloca_size;
    return unlikely(sp < rt->stack_limit);
}
#endif

/* JSContext value helpers */
force_inline JSValue JSContext::NewBool(JS_BOOL val)
{
    return JS_MKVAL(JS_TAG_BOOL, (val != 0));
}

force_inline JSValue JSContext::NewInt32(int32_t val)
{
    return JS_MKVAL(JS_TAG_INT, val);
}

force_inline JSValue JSContext::NewCatchOffset(int32_t val)
{
    return JS_MKVAL(JS_TAG_CATCH_OFFSET, val);
}

force_inline JSValue JSContext::NewInt64(int64_t val)
{
    JSContext *ctx = this;
    JSValue v;
    if (val == (int32_t)val) {
        v = ctx->NewInt32(val);
    } else {
        v = __JS_NewFloat64(ctx, val);
    }
    return v;
}

force_inline JSValue JSContext::NewUint32(uint32_t val)
{
    JSContext *ctx = this;
    JSValue v;
    if (val <= 0x7fffffff) {
        v = ctx->NewInt32(val);
    } else {
        v = __JS_NewFloat64(ctx, val);
    }
    return v;
}

force_inline JSValue JSContext::NewFloat64(double d)
{
    JSContext *ctx = this;
    int32_t val;
    union {
        double d;
        uint64_t u;
    } u, t;
    if (d >= INT32_MIN && d <= INT32_MAX) {
        u.d = d;
        val = (int32_t)d;
        t.d = val;
        /* -0 cannot be represented as integer, so we compare the bit
           representation */
        if (u.u == t.u)
            return JS_MKVAL(JS_TAG_INT, val);
    }
    return __JS_NewFloat64(ctx, d);
}

inline JSValue JSContext::NewString(CString str)
{
    JSContext *ctx = this;
    return ctx->NewStringLen(str.p, str.len);
}

inline JS_BOOL JSContext::IsBigInt(JSValueConst v)
{
    int tag = JS_VALUE_GET_TAG(v);
    return tag == JS_TAG_BIG_INT || tag == JS_TAG_SHORT_BIG_INT;
}

inline void JSContext::FreeValue(JSValue v)
{
    JSContext *ctx = this;
    if (JS_VALUE_HAS_REF_COUNT(v)) {
        JSRefCountHeader *p = __js_rc(JS_VALUE_GET_PTR(v));
        if (--p->ref_count <= 0) {
            __JS_FreeValue(ctx, v);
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

inline int JSContext::ToUint32(uint32_t *pres, JSValueConst val)
{
    JSContext *ctx = this;
    return ctx->ToInt32((int32_t*)pres, val);
}

inline const char * JSContext::ToCStringLen(size_t *plen, JSValueConst val1)
{
    JSContext *ctx = this;
    return ctx->ToCStringLen2(plen, val1, 0);
}

inline const char * JSContext::ToCString(JSValueConst val1)
{
    JSContext *ctx = this;
    return ctx->ToCStringLen2(NULL, val1, 0);
}

force_inline JSValue JSContext::GetProperty(JSValueConst this_obj, JSAtom prop)
{
    JSContext *ctx = this;
    return ctx->GetPropertyInternal(this_obj, prop, this_obj, 0);
}

inline int JSContext::SetProperty(JSValueConst this_obj, JSAtom prop, JSValue val)
{
    JSContext *ctx = this;
    return ctx->SetPropertyInternal(this_obj, prop, val, this_obj, JS_PROP_THROW);
}

inline const char * JSContext::AtomToCString(JSAtom atom)
{
    JSContext *ctx = this;
    return ctx->AtomToCStringLen(NULL, atom);
}


inline JSValue JSContext::NewCFunction(JSCFunction *func, CString name, int length)
{
    JSContext *ctx = this;
    return ctx->NewCFunction2(func, name, length, JS_CFUNC_generic, 0);
}

inline JSValue JSContext::NewCFunctionMagic(JSCFunctionMagic *func, CString name, int length, JSCFunctionEnum cproto, int magic)
{
    JSContext *ctx = this;
    /* Used to squelch a -Wcast-function-type warning. */
    JSCFunctionType ft = { .generic_magic = func };
    return ctx->NewCFunction2(ft.generic, name, length, cproto, magic);
}

/* "use types": returns NULL if the value has the static type, else the
   message of the TypeError. Used by the check_type opcode and the chk_*
   register opcodes. */
static inline const char *js_check_static_type(JSValueConst v, JSStaticType t)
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
    JSRuntime *rt = this;
    if (JS_VALUE_HAS_REF_COUNT(v)) {
        JSRefCountHeader *p = __js_rc(JS_VALUE_GET_PTR(v));
        if (--p->ref_count <= 0) {
            __JS_FreeValueRT(rt, v);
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
