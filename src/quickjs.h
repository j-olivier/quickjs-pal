/*
 * QuickJS Javascript Engine
 *
 * Copyright (c) 2017-2021 Fabrice Bellard
 * Copyright (c) 2017-2021 Charlie Gordon
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
#ifndef QUICKJS_H
#define QUICKJS_H

#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "pal/pal.h"

#ifdef __cplusplus
/* Bounded, non-owning view of 8-bit character data. It is built either from
   a string literal with CSTR() (the length is known at compile time, and a
   non-literal is rejected by the compiler) or from an explicit pointer and
   length. A bare const char * is deliberately not convertible, so that no
   unbounded nul-terminated read can be introduced by accident. */
struct CString {
    const char *p;
    size_t length;
    constexpr CString() : p(nullptr), length(0) {}
    constexpr CString(const char *p1, size_t len1) : p(p1), length(len1) {}
    CString(const char *) = delete;

    /* Bounded conversions of nul-terminated data that is not a source
       literal (OS or host data, tables, fixed size buffers). The length is
       never read past the given limit. */
    static CString FromNul(const char *s, size_t max_len) {
        size_t n = 0;
        while (n < max_len && s[n] != 0)
            n++;
        return CString(s, n);
    }
    /* comparison with a nul-terminated string, bounded by len */
    bool EqualsNul(const char *s) const {
        return strncmp(s, p, length) == 0 && s[length] == 0;
    }
    bool EqualsNulNoCase(const char *s) const {
        return strncasecmp(s, p, length) == 0 && s[length] == 0;
    }
    bool Equals(const char *s, size_t n) const {
        return n == length && memcmp(s, p, length) == 0;
    }
    template <size_t N> static CString FromArray(const char (&a)[N]) {
        return FromNul(a, N);
    }
};
#define CSTR(s) CString("" s, sizeof(s) - 1)
/* upper bound used when converting nul-terminated pointers of unknown size */
#define CSTRING_MAX_LEN 4096

extern "C" {
#endif

#if defined(__GNUC__) || defined(__clang__)
#define jsLikely(x)          __builtin_expect(!!(x), 1)
#define jsUnlikely(x)        __builtin_expect(!!(x), 0)
#define jsForceInline       inline __attribute__((always_inline))
#else
#define jsLikely(x)     (x)
#define jsUnlikely(x)   (x)
#define jsForceInline  inline
#endif

typedef struct JSRuntime JSRuntime;
typedef struct JSContext JSContext;
typedef struct JSClass JSClass;
typedef uint32_t JSClassID;
typedef uint32_t JSAtom;

#if INTPTR_MAX >= INT64_MAX
#define JS_PTR64
#define JS_PTR64_DEF(a) a
#else
#define JS_PTR64_DEF(a)
#endif

/* JSValue is always a NaN boxed 64 bit value. The payload (pointer or
   32 bit value) is stored in the low JS_NAN_BOX_TAG_SHIFT bits */
#if !defined(JS_PTR64)
#define JS_NAN_BOX_TAG_SHIFT 32
#else
/* we assume that all the heap pointers fit on 47 bits (checked by the
   default allocator) */
#define JS_NAN_BOX_TAG_SHIFT 47
#endif

#if defined(__SIZEOF_INT128__) && (INTPTR_MAX >= INT64_MAX)
#define JS_LIMB_BITS 64
#else
#define JS_LIMB_BITS 32
#endif

/* short BigInts are stored in the 32 bit payload */
#define JS_SHORT_BIG_INT_BITS 32

enum {
    /* all tags with a reference count are negative */
    JS_TAG_FIRST       = -8, /* first negative tag */
    JS_TAG_UNUSED0     = -8, /* currently unused */
    JS_TAG_BIG_INT     = -7,
    JS_TAG_SYMBOL      = -6,
    JS_TAG_STRING      = -5,
    JS_TAG_STRING_ROPE = -4,
    JS_TAG_MODULE      = -3, /* used internally */
    JS_TAG_FUNCTION_BYTECODE = -2, /* used internally */
    JS_TAG_OBJECT      = -1,

    JS_TAG_INT         = 0,
    JS_TAG_BOOL        = 1,
    JS_TAG_NULL        = 2,
    JS_TAG_UNDEFINED   = 3,
    JS_TAG_UNINITIALIZED = 4,
    JS_TAG_CATCH_OFFSET = 5,
    JS_TAG_EXCEPTION   = 6,
    JS_TAG_SHORT_BIG_INT = 7,
    JS_TAG_FLOAT64     = 8,
    /* any larger tag is FLOAT64 */
};

/* must match the layout of 'JSMallocBlockHeader' */
typedef struct JSRefCountHeader {
    int ref_count;
} JSRefCountHeader;

#define JS_FLOAT64_NAN NAN

/* tags >= JS_TAG_FLOAT64 are all floats (the double is stored in the tag and payload bits) */
#define JS_TAG_IS_FLOAT64(tag) ((unsigned)((tag) - JS_TAG_FIRST) >= (JS_TAG_FLOAT64 - JS_TAG_FIRST))

#define JS_FLOAT64_ADDEND (0x7ff8000000000000 + ((uint64_t)(-JS_TAG_FIRST) << JS_NAN_BOX_TAG_SHIFT))
#define JS_NAN_BITS (0xfff8000000000000 - JS_FLOAT64_ADDEND)

#ifdef __cplusplus
/* strongly typed NaN boxed value: no implicit conversion from or to
   integers, pointers or doubles. The layout and the calling convention
   are the same as a plain uint64_t. */
struct JSValue {
    uint64_t bits;

    static constexpr JSValue from_bits(uint64_t b) { JSValue v = { b }; return v; }
    static constexpr JSValue makeValue(int tag, uint32_t value) {
        return from_bits(((uint64_t)tag << JS_NAN_BOX_TAG_SHIFT) | value);
    }
    static JSValue makePointer(int tag, const void *p) {
        return from_bits(((uint64_t)tag << JS_NAN_BOX_TAG_SHIFT) | (uintptr_t)p);
    }

    constexpr bool operator==(JSValue o) const { return bits == o.bits; }
    constexpr bool operator!=(JSValue o) const { return bits != o.bits; }

    /* the tag is a single arithmetic shift: keep it branch free */
    constexpr int tag() const { return (int)((int64_t)bits >> JS_NAN_BOX_TAG_SHIFT); }
    /* same as tag(), but return JS_TAG_FLOAT64 for all the floats */
    int normTag() const {
        int t = tag();
        return JS_TAG_IS_FLOAT64(t) ? JS_TAG_FLOAT64 : t;
    }
    constexpr int as_int() const { return (int)bits; }
    constexpr int asBool() const { return (int)bits; }
    constexpr int asShortBigInt() const { return (int)bits; }
    void *asPointer() const {
        return (void *)(intptr_t)(bits & (((uint64_t)1 << JS_NAN_BOX_TAG_SHIFT) - 1));
    }
    double asFloat64() const {
        union { uint64_t u; double d; } u;
        u.u = bits + JS_FLOAT64_ADDEND;
        return u.d;
    }
    constexpr bool is_nan() const { return tag() == (int)((int64_t)JS_NAN_BITS >> JS_NAN_BOX_TAG_SHIFT); }
    constexpr bool hasReferenceCount() const { return (unsigned)tag() >= (unsigned)JS_TAG_FIRST; }

    static constexpr bool bothInt(JSValue a, JSValue b) { return (a.tag() | b.tag()) == 0; }
    static constexpr bool bothFloat(JSValue a, JSValue b) {
        return JS_TAG_IS_FLOAT64(a.tag()) && JS_TAG_IS_FLOAT64(b.tag());
    }
};
static_assert(sizeof(JSValue) == sizeof(uint64_t), "JSValue must stay a single register");
static_assert(__is_trivially_copyable(JSValue), "JSValue must be trivially copyable");
typedef JSValue JSValueConst;
#define JS_VALUE_GET_TAG(v) ((v).tag())
#define JS_VALUE_GET_INT(v) ((v).as_int())
#define JS_VALUE_GET_BOOL(v) ((v).asBool())
#define JS_VALUE_GET_SHORT_BIG_INT(v) ((v).asShortBigInt())
#define JS_VALUE_GET_PTR(v) ((v).asPointer())
#define JS_VALUE_GET_NORM_TAG(v) ((v).normTag())
#define JS_VALUE_GET_FLOAT64(v) ((v).asFloat64())
#define JS_VALUE_IS_NAN(v) ((v).is_nan())
#define JS_VALUE_HAS_REF_COUNT(v) ((v).hasReferenceCount())
#define JS_VALUE_IS_BOTH_INT(v1, v2) JSValue::bothInt((v1), (v2))
#define JS_VALUE_IS_BOTH_FLOAT(v1, v2) JSValue::bothFloat((v1), (v2))
#define JS_MKVAL(tag, value) JSValue::makeValue((tag), (uint32_t)(value))
#define JS_MKPTR(tag, pointer) JSValue::makePointer((tag), (pointer))
#define JS_NAN JSValue::from_bits(JS_NAN_BITS)
#else
typedef uint64_t JSValue;
#define JSValueConst JSValue
#define JS_MKVAL(tag, value) (((uint64_t)(tag) << JS_NAN_BOX_TAG_SHIFT) | (uint32_t)(value))
#define JS_MKPTR(tag, pointer) (((uint64_t)(tag) << JS_NAN_BOX_TAG_SHIFT) | (uintptr_t)(pointer))
#define JS_NAN JS_NAN_BITS
#define JS_VALUE_GET_TAG(v) (int)((int64_t)(v) >> JS_NAN_BOX_TAG_SHIFT)
#define JS_VALUE_GET_INT(v) (int)(v)
#define JS_VALUE_GET_BOOL(v) (int)(v)
#define JS_VALUE_GET_SHORT_BIG_INT(v) (int)(v)
#define JS_VALUE_GET_PTR(v) (void *)(intptr_t)((v) & (((uint64_t)1 << JS_NAN_BOX_TAG_SHIFT) - 1))
#define JS_VALUE_GET_NORM_TAG(v) (JS_TAG_IS_FLOAT64(JS_VALUE_GET_TAG(v)) ? JS_TAG_FLOAT64 : JS_VALUE_GET_TAG(v))
#define JS_VALUE_HAS_REF_COUNT(v) ((unsigned)JS_VALUE_GET_TAG(v) >= (unsigned)JS_TAG_FIRST)
#define JS_VALUE_IS_BOTH_INT(v1, v2) ((JS_VALUE_GET_TAG(v1) | JS_VALUE_GET_TAG(v2)) == 0)
#define JS_VALUE_IS_BOTH_FLOAT(v1, v2) (JS_TAG_IS_FLOAT64(JS_VALUE_GET_TAG(v1)) && JS_TAG_IS_FLOAT64(JS_VALUE_GET_TAG(v2)))
#endif

static inline JSValue __JS_NewFloat64(JSContext *context, double d)
{
    union {
        double d;
        uint64_t u64;
    } u;
    uint64_t v;
    u.d = d;
    /* normalize NaN */
    if (jsUnlikely(d != d))
        v = JS_NAN_BITS;
    else
        v = u.u64 - JS_FLOAT64_ADDEND;
#ifdef __cplusplus
    return JSValue::from_bits(v);
#else
    return v;
#endif
}

static inline JSValue __JS_NewShortBigInt(JSContext *context, int32_t d)
{
    return JS_MKVAL(JS_TAG_SHORT_BIG_INT, d);
}


/* special values */
#define JS_NULL      JS_MKVAL(JS_TAG_NULL, 0)
#define JS_UNDEFINED JS_MKVAL(JS_TAG_UNDEFINED, 0)
#define JS_FALSE     JS_MKVAL(JS_TAG_BOOL, 0)
#define JS_TRUE      JS_MKVAL(JS_TAG_BOOL, 1)
#define JS_EXCEPTION JS_MKVAL(JS_TAG_EXCEPTION, 0)
#define JS_UNINITIALIZED JS_MKVAL(JS_TAG_UNINITIALIZED, 0)

/* flags for object properties */
#define JS_PROP_CONFIGURABLE  (1 << 0)
#define JS_PROP_WRITABLE      (1 << 1)
#define JS_PROP_ENUMERABLE    (1 << 2)
#define JS_PROP_C_W_E         (JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE | JS_PROP_ENUMERABLE)
#define JS_PROP_LENGTH        (1 << 3) /* used internally in Arrays */
#define JS_PROP_TMASK         (3 << 4) /* mask for NORMAL, GETSET, VARREF, AUTOINIT */
#define JS_PROP_NORMAL         (0 << 4)
#define JS_PROP_GETSET         (1 << 4)
#define JS_PROP_VARREF         (2 << 4) /* used internally */
#define JS_PROP_AUTOINIT       (3 << 4) /* used internally */

/* flags for JS_DefineProperty */
#define JS_PROP_HAS_SHIFT        8
#define JS_PROP_HAS_CONFIGURABLE (1 << 8)
#define JS_PROP_HAS_WRITABLE     (1 << 9)
#define JS_PROP_HAS_ENUMERABLE   (1 << 10)
#define JS_PROP_HAS_GET          (1 << 11)
#define JS_PROP_HAS_SET          (1 << 12)
#define JS_PROP_HAS_VALUE        (1 << 13)

/* throw an exception if false would be returned
   (JS_DefineProperty/JS_SetProperty) */
#define JS_PROP_THROW            (1 << 14)
/* throw an exception if false would be returned in strict mode
   (JS_SetProperty) */
#define JS_PROP_THROW_STRICT     (1 << 15)

#define JS_PROP_NO_EXOTIC        (1 << 16) /* internal use */

#ifndef JS_DEFAULT_STACK_SIZE
#define JS_DEFAULT_STACK_SIZE (1024 * 1024)
#endif

/* default size of the call frame buffer */
#ifndef JS_DEFAULT_VM_STACK_SIZE
#define JS_DEFAULT_VM_STACK_SIZE (64 * 1024)
#endif

/* JS_Eval() flags */
#define JS_EVAL_TYPE_GLOBAL   (0 << 0) /* global code (default) */
#define JS_EVAL_TYPE_MODULE   (1 << 0) /* module code */
#define JS_EVAL_TYPE_DIRECT   (2 << 0) /* direct call (internal use) */
#define JS_EVAL_TYPE_INDIRECT (3 << 0) /* indirect call (internal use) */
#define JS_EVAL_TYPE_MASK     (3 << 0)

#define JS_EVAL_FLAG_STRICT   (1 << 3) /* force 'strict' mode */
/* compile but do not run. The result is an object with a
   JS_TAG_FUNCTION_BYTECODE or JS_TAG_MODULE tag. It can be executed
   with JS_EvalFunction(). */
#define JS_EVAL_FLAG_COMPILE_ONLY (1 << 5)
/* don't include the stack frames before this eval in the Error() backtraces */
#define JS_EVAL_FLAG_BACKTRACE_BARRIER (1 << 6)
/* allow top-level await in normal script. JS_Eval() returns a
   promise. Only allowed with JS_EVAL_TYPE_GLOBAL */
#define JS_EVAL_FLAG_ASYNC (1 << 7)

typedef JSValue JSCFunction(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues);
typedef JSValue JSCFunctionMagic(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues, int magic);
typedef JSValue JSCFunctionData(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues, int magic, JSValue *functionData);

typedef struct JSMallocState {
    size_t mallocCount;
    size_t mallocSize;
    size_t mallocLimit;
    void *opaque; /* user opaque */
    JSPal *pal;
} JSMallocState;

typedef struct JSMallocFunctions {
    void *(*jsMalloc)(JSMallocState *s, size_t size);
    void (*jsFree)(JSMallocState *s, void *pointer);
    void *(*jsReallocate)(JSMallocState *s, void *pointer, size_t size);
    size_t (*jsMallocUsableSize)(JSMallocState *s, const void *pointer);
} JSMallocFunctions;

typedef struct JSGCObjectHeader JSGCObjectHeader;

JSRuntime *JS_NewRuntime(void);
void JS_VMDumpStats(JSRuntime *runtime);
/* info lifetime must exceed that of rt */
/* use 0 to disable maximum stack size check */
/* should be called when changing thread to update the stack top value
   used to check stack overflow. */
/* Set the fixed-size buffer used for JS call frames (arguments,
   local variables, operand stack). 'buf' must stay valid and unused
   by anything else while 'rt' is alive.
   If 'buf' is NULL, the runtime allocates and owns its own buffer:
   'size' bytes, or JS_DEFAULT_VM_STACK_SIZE bytes if 'size' is 0.
   Do not call this while JS code is running on 'rt'. */
JSRuntime *JS_NewRuntime2(const JSMallocFunctions *mf, void *opaque, JSPal *pal);
typedef void JS_MarkFunc(JSRuntime *runtime, JSGCObjectHeader *gp);

void JS_FreeContext(JSContext *s);



/* the following functions are used to select the intrinsic object to
   save memory */
#ifdef CONFIG_TEMPORAL_INTL
#endif

JSValue js_string_codePointRange(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues);

void *jsReallocateRuntime(JSRuntime *runtime, void *pointer, size_t size);

void *jsMalloc(JSContext *context, size_t size);
void jsFree(JSContext *context, void *pointer);
void *jsReallocate(JSContext *context, void *pointer, size_t size);
size_t jsMallocUsableSize(JSContext *context, const void *pointer);
void *jsRealloc2(JSContext *context, void *pointer, size_t size, size_t *pslack);
void *jsMallocz(JSContext *context, size_t size);

typedef struct JSMemoryUsage {
    int64_t mallocSize, mallocLimit, memoryUsedSize;
    int64_t mallocCount;
    int64_t memoryUsedCount;
    int64_t atomCount, atomSize;
    int64_t stringCount, str_size;
    int64_t objectCount, obj_size;
    int64_t prop_count, propertySize;
    int64_t shapeCount, shapeSize;
    int64_t jsFunctionCount, jsFunctionSize, jsFunctionCodeSize;
    int64_t jsFunctionPc2lineCount, jsFunctionPc2lineSize;
    int64_t cFunctionCount, array_count;
    int64_t fastArrayCount, fastArrayElements;
    int64_t binaryObjectCount, binaryObjectSize;
} JSMemoryUsage;

void JS_DumpMemoryUsage(JSPal *pal, const JSMemoryUsage *s, JSRuntime *runtime);

/* atom support */
#define JS_ATOM_NULL 0


/* object class support */

typedef struct JSPropertyEnum {
    JS_BOOL isEnumerable;
    JSAtom atom;
} JSPropertyEnum;

typedef struct JSPropertyDescriptor {
    int flags;
    JSValue value;
    JSValue getter;
    JSValue setter;
} JSPropertyDescriptor;

typedef struct JSClassExoticMethods {
    /* Return -1 if exception (can only happen in case of Proxy object),
       FALSE if the property does not exists, TRUE if it exists. If 1 is
       returned, the property descriptor 'desc' is filled if != NULL. */
    int (*getOwnProperty)(JSContext *context, JSPropertyDescriptor *descriptor,
                             JSValueConst object, JSAtom property);
    /* '*ptab' should hold the '*plen' property keys. Return 0 if OK,
       -1 if exception. The 'is_enumerable' field is ignored.
    */
    int (*getOwnPropertyNames)(JSContext *context, JSPropertyEnum **ptab,
                                  uint32_t *plen,
                                  JSValueConst object);
    /* return < 0 if exception, or TRUE/FALSE */
    int (*deleteProperty)(JSContext *context, JSValueConst object, JSAtom property);
    /* return < 0 if exception or TRUE/FALSE */
    int (*defineOwnProperty)(JSContext *context, JSValueConst this_obj,
                               JSAtom property, JSValueConst value,
                               JSValueConst getter, JSValueConst setter,
                               int flags);
    /* The following methods can be emulated with the previous ones,
       so they are usually not needed */
    /* return < 0 if exception or TRUE/FALSE */
    int (*hasProperty)(JSContext *context, JSValueConst object, JSAtom atom);
    JSValue (*get_property)(JSContext *context, JSValueConst object, JSAtom atom,
                            JSValueConst receiver);
    /* return < 0 if exception or TRUE/FALSE */
    int (*set_property)(JSContext *context, JSValueConst object, JSAtom atom,
                        JSValueConst value, JSValueConst receiver, int flags);

    /* To get a consistent object behavior when get_prototype != NULL,
       get_property, set_property and set_prototype must be != NULL
       and the object must be created with a JS_NULL prototype. */
    JSValue (*getPrototype)(JSContext *context, JSValueConst object);
    /* return < 0 if exception or TRUE/FALSE */
    int (*setPrototype)(JSContext *context, JSValueConst object, JSValueConst prototypeValue);
    /* return < 0 if exception or TRUE/FALSE */
    int (*isExtensible)(JSContext *context, JSValueConst object);
    /* return < 0 if exception or TRUE/FALSE */
    int (*preventExtensions)(JSContext *context, JSValueConst object);
} JSClassExoticMethods;

typedef void JSClassFinalizer(JSRuntime *runtime, JSValue value);
typedef void JSClassGCMark(JSRuntime *runtime, JSValueConst value,
                           JS_MarkFunc *markFunction);
#define JS_CALL_FLAG_CONSTRUCTOR (1 << 0)
typedef JSValue JSClassCall(JSContext *context, JSValueConst functionObject,
                            JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues,
                            int flags);

typedef struct JSClassDef {
    const char *class_name;
    JSClassFinalizer *finalizer;
    JSClassGCMark *gc_mark;
    /* if call != NULL, the object is a function. If (flags &
       JS_CALL_FLAG_CONSTRUCTOR) != 0, the function is called as a
       constructor. In this case, 'this_val' is new.target. A
       constructor call only happens if the object constructor bit is
       set (see JS_SetConstructorBit()). */
    JSClassCall *call;
    /* XXX: suppress this indirection ? It is here only to save memory
       because only a few classes need these methods */
    JSClassExoticMethods *exotic;
} JSClassDef;

#define JS_INVALID_CLASS_ID 0
JSClassID JS_NewClassID(JSClassID *pclassId, JSPal *pal);
/* Returns the class ID if `v` is an object, otherwise returns JS_INVALID_CLASS_ID. */
JSClassID JS_GetClassID(JSValueConst v);

/* value handling */








static inline JS_BOOL JS_IsNumber(JSValueConst v)
{
    int tag = JS_VALUE_GET_TAG(v);
    return tag == JS_TAG_INT || JS_TAG_IS_FLOAT64(tag);
}


static inline JS_BOOL JS_IsBool(JSValueConst v)
{
    return JS_VALUE_GET_TAG(v) == JS_TAG_BOOL;
}

static inline JS_BOOL JS_IsNull(JSValueConst v)
{
    return JS_VALUE_GET_TAG(v) == JS_TAG_NULL;
}

static inline JS_BOOL JS_IsUndefined(JSValueConst v)
{
    return JS_VALUE_GET_TAG(v) == JS_TAG_UNDEFINED;
}

static inline JS_BOOL JS_IsException(JSValueConst v)
{
    return jsUnlikely(JS_VALUE_GET_TAG(v) == JS_TAG_EXCEPTION);
}

static inline JS_BOOL JS_IsUninitialized(JSValueConst v)
{
    return jsUnlikely(JS_VALUE_GET_TAG(v) == JS_TAG_UNINITIALIZED);
}

static inline JS_BOOL JS_IsString(JSValueConst v)
{
    return JS_VALUE_GET_TAG(v) == JS_TAG_STRING ||
        JS_VALUE_GET_TAG(v) == JS_TAG_STRING_ROPE;
}

static inline JS_BOOL JS_IsSymbol(JSValueConst v)
{
    return JS_VALUE_GET_TAG(v) == JS_TAG_SYMBOL;
}

static inline JS_BOOL JS_IsObject(JSValueConst v)
{
    return JS_VALUE_GET_TAG(v) == JS_TAG_OBJECT;
}


/* Fatal error: like ThrowInternalError(), but the exception cannot be caught by a
   script try/catch. Replaces abort(): the host reads the code and message via the getters. */
enum {
    JS_FATAL_ERROR_NONE     = 0,
    JS_FATAL_ERROR_INTERNAL = 1,
};

void __JS_FreeValue(JSContext *context, JSValue v);

static inline JSRefCountHeader *__js_rc(void *pointer)
{
    return (JSRefCountHeader *)((uint32_t *)pointer - 1);
}

void __JS_FreeValueRT(JSRuntime *runtime, JSValue v);




#define JS_HINT_STRING  0
#define JS_HINT_NUMBER  1
#define JS_HINT_NONE    2
 /* return -1 for JS_EXCEPTION */
/* return an exception if 'val' is a Number */
/* same as JS_ToInt64() but allow BigInt */




JS_BOOL JS_IsFunction(JSContext* context, JSValueConst value);
JS_BOOL JS_IsConstructor(JSContext* context, JSValueConst value);





#define JS_GPN_STRING_MASK  (1 << 0)
#define JS_GPN_SYMBOL_MASK  (1 << 1)
#define JS_GPN_PRIVATE_MASK (1 << 2)
/* only include the enumerable properties */
#define JS_GPN_ENUM_ONLY    (1 << 4)
/* set theJSPropertyEnum.is_enumerable field */
#define JS_GPN_SET_ENUM     (1 << 5)


JS_BOOL JS_DetectModule(const char *input, size_t inputLength);
/* 'input' must be zero terminated i.e. input[input_len] = '\0'. */
/* same as JS_Eval() but with an explicit 'this_obj' parameter */
JSValue JS_GetGlobalObject(JSContext *context);
void JS_SetOpaque(JSValue object, void *opaque);
void *JS_GetOpaque(JSValueConst object, JSClassID class_id);
void *JS_GetAnyOpaque(JSValueConst object, JSClassID *class_id);

/* 'buf' must be zero terminated i.e. buf[buf_len] = '\0'. */
#define JS_PARSE_JSON_EXT (1 << 0) /* allow extended JSON */

typedef void JSFreeArrayBufferDataFunc(JSRuntime *runtime, void *opaque, void *pointer);
JS_BOOL JS_IsArrayBuffer(JSValueConst object);
// returns true or false if obj is an ArrayBuffer, -1 otherwise
int JS_IsImmutableArrayBuffer(JSValueConst object);
// returns 0 if obj is an ArrayBuffer, -1 otherwise
int JS_SetImmutableArrayBuffer(JSValueConst object, JS_BOOL immutable);

typedef enum JSTypedArrayEnum {
    JS_TYPED_ARRAY_UINT8C = 0,
    JS_TYPED_ARRAY_INT8,
    JS_TYPED_ARRAY_UINT8,
    JS_TYPED_ARRAY_INT16,
    JS_TYPED_ARRAY_UINT16,
    JS_TYPED_ARRAY_INT32,
    JS_TYPED_ARRAY_UINT32,
    JS_TYPED_ARRAY_BIG_INT64,
    JS_TYPED_ARRAY_BIG_UINT64,
    JS_TYPED_ARRAY_FLOAT16,
    JS_TYPED_ARRAY_FLOAT32,
    JS_TYPED_ARRAY_FLOAT64,
} JSTypedArrayEnum;

/* returns -1 if not a typed array otherwise return a JSTypedArrayEnum value */
int JS_GetTypedArrayType(JSValueConst object);
typedef struct {
    void *(*sharedArrayBufferAllocate)(void *opaque, size_t size);
    void (*sharedArrayBufferFree)(void *opaque, void *pointer);
    void (*sharedArrayBufferDuplicate)(void *opaque, void *pointer);
    void *sharedArrayBufferOpaque;
} JSSharedArrayBufferFunctions;
typedef void JS_AtomicsAsyncWaker(JSRuntime *runtime, void *opaque);
                             
typedef enum JSPromiseStateEnum {
    JS_PROMISE_PENDING,
    JS_PROMISE_FULFILLED,
    JS_PROMISE_REJECTED,
} JSPromiseStateEnum;


/* is_handled = TRUE means that the rejection is handled */
typedef void JSHostPromiseRejectionTracker(JSContext *context, JSValueConst promise,
                                           JSValueConst reason,
                                           JS_BOOL isHandled, void *opaque);

/* return != 0 if the JS code needs to be interrupted */
typedef int JSInterruptHandler(JSRuntime *runtime, void *opaque);
/* if can_block is TRUE, Atomics.wait() can be used */
/* select which debug info is stripped from the compiled code */
#define JS_STRIP_SOURCE (1 << 0) /* strip source code */
#define JS_STRIP_DEBUG  (1 << 1) /* strip all debug info including source code */

/* set the [IsHTMLDDA] internal slot */

typedef struct JSModuleDef JSModuleDef;

/* return the module specifier (allocated with js_malloc()) or NULL if
   exception */
typedef char *JSModuleNormalizeFunc(JSContext *context,
                                    const char *moduleBaseName,
                                    const char *module_name, void *opaque);
typedef JSModuleDef *JSModuleLoaderFunc(JSContext *context,
                                        const char *module_name, void *opaque);
typedef JSModuleDef *JSModuleLoaderFunc2(JSContext *context,
                                         const char *module_name, void *opaque,
                                         JSValueConst attributes);
/* return -1 if exception, 0 if OK */
typedef int JSModuleCheckSupportedImportAttributes(JSContext *context, void *opaque,
                                                   JSValueConst attributes);
                                                   
/* module_normalize = NULL is allowed and invokes the default module
   filename normalizer */
/* same as JS_SetModuleLoaderFunc but with attributes. if
   module_check_attrs = NULL, no attribute checking is done. */
/* return the import.meta object of a module */

/* JS Job support */

typedef JSValue JSJobFunc(JSContext *context, int argumentCount, JSValueConst *argumentValues);
int JS_EnqueueJob(JSContext *context, JSJobFunc *jobFunction, int argumentCount, JSValueConst *argumentValues);


/* Object Writer/Reader (currently only used to handle precompiled code) */
#define JS_WRITE_OBJ_BYTECODE  (1 << 0) /* allow function/module */
#define JS_WRITE_OBJ_BSWAP     (1 << 1) /* byte swapped output */
#define JS_WRITE_OBJ_SAB       (1 << 2) /* allow SharedArrayBuffer */
#define JS_WRITE_OBJ_REFERENCE (1 << 3) /* allow object references to
                                           encode arbitrary object
                                           graph */

#define JS_READ_OBJ_BYTECODE  (1 << 0) /* allow function/module */
#define JS_READ_OBJ_ROM_DATA  (1 << 1) /* avoid duplicating 'buf' data */
#define JS_READ_OBJ_SAB       (1 << 2) /* allow SharedArrayBuffer */
#define JS_READ_OBJ_REFERENCE (1 << 3) /* allow object references */
/* instantiate and evaluate a bytecode function. Only used when
   reading a script or module with JS_ReadObject() */
/* load the dependencies of the module 'obj'. Useful when JS_ReadObject()
   returns a module. */

/* only exported for os.Worker() */
/* only exported for os.Worker() */

/* C function definition */
typedef enum JSCFunctionEnum {  /* XXX: should rename for namespace isolation */
    JS_CFUNC_generic,
    JS_CFUNC_generic_magic,
    JS_CFUNC_constructor,
    JS_CFUNC_constructor_magic,
    JS_CFUNC_constructor_or_func,
    JS_CFUNC_constructor_or_func_magic,
    JS_CFUNC_constructor_or_func_flags,
    JS_CFUNC_f_f,
    JS_CFUNC_f_f_f,
    JS_CFUNC_getter,
    JS_CFUNC_setter,
    JS_CFUNC_getter_magic,
    JS_CFUNC_setter_magic,
    JS_CFUNC_iterator_next,
} JSCFunctionEnum;

typedef union JSCFunctionType {
    JSCFunction *generic;
    JSValue (*generic_magic)(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues, int magic);
    JSCFunction *constructor;
    JSValue (*constructor_magic)(JSContext *context, JSValueConst new_target, int argumentCount, JSValueConst *argumentValues, int magic);
    JSCFunction *constructor_or_func;
    JSValue (*constructor_or_func_flags)(JSContext *context, JSValueConst functionObject, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues, int flags);
    double (*f_f)(double);
    double (*f_f_f)(double, double);
    JSValue (*getter)(JSContext *context, JSValueConst thisValue);
    JSValue (*setter)(JSContext *context, JSValueConst thisValue, JSValueConst value);
    JSValue (*getter_magic)(JSContext *context, JSValueConst thisValue, int magic);
    JSValue (*setter_magic)(JSContext *context, JSValueConst thisValue, JSValueConst value, int magic);
    JSValue (*iterator_next)(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues, int *pdone, int magic);
} JSCFunctionType;






/* C property definition */

typedef struct JSCFunctionListEntry {
    CString name;
    uint8_t propertyFlags;
    uint8_t def_type;
    int16_t magic;
    union {
        struct {
            uint8_t length; /* XXX: should move outside union */
            uint8_t cproto; /* XXX: should move outside union */
            JSCFunctionType cfunc;
        } func;
        struct {
            JSCFunctionType get;
            JSCFunctionType set;
        } getset;
        struct {
            CString name;
            int base;
        } alias;
        struct {
            const struct JSCFunctionListEntry *tab;
            int length;
        } prop_list;
        CString str;
        int32_t i32;
        int64_t i64;
        double f64;
    } u;
} JSCFunctionListEntry;

#define JS_DEF_CFUNC          0
#define JS_DEF_CGETSET        1
#define JS_DEF_CGETSET_MAGIC  2
#define JS_DEF_PROP_STRING    3
#define JS_DEF_PROP_INT32     4
#define JS_DEF_PROP_INT64     5
#define JS_DEF_PROP_DOUBLE    6
#define JS_DEF_PROP_UNDEFINED 7
#define JS_DEF_OBJECT         8
#define JS_DEF_ALIAS          9
#define JS_DEF_PROP_ATOM     10
#define JS_DEF_PROP_BOOL     11

/* Note: c++ does not like nested designators */
#define JS_CFUNC_DEF(name, length, func1) { CSTR(name), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE, JS_DEF_CFUNC, 0, .u = { .func = { length, JS_CFUNC_generic, { .generic = func1 } } } }
#define JS_CFUNC_MAGIC_DEF(name, length, func1, magic) { CSTR(name), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE, JS_DEF_CFUNC, magic, .u = { .func = { length, JS_CFUNC_generic_magic, { .generic_magic = func1 } } } }
#define JS_CFUNC_SPECIAL_DEF(name, length, cproto, func1) { CSTR(name), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE, JS_DEF_CFUNC, 0, .u = { .func = { length, JS_CFUNC_ ## cproto, { .cproto = func1 } } } }
#define JS_ITERATOR_NEXT_DEF(name, length, func1, magic) { CSTR(name), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE, JS_DEF_CFUNC, magic, .u = { .func = { length, JS_CFUNC_iterator_next, { .iterator_next = func1 } } } }
#define JS_CGETSET_DEF(name, fgetter, fsetter) { CSTR(name), JS_PROP_CONFIGURABLE, JS_DEF_CGETSET, 0, .u = { .getset = { .get = { .getter = fgetter }, .set = { .setter = fsetter } } } }
#define JS_CGETSET_MAGIC_DEF(name, fgetter, fsetter, magic) { CSTR(name), JS_PROP_CONFIGURABLE, JS_DEF_CGETSET_MAGIC, magic, .u = { .getset = { .get = { .getter_magic = fgetter }, .set = { .setter_magic = fsetter } } } }
#define JS_PROP_STRING_DEF(name, cstr, propertyFlags) { CSTR(name), propertyFlags, JS_DEF_PROP_STRING, 0, .u = { .str = CSTR(cstr) } }
#define JS_PROP_INT32_DEF(name, value, propertyFlags) { CSTR(name), propertyFlags, JS_DEF_PROP_INT32, 0, .u = { .i32 = value } }
#define JS_PROP_INT64_DEF(name, value, propertyFlags) { CSTR(name), propertyFlags, JS_DEF_PROP_INT64, 0, .u = { .i64 = value } }
#define JS_PROP_DOUBLE_DEF(name, value, propertyFlags) { CSTR(name), propertyFlags, JS_DEF_PROP_DOUBLE, 0, .u = { .f64 = value } }
#define JS_PROP_UNDEFINED_DEF(name, propertyFlags) { CSTR(name), propertyFlags, JS_DEF_PROP_UNDEFINED, 0, .u = { .i32 = 0 } }
#define JS_PROP_ATOM_DEF(name, value, propertyFlags) { CSTR(name), propertyFlags, JS_DEF_PROP_ATOM, 0, .u = { .i32 = value } }
#define JS_PROP_BOOL_DEF(name, value, propertyFlags) { CSTR(name), propertyFlags, JS_DEF_PROP_BOOL, 0, .u = { .i32 = value } }
#define JS_OBJECT_DEF(name, tab, length, propertyFlags) { CSTR(name), propertyFlags, JS_DEF_OBJECT, 0, .u = { .prop_list = { tab, length } } }
#define JS_ALIAS_DEF(name, from) { CSTR(name), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE, JS_DEF_ALIAS, 0, .u = { .alias = { CSTR(from), -1 } } }
#define JS_ALIAS_BASE_DEF(name, from, base) { CSTR(name), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE, JS_DEF_ALIAS, 0, .u = { .alias = { CSTR(from), base } } }


#define JS_NEW_CTOR_NO_GLOBAL   (1 << 0) /* don't create a global binding */
#define JS_NEW_CTOR_PROTO_CLASS (1 << 1) /* the prototype class is 'class_id' instead of JS_CLASS_OBJECT */
#define JS_NEW_CTOR_PROTO_EXIST (1 << 2) /* the prototype is already defined */
#define JS_NEW_CTOR_READONLY    (1 << 3) /* read-only constructor field */


/* iterator helpers */


#ifdef CONFIG_TEMPORAL_INTL
/*
 * Internal string helpers: caller must ensure 'val' is a JS_TAG_STRING
 * (use JS_ToString() which never returns a rope). We may later export
 * an opaque struct JSString and use it as parameter instead.
 */
int jsStringGetLength(JSValueConst value);
int jsStringGetc(JSValueConst value, int *pidx);
JSValue jsSubtractStringValue(JSContext *context, JSValueConst value, int start, int end);
#endif /* CONFIG_TEMPORAL_INTL */

/* C module definition */

typedef int JSModuleInitFunc(JSContext *context, JSModuleDef *m);

/* can only be called before the module is instantiated */
/* can only be called after the module is instantiated */
/* associate a JSValue to a C module */
                        
/* locale specific callbacks to override the default functions */
typedef struct JSLocaleCallbacks {
    JSValue (*number_toLocaleString)(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues);
    JSValue (*date_toLocaleString)(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues, int part);
    JSValue (*string_localeCompare)(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues);
    JSValue (*bigint_toLocaleString)(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues);
    int (*getStringLocaleLang)(JSContext *context, int argumentCount, JSValueConst *argumentValues);
} JSLocaleCallbacks;


/* debug value output */

typedef struct {
    JS_BOOL showHidden : 8; /* only show enumerable properties */
    JS_BOOL rawDump : 8; /* avoid doing autoinit and avoid any malloc() call (for internal use) */
    uint32_t max_depth; /* recurse up to this depth, 0 = no limit */
    uint32_t maximumStringLength; /* print no more than this length for
                                   strings, 0 = no limit */
    uint32_t maximumItemCount; /*  print no more than this count for
                                 arrays or objects, 0 = no limit */
} JSPrintValueOptions;

typedef void JSPrintValueWrite(void *opaque, const char *buffer, size_t length);

void JS_PrintValueSetDefaultOptions(JSPrintValueOptions *options);

#undef jsUnlikely
#undef jsForceInline

#ifdef __cplusplus
} /* extern "C" { */
#endif

#endif /* QUICKJS_H */
