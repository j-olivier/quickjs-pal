/*
 * QuickJS Javascript Engine
 *
 * macros, types and structures
 *
 * Internal header of the engine implementation: include "src/internal.h"
 * instead of this file (see quickjs.c for the license).
 */

#ifndef JS_HOST_BUILD /* the host code (libc, tools) keeps the C library names */
// PAL redirections
#define fprintf(pal, ...) jspal_printf(pal, __VA_ARGS__)
#define fputc(c, pal) jspal_printf(pal, "%c", c)
#define printf(...) jspal_printf(rt->pal, __VA_ARGS__)


/* Only js_def_malloc & co below use the OS allocator; other names are blocked. */
#define malloc(s) malloc_is_forbidden(s)
#define free(p) free_is_forbidden(p)
#define realloc(p,s) realloc_is_forbidden(p,s)
#endif

#ifndef JS_VM_MAX_HANDLERS
#define JS_VM_MAX_HANDLERS 64 /* active exception handlers of one register frame */
#endif
#define OPTIMIZE         1
#define SHORT_OPCODES    1
#if defined(__EMSCRIPTEN__)
#define DIRECT_DISPATCH  0
#else
#define DIRECT_DISPATCH  1
#endif

#if defined(__APPLE__)
#define MALLOC_OVERHEAD  0
#else
#define MALLOC_OVERHEAD  8
#endif

#if !defined(_WIN32)
/* define it if printf uses the RNDN rounding mode instead of RNDNA */
#define CONFIG_PRINTF_RNDN
#endif

/* define to include Atomics.* operations which depend on the OS
   threads */
#if !defined(__EMSCRIPTEN__)
#define CONFIG_ATOMICS
#endif

#if !defined(__EMSCRIPTEN__)
/* enable stack limitation */
#define CONFIG_STACK_CHECK
#endif


/* dump object free */
//#define DUMP_FREE
//#define DUMP_CLOSURE
/* dump the bytecode of the compiled functions: combination of bits
   1: dump pass 3 final byte code
   2: dump pass 2 code
   4: dump pass 1 code
   8: dump stdlib functions
  16: dump bytecode in hex
  32: dump line number table
  64: dump compute_stack_size
 */
//#define DUMP_BYTECODE  (1)
/* dump the occurence of the automatic GC */
//#define DUMP_GC
/* dump objects freed by the garbage collector */
//#define DUMP_GC_FREE
/* dump objects leaking when freeing the runtime */
//#define DUMP_LEAKS  1
/* dump memory usage before running the garbage collector */
//#define DUMP_MEM
//#define DUMP_OBJECTS    /* dump objects in JS_FreeContext */
//#define DUMP_ATOMS      /* dump atoms in JS_FreeContext */
//#define DUMP_SHAPES     /* dump shapes in JS_FreeContext */
//#define DUMP_MODULE_RESOLVE
//#define DUMP_MODULE_EXEC
//#define DUMP_PROMISE
//#define DUMP_READ_OBJECT
//#define DUMP_ROPE_REBALANCE
/* add asm labels to each opcode so that it is easier to see the generated code */
//#define OPCODE_ASM_LABEL

/* test the GC by forcing it before each object allocation */
//#define FORCE_GC_AT_MALLOC

enum {
    /* classid tag        */    /* union usage   | properties */
    JS_CLASS_OBJECT = 1,        /* must be first */
    JS_CLASS_ARRAY,             /* u.array       | length */
    JS_CLASS_ERROR,
    JS_CLASS_NUMBER,            /* u.object_data */
    JS_CLASS_STRING,            /* u.object_data */
    JS_CLASS_BOOLEAN,           /* u.object_data */
    JS_CLASS_SYMBOL,            /* u.object_data */
    JS_CLASS_ARGUMENTS,         /* u.array       | length */
    JS_CLASS_MAPPED_ARGUMENTS,  /* u.array       | length */
    JS_CLASS_DATE,              /* u.object_data */
    JS_CLASS_MODULE_NS,
    JS_CLASS_C_FUNCTION,        /* u.cfunc */
    JS_CLASS_BYTECODE_FUNCTION, /* u.func */
    JS_CLASS_BOUND_FUNCTION,    /* u.bound_function */
    JS_CLASS_C_FUNCTION_DATA,   /* u.c_function_data_record */
    JS_CLASS_GENERATOR_FUNCTION, /* u.func */
    JS_CLASS_FOR_IN_ITERATOR,   /* u.for_in_iterator */
    JS_CLASS_REGEXP,            /* u.regexp */
    JS_CLASS_ARRAY_BUFFER,      /* u.array_buffer */
    JS_CLASS_SHARED_ARRAY_BUFFER, /* u.array_buffer */
    JS_CLASS_UINT8C_ARRAY,      /* u.array (typed_array) */
    JS_CLASS_INT8_ARRAY,        /* u.array (typed_array) */
    JS_CLASS_UINT8_ARRAY,       /* u.array (typed_array) */
    JS_CLASS_INT16_ARRAY,       /* u.array (typed_array) */
    JS_CLASS_UINT16_ARRAY,      /* u.array (typed_array) */
    JS_CLASS_INT32_ARRAY,       /* u.array (typed_array) */
    JS_CLASS_UINT32_ARRAY,      /* u.array (typed_array) */
    JS_CLASS_BIG_INT64_ARRAY,   /* u.array (typed_array) */
    JS_CLASS_BIG_UINT64_ARRAY,  /* u.array (typed_array) */
    JS_CLASS_FLOAT16_ARRAY,     /* u.array (typed_array) */
    JS_CLASS_FLOAT32_ARRAY,     /* u.array (typed_array) */
    JS_CLASS_FLOAT64_ARRAY,     /* u.array (typed_array) */
    JS_CLASS_DATAVIEW,          /* u.typed_array */
    JS_CLASS_BIG_INT,           /* u.object_data */
    JS_CLASS_MAP,               /* u.map_state */
    JS_CLASS_SET,               /* u.map_state */
    JS_CLASS_WEAKMAP,           /* u.map_state */
    JS_CLASS_WEAKSET,           /* u.map_state */
    JS_CLASS_ITERATOR,          /* u.map_iterator_data */
    JS_CLASS_ITERATOR_CONCAT,   /* u.iterator_concat_data */
    JS_CLASS_ITERATOR_HELPER,   /* u.iterator_helper_data */
    JS_CLASS_ITERATOR_WRAP,     /* u.iterator_wrap_data */
    JS_CLASS_ITERATOR_ZIP,      /* u.iterator_zip_data */
    JS_CLASS_ARRAY_FROM_ASYNC,  /* u.array_from_async_data */
    JS_CLASS_MAP_ITERATOR,      /* u.map_iterator_data */
    JS_CLASS_SET_ITERATOR,      /* u.map_iterator_data */
    JS_CLASS_ARRAY_ITERATOR,    /* u.array_iterator_data */
    JS_CLASS_STRING_ITERATOR,   /* u.array_iterator_data */
    JS_CLASS_REGEXP_STRING_ITERATOR,   /* u.regexp_string_iterator_data */
    JS_CLASS_GENERATOR,         /* u.generator_data */
    JS_CLASS_DISPOSABLE_STACK,
    JS_CLASS_GLOBAL_OBJECT,     /* u.global_object */
    JS_CLASS_RAWJSON,
    JS_CLASS_PROXY,             /* u.proxy_data */
    JS_CLASS_PROMISE,           /* u.promise_data */
    JS_CLASS_PROMISE_RESOLVE_FUNCTION,  /* u.promise_function_data */
    JS_CLASS_PROMISE_REJECT_FUNCTION,   /* u.promise_function_data */
    JS_CLASS_ASYNC_FUNCTION,            /* u.func */
    JS_CLASS_ASYNC_FUNCTION_RESOLVE,    /* u.async_function_data */
    JS_CLASS_ASYNC_FUNCTION_REJECT,     /* u.async_function_data */
    JS_CLASS_ASYNC_FROM_SYNC_ITERATOR,  /* u.async_from_sync_iterator_data */
    JS_CLASS_ASYNC_GENERATOR_FUNCTION,  /* u.func */
    JS_CLASS_ASYNC_GENERATOR,   /* u.async_generator_data */
    JS_CLASS_ASYNC_DISPOSABLE_STACK,
    JS_CLASS_WEAK_REF,
    JS_CLASS_FINALIZATION_REGISTRY,
    
    JS_CLASS_INIT_COUNT, /* last entry for predefined classes */
};

/* C++ has no tentative definitions: a forward declared const object must be
   declared extern there (and defined extern too to match) */
#ifdef __cplusplus
#define JS_FWD_STATIC_CONST extern const
#else
#define JS_FWD_STATIC_CONST static const
#endif

/* number of typed array types */
#define JS_TYPED_ARRAY_COUNT  (JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY + 1)
#define typed_array_size_log2(classid)  (typed_array_size_log2[(classid)- JS_CLASS_UINT8C_ARRAY])

typedef enum JSErrorEnum {
    JS_EVAL_ERROR,
    JS_RANGE_ERROR,
    JS_REFERENCE_ERROR,
    JS_SYNTAX_ERROR,
    JS_TYPE_ERROR,
    JS_URI_ERROR,
    JS_INTERNAL_ERROR,
    JS_AGGREGATE_ERROR,
    JS_SUPPRESSED_ERROR,

    JS_NATIVE_ERROR_COUNT, /* number of different NativeError objects */
} JSErrorEnum;

/* the variable and scope indexes must fit on 16 bits. The (-1) and
   ARG_SCOPE_END values are reserved. */
#define JS_MAX_LOCAL_VARS 65534
#define JS_STACK_SIZE_MAX 65534
#define JS_MAX_SCOPES     65533
#define JS_STRING_LEN_MAX ((1 << 30) - 1)

/* strings <= this length are not concatenated using ropes. if too
   small, the rope memory overhead becomes high. */
#define JS_STRING_ROPE_SHORT_LEN  512
/* specific threshold for initial rope use */
#define JS_STRING_ROPE_SHORT2_LEN 8192
/* rope depth at which we rebalance */
#define JS_STRING_ROPE_MAX_DEPTH 60

#define __exception __attribute__((warn_unused_result))

typedef struct JSShape JSShape;
typedef struct JSString JSString;
typedef struct JSString JSAtomStruct;
typedef struct JSObject JSObject;

#define JS_VALUE_GET_OBJ(v) ((JSObject *)(v).as_ptr())
#define JS_VALUE_GET_STRING(v) ((JSString *)(v).as_ptr())
#define JS_VALUE_GET_STRING_ROPE(v) ((JSStringRope *)(v).as_ptr())

enum class JSGCPhaseEnum {
    JS_GC_PHASE_NONE,
    JS_GC_PHASE_DECREF,
    JS_GC_PHASE_REMOVE_CYCLES,
};

#ifdef __cplusplus
enum OPCodeEnum : int;
#endif
typedef enum OPCodeEnum OPCodeEnum;

/* JS malloc */

#define JS_MALLOC_ALIGN 8
#define JS_MALLOC_ARENA_SIZE 4096
#define JS_MALLOC_BLOCK_SIZE_COUNT 31
#define JS_MALLOC_MIN_SMALL_SIZE 16
#define JS_MALLOC_MAX_SMALL_SIZE 512
#if defined(__SANITIZE_ADDRESS__)
/* use the host malloc() for all allocations */
#define JS_MALLOC_LARGE_BLOCKS_ONLY 1
#else
#define JS_MALLOC_LARGE_BLOCKS_ONLY 0
#endif

/* allow iteration among the allocated blocks. Currently not used. May
   be used to suppress the memory overhead of JSGCObjectHeader */
//#define JS_MALLOC_USE_ITER

#define FREE_NIL 0xffff

/* 8 byte header */
/* Notes: 
   - the header is necessary at least to recover a pointer to
     JSMallocArena because we don't want to enforce a page
     alignment on the system malloc().
   - could store the block offset instead of (block_idx,
   block_size_idx), but it would require a division to recover the block
   index.
*/
typedef struct JSMallocBlockHeader {
    union {
        uint16_t block_idx; /* FREE_NIL if large block */
        uint16_t free_next; /* FREE_NIL if none */
    } u;
    uint8_t block_size_idx;
    uint8_t gc_obj_type : 7;
    uint8_t mark : 1;
    int ref_count;
    __attribute__((aligned(JS_MALLOC_ALIGN))) uint8_t user_data[];
} JSMallocBlockHeader;

typedef struct JSMallocLargeBlockHeader {
#ifdef JS_MALLOC_USE_ITER    
    struct list_head link;
#endif
    JSMallocBlockHeader header;
} JSMallocLargeBlockHeader;

typedef struct {
    struct list_head free_link;
    struct list_head link;
    uint8_t block_size_idx;
    uint16_t n_used_blocks; /* number of allocated blocks */
    uint16_t n_blocks; /* total number of blocks */
    uint16_t first_free_block; /* FREE_NIL if none */
#ifdef JS_MALLOC_USE_ITER    
    /* bit set to 1 for allocated block */
    uint32_t bitmap[((JS_MALLOC_ARENA_SIZE / JS_MALLOC_MIN_SMALL_SIZE) + 31) / 32]; 
#endif
    /* n_blocks memory blocks of identical size */
    __attribute__((aligned(JS_MALLOC_ALIGN))) uint8_t blocks[];
} JSMallocArena;

typedef struct {
    struct list_head arena_list[JS_MALLOC_BLOCK_SIZE_COUNT]; /* list of JSMallocArena.link (all arenas) */
    struct list_head free_arena_list[JS_MALLOC_BLOCK_SIZE_COUNT]; /* list of JSMallocArena.free_link (arenas where n_used_blocks < n_blocks) */
#ifdef JS_MALLOC_USE_ITER
    struct list_head large_block_list; /* list of JSMallocLargeBlockHeader.link */
#endif
    __attribute__((aligned(JS_MALLOC_ALIGN))) uint8_t zero_size_block[sizeof(JSMallocBlockHeader)];

    /* callbacks to the host malloc */
    JSMallocFunctions mf;
    JSMallocState malloc_state;
} JSMallocContext;

/* end JS Malloc */


struct JSProperty;
struct JSMapIteratorData;
struct JSDisposableStack;
struct JSAsyncGeneratorData;
struct JSPromiseFunctionDataResolved;

struct JSRuntime {
    /* memory (the allocator checks the size, see JS_MALLOC_MAX_SIZE) */
    void *Malloc(size_t size);
    void *Mallocz(size_t size);
    void *Realloc(void *ptr, size_t size);
    void Free(void *ptr);
    size_t UsableSize(const void *ptr);
    void ThrowFatalError(int32_t code, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

    /* runtime */
    JSString * AllocString(int max_len, int is_wide_char);
    void * CallStackAlloc(size_t size);
    BOOL CheckStackOverflow(size_t alloca_size);
    void RecordFatalError(int32_t code, const char *fmt, va_list ap);
    void FreeString(JSString *str);
    void FreeShape(JSShape *sh);
    void FreeShape0(JSShape *sh);
    void FreeShapeNull(JSShape *sh);
    void FreeModuleDef(JSModuleDef *m);
    void MarkModuleDef(JSModuleDef *m, JS_MarkFunc *mark_func);
    JSAtom GetAtomIndex(JSAtomStruct *p);
    __maybe_unused void MallocDumpArenas();
    void ShapeHashLink(JSShape *sh);
    void ShapeHashUnlink(JSShape *sh);
    void TriggerGC(size_t size);
    void AtomicsFreeWaiters();
    void AutoinitFree(JSProperty *pr);
    void AutoinitMark(JSProperty *pr, JS_MarkFunc *mark_func);
    void FreeMapIteratorInternal(JSMapIteratorData *it);
    void WeakrefFree(JSValue val);
    void DisposableStackClear(struct JSDisposableStack *ds);
    void AsyncGeneratorFree(JSAsyncGeneratorData *s);
    void PromiseResolveFunctionFreeResolved(JSPromiseFunctionDataResolved *sr);

    /* runtime */
    void SetRuntimeInfo(const char *s);
    void SetMemoryLimit(size_t limit);
    void SetGCThreshold(size_t gc_threshold);
    void SetMaxStackSize(size_t stack_size);
    void UpdateStackTop();
    void SetRuntimeStack(void *buf, size_t size);
    void FreeRuntime();
    void * GetRuntimeOpaque();
    void SetRuntimeOpaque(void *opaque);
    JSPal * GetRuntimePal();
    void MarkValue(JSValueConst val, JS_MarkFunc *mark_func);
    void RunGC();
    BOOL IsLiveObject(JSValueConst obj);
    JSContext * NewContext();
    JSContext * NewContextRaw();
    void ComputeMemoryUsage(JSMemoryUsage *s);
    void FreeAtom(JSAtom v);
    int NewClass(JSClassID class_id, const JSClassDef *class_def);
    BOOL IsRegisteredClass(JSClassID class_id);
    JS_BOOL HasFatalError();
    int32_t GetFatalErrorCode();
    const char * GetFatalErrorMessage();
    void FreeValue(JSValue v);
    JSValue DupValue(JSValueConst v);
    void SetSharedArrayBufferFunctions(const JSSharedArrayBufferFunctions *sf);
    void AtomicsSetAsyncWaker(JS_AtomicsAsyncWaker *cb, void *opaque);
    void SetHostPromiseRejectionTracker(JSHostPromiseRejectionTracker *cb, void *opaque);
    void SetInterruptHandler(JSInterruptHandler *cb, void *opaque);
    void SetCanBlock(BOOL can_block);
    void SetStripInfo(int flags);
    int GetStripInfo();
    void SetModuleLoaderFunc(JSModuleNormalizeFunc *module_normalize, JSModuleLoaderFunc *module_loader, void *opaque);
    void SetModuleLoaderFunc2(JSModuleNormalizeFunc *module_normalize, JSModuleLoaderFunc2 *module_loader, JSModuleCheckSupportedImportAttributes *module_check_attrs, void *opaque);
    BOOL IsJobPending();
    int ExecutePendingJob(JSContext **pctx);
    void PrintValue(JSPrintValueWrite *write_func, void *write_opaque, JSValueConst val, const JSPrintValueOptions *options);
    const char * AtomGetStr(char *buf, int buf_size, JSAtom atom);
    JSAtom DupAtom(JSAtom v);
    __maybe_unused void DumpValue(const char *str, JSValueConst val);
    void FreeAtomStruct(JSAtomStruct *p);
    int InitAtoms();
    void MarkContext(JSContext *ctx, JS_MarkFunc *mark_func);
    int NewClass1(JSClassID class_id, const JSClassDef *class_def, JSAtom name);
    int ResizeAtomHash(int new_hash_size);
    void RunGCInternal(BOOL remove_weak_objects);
    void PrintValueInternal(JSContext *ctx, JSPrintValueWrite *write_func, void *write_opaque, JSValueConst val, const JSPrintValueOptions *options);
    __maybe_unused void DumpAtoms();
    __maybe_unused void DumpGCObject(JSGCObjectHeader *p);
    __maybe_unused void DumpObject(JSObject *p);
    __maybe_unused void DumpObjectHeader();
    __maybe_unused void DumpShape(int i, JSShape *sh);
    __maybe_unused void DumpShapes();
    __maybe_unused void DumpString(const JSString *p);

    JSMallocContext malloc_ctx;
    JSPal* pal; /* opaque data for jspal OS primitives */
    const char *rt_info;

    int atom_hash_size; /* power of two */
    int atom_count;
    int atom_size;
    int atom_count_resize; /* resize hash table at this count */
    uint32_t *atom_hash;
    JSAtomStruct **atom_array;
    int atom_free_index; /* 0 = none */

    int class_count;    /* size of class_array */
    JSClass *class_array;

    struct list_head context_list; /* list of JSContext.link */
    /* list of JSGCObjectHeader.link. List of allocated GC objects (used
       by the garbage collector) */
    struct list_head gc_obj_list;
    /* list of JSGCObjectHeader.link. Used during JS_FreeValueRT() */
    struct list_head gc_zero_ref_count_list;
    struct list_head tmp_obj_list; /* used during GC */
    JSGCPhaseEnum gc_phase : 8;
    size_t malloc_gc_threshold;
    struct list_head weakref_list; /* list of JSWeakRefHeader.link */
#ifdef DUMP_LEAKS
    struct list_head string_list; /* list of JSString.link */
#endif
    /* stack limitation */
    uintptr_t stack_size; /* in bytes, 0 if no limit */
    uintptr_t stack_top;
    uintptr_t stack_limit; /* lower stack limit */

    /* fixed-size buffer for JS call frames (args, locals, operand
       stack). Set with JS_SetRuntimeStack(), or allocated with a
       default size if not set. */
    uint8_t *call_stack_buf;
    uint8_t *call_stack_buf_end;
    uint8_t *call_stack_top;
    BOOL call_stack_buf_owned;

    JSValue current_exception;
    /* true if the current exception cannot be catched */
    BOOL current_exception_is_uncatchable : 8;
    /* true if inside an out of memory error, to avoid recursing */
    BOOL in_out_of_memory : 8;

    /* set by JS_ThrowFatalError(); kept after JS_GetException() so the host can read it. */
    BOOL fatal_error : 8;
    int32_t fatal_error_code;
    char fatal_error_msg[256]; /* fixed size: may be set when memory is low */

    struct JSStackFrame *current_stack_frame;
    int vm_opt; /* 1: optimize the register code, 2: run it unoptimized */
    int reg_dump_ir; /* nonzero: print the final register IR of each converted function */

    JSInterruptHandler *interrupt_handler;
    void *interrupt_opaque;

    JSHostPromiseRejectionTracker *host_promise_rejection_tracker;
    void *host_promise_rejection_tracker_opaque;

    struct list_head job_list; /* list of JSJobEntry.link */

    JSModuleNormalizeFunc *module_normalize_func;
    BOOL module_loader_has_attr;
    union {
        JSModuleLoaderFunc *module_loader_func;
        JSModuleLoaderFunc2 *module_loader_func2;
    } u;
    JSModuleCheckSupportedImportAttributes *module_check_attrs;
    void *module_loader_opaque;
    /* timestamp for internal use in module evaluation */
    int64_t module_async_evaluation_next_timestamp;

    BOOL can_block : 8; /* TRUE if Atomics.wait can block */
    /* used to allocate, free and clone SharedArrayBuffers */
    JSSharedArrayBufferFunctions sab_funcs;
    /* see JS_SetStripInfo() */
    uint8_t strip_flags;
    
    /* Shape hash table */
    int shape_hash_bits;
    int shape_hash_size;
    int shape_hash_count; /* number of hashed shapes */
    JSShape **shape_hash;
    void *user_opaque;
};

struct JSClass {
    uint32_t class_id; /* 0 means free entry */
    JSAtom class_name;
    JSClassFinalizer *finalizer;
    JSClassGCMark *gc_mark;
    JSClassCall *call;
    /* pointers for exotic behavior, can be NULL if none are present */
    const JSClassExoticMethods *exotic;
};

#define JS_MODE_STRICT (1 << 0)
#define JS_MODE_ASYNC  (1 << 2) /* async function */
#define JS_MODE_BACKTRACE_BARRIER (1 << 3) /* stop backtrace before this frame */
#define JS_MODE_TYPES (1 << 4) /* "use types": typed i32/f64 declarations */

/* static types of variables and return values (JS_MODE_TYPES) */
enum class JSStaticType : uint8_t {
    JS_TYPE_NONE = 0, /* untyped */
    JS_TYPE_I32 = 1,  /* int32, always stored with the int tag */
    JS_TYPE_F64 = 2,  /* any JS number (int32 or float64) */
    JS_TYPE_INT = 3,  /* analysis only: an integer valued number whose int32 range is checked when it is stored */
    JS_TYPE_F64ARR = 4, /* a Float64Array */
    JS_TYPE_I32ARR = 5, /* an Int32Array */
    JS_TYPE_BOOL = 6,   /* a boolean, checked at run time only */
    JS_TYPE_STRING = 7, /* a string, checked at run time only */
    JS_TYPE_OBJECT = 8, /* a non null object, checked at run time only */
};

typedef struct JSStackFrame {
    struct JSStackFrame *prev_frame; /* NULL if first stack frame */
    JSValue cur_func; /* current function, JS_UNDEFINED if the frame is detached */
    JSValue *arg_buf; /* arguments */
    JSValue *var_buf; /* variables */
    struct JSVarRef **var_refs; /* references to arguments or local variables */ 
    const uint8_t *cur_pc; /* only used in bytecode functions : PC of the
                        instruction after the call */
    int arg_count;
    int js_mode; /* not supported for C functions */
    /* only used in generators. Current stack pointer value. NULL if
       the function is running. */
    JSValue *cur_sp;
} JSStackFrame;

typedef enum {
    JS_GC_OBJ_TYPE_JS_OBJECT,
    JS_GC_OBJ_TYPE_FUNCTION_BYTECODE,
    JS_GC_OBJ_TYPE_SHAPE,
    JS_GC_OBJ_TYPE_VAR_REF,
    JS_GC_OBJ_TYPE_ASYNC_FUNCTION,
    JS_GC_OBJ_TYPE_JS_CONTEXT,
    JS_GC_OBJ_TYPE_MODULE,
} JSGCObjectTypeEnum;

/* header for GC objects. GC objects are C data structures with a
   reference count that can reference other GC objects. JS Objects are
   a particular type of GC object. */
struct JSGCObjectHeader {
    struct list_head link;
};

enum class JSWeakRefHeaderTypeEnum {
    JS_WEAKREF_TYPE_MAP,
    JS_WEAKREF_TYPE_WEAKREF,
    JS_WEAKREF_TYPE_FINREC,
};

typedef struct {
    struct list_head link;
    JSWeakRefHeaderTypeEnum weakref_type;
} JSWeakRefHeader;

typedef struct JSVarRef {
    JSGCObjectHeader header; /* must come first */
    uint8_t is_detached;
    uint8_t is_lexical; /* only used with global variables */
    uint8_t is_const; /* only used with global variables */
    JSValue *pvalue; /* pointer to the value, either on the stack or
                        to 'value' */
    union {
        JSValue value; /* used when is_detached = TRUE */
        struct {
            uint16_t var_ref_idx; /* index in JSStackFrame.var_refs[] */
            JSStackFrame *stack_frame;
        }; /* used when is_detached = FALSE */
    };
} JSVarRef;

/* bigint */

#if JS_LIMB_BITS == 32

typedef int32_t js_slimb_t;
typedef uint32_t js_limb_t;
typedef int64_t js_sdlimb_t;
typedef uint64_t js_dlimb_t;

#define JS_LIMB_DIGITS 9

#else

typedef __int128 int128_t;
typedef unsigned __int128 uint128_t;
typedef int64_t js_slimb_t;
typedef uint64_t js_limb_t;
typedef int128_t js_sdlimb_t;
typedef uint128_t js_dlimb_t;

#define JS_LIMB_DIGITS 19

#endif

typedef struct JSBigInt {
    uint32_t len; /* number of limbs, >= 1 */
    js_limb_t tab[]; /* two's complement representation, always
                        normalized so that 'len' is the minimum
                        possible length >= 1 */
} JSBigInt;

/* this bigint structure can hold a 64 bit integer */
typedef struct {
    js_limb_t big_int_buf[sizeof(JSBigInt) / sizeof(js_limb_t)]; /* for JSBigInt */
    /* must come just after */
    js_limb_t tab[(64 + JS_LIMB_BITS - 1) / JS_LIMB_BITS];
} JSBigIntBuf;
    
enum class JSAutoInitIDEnum {
    JS_AUTOINIT_ID_PROTOTYPE,
    JS_AUTOINIT_ID_MODULE_NS,
    JS_AUTOINIT_ID_PROP,
};

/* must be large enough to have a negligible runtime cost and small
   enough to call the interrupt callback often. */
#define JS_INTERRUPT_COUNTER_INIT 10000

#include "builtins/intl/intl.h"

struct JSFunctionBytecode;
struct JSContext {
    /* memory: the functions below throw an out of memory exception when
       they fail */
    void *Malloc(size_t size);
    void *Mallocz(size_t size);
    void *Realloc(void *ptr, size_t size);
    /* store the extra allocated number of elements in *pslack */
    void *Realloc2(void *ptr, size_t size, size_t *pslack);
    void Free(void *ptr);
    size_t UsableSize(const void *ptr);
    void *MallocArray(size_t nmemb, size_t elem_size);
    void *MalloczArray(size_t nmemb, size_t elem_size);
    void *ReallocArray(void *ptr, size_t nmemb, size_t elem_size, size_t *pslack);
    char *Strdup(CString str);

    /* exceptions */
    JSValue ThrowTypeErrorDetachedArrayBuffer();
    JSValue ThrowTypeErrorImmutableArrayBuffer();
    JSValue ThrowTypeErrorArrayBufferOOB();
    JSValue ThrowTypeErrorRevokedProxy();
    JSValue Throw(JSValue obj);
    JSValue GetException();
    JS_BOOL HasException();
    JSValue NewError();
    JSValue ThrowError2(JSErrorEnum error_num, const char *fmt, va_list ap, BOOL add_backtrace);
    JSValue ThrowError(JSErrorEnum error_num, const char *fmt, va_list ap);
    JSValue __attribute__((format(printf, 2, 3))) ThrowSyntaxError(const char *fmt, ...);
    JSValue __attribute__((format(printf, 2, 3))) ThrowTypeError(const char *fmt, ...);
    int __attribute__((format(printf, 3, 4))) ThrowTypeErrorOrFalse(int flags, const char *fmt, ...);
    int ThrowTypeErrorReadOnly(int flags, JSAtom atom);
    JSValue __attribute__((format(printf, 2, 3))) ThrowReferenceError(const char *fmt, ...);
    JSValue __attribute__((format(printf, 2, 3))) ThrowRangeError(const char *fmt, ...);
    JSValue __attribute__((format(printf, 2, 3))) ThrowInternalError(const char *fmt, ...);
    JSValue ThrowOutOfMemory();
    JSValue ThrowStackOverflow();
    JSValue ThrowTypeErrorNotAnObject();
    JSValue ThrowTypeErrorNotAConstructor(JSValueConst func_obj);
    JSValue ThrowTypeErrorNotASymbol();
    JSValue ThrowReferenceErrorNotDefined(JSAtom name);
    JSValue ThrowReferenceErrorUninitialized(JSAtom name);
    JSValue ThrowReferenceErrorUninitialized2(JSFunctionBytecode *b, int idx, BOOL is_ref);
    JSValue ThrowTypeErrorInvalidClass(int class_id);
    void ThrowInterrupted();
    JSValue ThrowFatalError(int32_t code, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
    JSValue ThrowTypeErrorPrivateNotFound(JSAtom atom);
    JSValue ThrowSyntaxErrorVarRedeclaration(JSAtom prop);
    BOOL IsError(JSValueConst val);
    void SetUncatchableException(BOOL flag);
    /* values */
    JSValue NewBool(JS_BOOL val);
    JSValue NewInt32(int32_t val);
    JSValue NewCatchOffset(int32_t val);
    JSValue NewInt64(int64_t val);
    JSValue NewUint32(uint32_t val);
    JSValue NewBigInt64(int64_t v);
    JSValue NewBigUint64(uint64_t v);
    JSValue NewFloat64(double d);
    JSValue NewBigInt128(uint64_t low, uint64_t high);
    JSValue NewStringLen(const char *buf, size_t buf_len);
    JSValue NewString(CString str);
    JSValue NewAtomString(CString str);
    JSValue NewSymbol(CString description, BOOL is_global);
    JSValue NewObjectProtoClass(JSValueConst proto_val, JSClassID class_id);
    JSValue NewObjectClass(int class_id);
    JSValue NewObjectProto(JSValueConst proto);
    JSValue NewObject();
    JSValue NewArray();
    JSValue NewDate(double epoch_ms);
    JS_BOOL IsBigInt(JSValueConst v);
    void FreeValue(JSValue v);
    JSValue DupValue(JSValueConst v);
    BOOL StrictEq(JSValueConst op1, JSValueConst op2);
    BOOL SameValue(JSValueConst op1, JSValueConst op2);
    BOOL SameValueZero(JSValueConst op1, JSValueConst op2);
    int IsArray(JSValueConst val);
    int IsInstanceOf(JSValueConst val, JSValueConst obj);
    int OrdinaryIsInstanceOf(JSValueConst val, JSValueConst obj);
    JSValue ToObject(JSValueConst val);
    JSValue ToPrimitive(JSValueConst val, int hint);
    int ToBool(JSValueConst val);
    int ToInt32(int32_t *pres, JSValueConst val);
    int ToUint32(uint32_t *pres, JSValueConst val);
    int ToInt32Sat(int *pres, JSValueConst val);
    int ToInt64(int64_t *pres, JSValueConst val);
    int ToIndex(uint64_t *plen, JSValueConst val);
    int ToFloat64(double *pres, JSValueConst val);
    int ToBigInt64(int64_t *pres, JSValueConst val);
    int ToInt64Ext(int64_t *pres, JSValueConst val);
    int ToBigInt128(uint64_t *plow, uint64_t *phigh, JSValueConst val);
    int ToBigInt128Sat(uint64_t *plow, uint64_t *phigh, JSValueConst val);
    JSValue ToString(JSValueConst val);
    JSValue ToPropertyKey(JSValueConst val);
    const char * ToCStringLen2(size_t *plen, JSValueConst val1, BOOL cesu8);
    const char * ToCStringLen(size_t *plen, JSValueConst val1);
    const char * ToCString(JSValueConst val1);
    const char * ToCStringNZ(JSValueConst val1);
    void FreeCString(const char *ptr);
    int ToUTF32String(uint32_t **pbuf, JSValueConst val1);
    JSValue GetPropertyInternal(JSValueConst obj, JSAtom prop, JSValueConst this_obj, BOOL throw_ref_error);
    JSValue GetProperty(JSValueConst this_obj, JSAtom prop);
    JSValue GetPropertyStr(JSValueConst this_obj, CString prop);
    JSValue GetPropertyUint32(JSValueConst this_obj, uint32_t idx);
    int SetPropertyInternal(JSValueConst obj, JSAtom prop, JSValue val, JSValueConst this_obj, int flags);
    int SetProperty(JSValueConst this_obj, JSAtom prop, JSValue val);
    int SetPropertyUint32(JSValueConst this_obj, uint32_t idx, JSValue val);
    int SetPropertyInt64(JSValueConst this_obj, int64_t idx, JSValue val);
    int SetPropertyStr(JSValueConst this_obj, CString prop, JSValue val);
    int HasProperty(JSValueConst obj, JSAtom prop);
    int IsExtensible(JSValueConst obj);
    int PreventExtensions(JSValueConst obj);
    int DeleteProperty(JSValueConst obj, JSAtom prop, int flags);
    int SetPrototype(JSValueConst obj, JSValueConst proto_val);
    JSValue GetPrototype(JSValueConst obj);
    int GetOwnPropertyNames(JSPropertyEnum **ptab, uint32_t *plen, JSValueConst obj, int flags);
    void FreePropertyEnum(JSPropertyEnum *tab, uint32_t len);
    int GetOwnProperty(JSPropertyDescriptor *desc, JSValueConst obj, JSAtom prop);
    int DefineProperty(JSValueConst this_obj, JSAtom prop, JSValueConst val, JSValueConst getter, JSValueConst setter, int flags);
    int DefinePropertyValue(JSValueConst this_obj, JSAtom prop, JSValue val, int flags);
    int DefinePropertyValueUint32(JSValueConst this_obj, uint32_t idx, JSValue val, int flags);
    int DefinePropertyValueStr(JSValueConst this_obj, CString prop, JSValue val, int flags);
    int DefinePropertyGetSet(JSValueConst this_obj, JSAtom prop, JSValue getter, JSValue setter, int flags);
    JSValue Call(JSValueConst func_obj, JSValueConst this_obj, int argc, JSValueConst *argv);
    JSValue Invoke(JSValueConst this_val, JSAtom atom, int argc, JSValueConst *argv);
    JSValue CallConstructor(JSValueConst func_obj, int argc, JSValueConst *argv);
    JSValue CallConstructor2(JSValueConst func_obj, JSValueConst new_target, int argc, JSValueConst *argv);
    /* values */
    JSAtom NewAtomLen(const char *str, size_t len);
    JSAtom NewAtom(CString str);
    JSAtom NewAtomUInt32(uint32_t n);
    JSAtom DupAtom(JSAtom v);
    void FreeAtom(JSAtom v);
    JSValue AtomToValue(JSAtom atom);
    JSValue AtomToString(JSAtom atom);
    const char * AtomToCStringLen(size_t *plen, JSAtom atom);
    const char * AtomToCString(JSAtom atom);
    JSAtom ValueToAtom(JSValueConst val);
    JSValue GetImportMeta(JSModuleDef *m);
    JSAtom GetModuleName(JSModuleDef *m);
    JSValue GetModuleNamespace(JSModuleDef *m);
    int ResolveModule(JSValueConst obj);
    JSAtom GetScriptOrModuleName(int n_stack_levels);
    JSValue LoadModule(const char *basename, const char *filename);
    JSModuleDef * NewCModule(CString name_str, JSModuleInitFunc *func);
    int AddModuleExport(JSModuleDef *m, CString name_str);
    int AddModuleExportList(JSModuleDef *m, const JSCFunctionListEntry *tab, int len);
    int SetModuleExport(JSModuleDef *m, CString export_name, JSValue val);
    int SetModuleExportList(JSModuleDef *m, const JSCFunctionListEntry *tab, int len);
    int SetModulePrivateValue(JSModuleDef *m, JSValue val);
    JSValue GetModulePrivateValue(JSModuleDef *m);
    JSValue EvalFunction(JSValue fun_obj);
    /* values */
    int AddIntrinsicBaseObjects();
    int AddIntrinsicDate();
    int AddIntrinsicEval();
    int AddIntrinsicStringNormalize();
    void AddIntrinsicRegExpCompiler();
    int AddIntrinsicRegExp();
    int AddIntrinsicJSON();
    int AddIntrinsicProxy();
    int AddIntrinsicMapSet();
    int AddIntrinsicTypedArrays();
    int AddIntrinsicPromise();
    int AddIntrinsicWeakRef();
    int AddIntrinsicTemporal();
    int AddIntrinsicIntl();
    JSValue Eval(const char *input, size_t input_len, const char *filename, int eval_flags);
    JSValue EvalThis(JSValueConst this_obj, const char *input, size_t input_len, const char *filename, int eval_flags);
    JSValue NewArrayBuffer(uint8_t *buf, size_t len, JSFreeArrayBufferDataFunc *free_func, void *opaque, BOOL is_shared);
    JSValue NewArrayBufferCopy(const uint8_t *buf, size_t len);
    void DetachArrayBuffer(JSValueConst obj);
    uint8_t * GetArrayBuffer(size_t *psize, JSValueConst obj);
    JSValue NewTypedArray(int argc, JSValueConst *argv, JSTypedArrayEnum type);
    JSValue GetTypedArrayBuffer(JSValueConst obj, size_t *pbyte_offset, size_t *pbyte_length, size_t *pbytes_per_element);
    JSValue NewUint8Array(uint8_t *buf, size_t len, JSFreeArrayBufferDataFunc *free_func, void *opaque, BOOL is_shared);
    JSValue NewUint8ArrayCopy(const uint8_t *buf, size_t len);
    JSValue NewUint8ArrayCopy2(const uint8_t *buf, size_t len, BOOL is_immutable);
    /* values */
    JSValue NewPromiseCapability(JSValue *resolving_funcs);
    JSPromiseStateEnum PromiseState(JSValue promise);
    JSValue PromiseResult(JSValue promise);
    uint8_t * WriteObject(size_t *psize, JSValueConst obj, int flags);
    uint8_t * WriteObject2(size_t *psize, JSValueConst obj, int flags, uint8_t ***psab_tab, size_t *psab_tab_len);
    JSValue ReadObject(const uint8_t *buf, size_t buf_len, int flags);
    JSValue ParseJSON(const char *buf, size_t buf_len, const char *filename);
    JSValue ParseJSON2(const char *buf, size_t buf_len, const char *filename, int flags);
    JSValue JSONStringify(JSValueConst obj, JSValueConst replacer, JSValueConst space0);
    JSValue NewCFunction2(JSCFunction *func, CString name, int length, JSCFunctionEnum cproto, int magic);
    JSValue NewCFunctionData(JSCFunctionData *func, int length, int magic, int data_len, JSValueConst *data);
    JSValue NewCFunction(JSCFunction *func, CString name, int length);
    JSValue NewCFunctionMagic(JSCFunctionMagic *func, CString name, int length, JSCFunctionEnum cproto, int magic);
    int SetConstructor(JSValueConst func_obj, JSValueConst proto);
    int SetPropertyFunctionList(JSValueConst obj, const JSCFunctionListEntry *tab, int len);
    JSValue NewCConstructor(int class_id, CString name, JSCFunction *func, int length, JSCFunctionEnum cproto, int magic, JSValueConst parent_ctor, const JSCFunctionListEntry *ctor_fields, int n_ctor_fields, const JSCFunctionListEntry *proto_fields, int n_proto_fields, int flags);
    /* values */
    JSValue GetIterator(JSValueConst obj, JS_BOOL is_async);
    JSValue IteratorNext(JSValueConst enum_obj, JSValueConst method, JS_BOOL *pdone);
    int IteratorClose(JSValueConst enum_obj, JS_BOOL is_exception_pending);
    void SetClassProto(JSClassID class_id, JSValue obj);
    JSValue GetClassProto(JSClassID class_id);
    void SetContextValue(int idx, JSValue val);
    JSValue GetContextValue(int idx);
    JSContext * DupContext();
    void * GetContextOpaque();
    void SetContextOpaque(void *opaque);
    JSRuntime * GetRuntime();
    void * GetOpaque2(JSValueConst obj, JSClassID class_id);
    void SetIsHTMLDDA(JSValueConst obj);
    JSValue CreateFromConstructor(JSValueConst ctor, int class_id);
    BOOL SetConstructorBit(JSValueConst func_obj, BOOL val);
    __exception int ThisDateValue(double *valp, JSValueConst this_val);
    int64_t AtomicsPollWaiters();
    void SetLocaleCallbacks(const JSLocaleCallbacks *callbacks);
    void PrintValue(JSPrintValueWrite *write_func, void *write_opaque, JSValueConst val, const JSPrintValueOptions *options);
    /* %s is replaced by the name of the atom */
    JSValue ThrowTypeErrorAtom(const char *fmt, JSAtom atom);
    JSValue ThrowSyntaxErrorAtom(const char *fmt, JSAtom atom);

    JSGCObjectHeader header; /* must come first */
    JSRuntime *rt;
    struct list_head link;

    uint16_t binary_object_count;
    int binary_object_size;
    
    JSShape *array_shape;   /* initial shape for Array objects */
    JSShape *arguments_shape;  /* shape for arguments objects */
    JSShape *mapped_arguments_shape;  /* shape for mapped arguments objects */
    JSShape *regexp_shape;  /* shape for regexp objects */
    JSShape *regexp_result_shape;  /* shape for regexp result objects */

    JSValue *class_proto;
    JSValue function_proto;
    JSValue function_ctor;
    JSValue array_ctor;
    JSValue regexp_ctor;
    JSValue promise_ctor;
    JSValue native_error_proto[JS_NATIVE_ERROR_COUNT];
    JSValue iterator_ctor;
    JSValue async_iterator_proto;
    JSValue array_proto_values;
    JSValue throw_type_error;
    JSValue eval_obj;
    JSValue user_values[JS_CONTEXT_VALUE_COUNT];

    JSValue global_obj; /* global object */
    JSValue global_var_obj; /* contains the global let/const definitions */

    uint64_t random_state;

    /* when the counter reaches zero, JSRutime.interrupt_handler is called */
    int interrupt_counter;

    struct list_head loaded_modules; /* list of JSModuleDef.link */

    /* if NULL, RegExp compilation is not supported */
    JSValue (*compile_regexp)(JSContext *ctx, JSValueConst pattern,
                              JSValueConst flags);
    /* if NULL, eval is not supported */
    JSValue (*eval_internal)(JSContext *ctx, JSValueConst this_obj,
                             const char *input, size_t input_len,
                             const char *filename, int flags, int scope_idx);
    const JSLocaleCallbacks *locale_callbacks;
    void *user_opaque;
};

typedef union JSFloat64Union {
    double d;
    uint64_t u64;
    uint32_t u32[2];
} JSFloat64Union;

enum {
    JS_ATOM_TYPE_STRING = 1,
    JS_ATOM_TYPE_GLOBAL_SYMBOL,
    JS_ATOM_TYPE_SYMBOL,
    JS_ATOM_TYPE_PRIVATE,
};

enum class JSAtomKindEnum {
    JS_ATOM_KIND_STRING,
    JS_ATOM_KIND_SYMBOL,
    JS_ATOM_KIND_PRIVATE,
};

#define JS_ATOM_HASH_MASK  ((1 << 30) - 1)
#define JS_ATOM_HASH_PRIVATE JS_ATOM_HASH_MASK

struct JSString {
    uint32_t len : 31;
    uint8_t is_wide_char : 1; /* 0 = 8 bits, 1 = 16 bits characters */
    /* for JS_ATOM_TYPE_SYMBOL: hash = weakref_count, atom_type = 3,
       for JS_ATOM_TYPE_PRIVATE: hash = JS_ATOM_HASH_PRIVATE, atom_type = 3
       XXX: could change encoding to have one more bit in hash */
    uint32_t hash : 30;
    uint8_t atom_type : 2; /* != 0 if atom, JS_ATOM_TYPE_x */
    uint32_t hash_next; /* atom_index for JS_ATOM_TYPE_SYMBOL */
#ifdef DUMP_LEAKS
    struct list_head link; /* string list */
#endif
    union {
        uint8_t str8[0]; /* 8 bit strings will get an extra null terminator */
        uint16_t str16[0];
    } u;
};

typedef struct JSStringRope {
    uint32_t len;
    uint8_t is_wide_char; /* 0 = 8 bits, 1 = 16 bits characters */
    uint8_t depth; /* max depth of the rope tree */
    /* XXX: could reduce memory usage by using a direct pointer with
       bit 0 to select rope or string */
    JSValue left;
    JSValue right; /* might be the empty string */
} JSStringRope;

enum class JSClosureTypeEnum : uint8_t {
    JS_CLOSURE_LOCAL, /* 'var_idx' is the index of a local variable in the parent function */
    JS_CLOSURE_ARG, /* 'var_idx' is the index of a argument variable in the parent function */
    JS_CLOSURE_REF, /* 'var_idx' is the index of a closure variable in the parent function */
    JS_CLOSURE_GLOBAL_REF, /* 'var_idx' in the index of a closure
                              variable in the parent function
                              referencing a global variable */
    JS_CLOSURE_GLOBAL_DECL, /* global variable declaration (eval code only) */
    JS_CLOSURE_GLOBAL, /* global variable (eval code only) */
    JS_CLOSURE_MODULE_DECL, /* definition of a module variable (eval code only) */
    JS_CLOSURE_MODULE_IMPORT, /* definition of a module import (eval code only) */ 
};

enum class JSVarKindEnum : uint8_t {
    /* XXX: add more variable kinds here instead of using bit fields */
    JS_VAR_NORMAL,
    JS_VAR_FUNCTION_DECL, /* lexical var with function declaration */
    JS_VAR_NEW_FUNCTION_DECL, /* lexical var with async/generator
                                 function declaration */
    JS_VAR_CATCH,
    JS_VAR_FUNCTION_NAME, /* function expression name */
    JS_VAR_PRIVATE_FIELD,
    JS_VAR_PRIVATE_METHOD,
    JS_VAR_PRIVATE_GETTER,
    JS_VAR_PRIVATE_SETTER, /* must come after JS_VAR_PRIVATE_GETTER */
    JS_VAR_PRIVATE_GETTER_SETTER, /* must come after JS_VAR_PRIVATE_SETTER */
    JS_VAR_GLOBAL_FUNCTION_DECL, /* global function definition, only in JSVarDef */
    JS_VAR_USING, /* using declaration variable */
    JS_VAR_USING_METHOD, /* hidden local holding the cached dispose method 
                            for a JS_VAR_USING var */
};

/* the private accessor kinds are ordered: getter, setter, getter+setter */
static inline JSVarKindEnum js_var_kind_add(JSVarKindEnum k, int delta)
{
    return (JSVarKindEnum)((int)k + delta);
}

typedef struct JSClosureVar {
    JSClosureTypeEnum closure_type : 3;
    uint8_t is_lexical : 1; /* lexical variable */
    uint8_t is_const : 1; /* const variable (is_lexical = 1 if is_const = 1 */
    JSVarKindEnum var_kind : 4;
    uint16_t var_idx; /* is_local = TRUE: index to a normal variable of the
                    parent function. otherwise: index to a closure
                    variable of the parent function */
    JSAtom var_name;
} JSClosureVar;

#define ARG_SCOPE_INDEX 1
#define ARG_SCOPE_END (-2)

typedef struct JSBytecodeVarDef {
    JSAtom var_name;
    /* index into JSFunctionBytecode.vars of the next variable in the same or
       enclosing lexical scope
    */
    int scope_next; /* XXX: store on 16 bits */
    uint8_t is_const : 1;
    uint8_t is_lexical : 1;
    uint8_t is_captured : 1; /* XXX: could remove and use a var_ref_idx value */
    uint8_t has_scope: 1; /* true if JSVarDef.scope_level != 0 */
    JSVarKindEnum var_kind : 4;
    /* If is_captured = TRUE, provides, the index of the corresponding
       JSVarRef on stack. It would be more compact to have a separate
       table with the corresponding inverted table but it requires
       more modifications in the code. */
    JSStaticType var_type; /* declared type, JSStaticType::JS_TYPE_NONE if untyped */
    uint16_t var_ref_idx;
} JSBytecodeVarDef;

/* for the encoding of the pc2line table */
#define PC2LINE_BASE     (-1)
#define PC2LINE_RANGE    5
#define PC2LINE_OP_FIRST 1
#define PC2LINE_DIFF_PC_MAX ((255 - PC2LINE_OP_FIRST) / PC2LINE_RANGE)

typedef enum JSFunctionKindEnum {
    JS_FUNC_NORMAL = 0,
    JS_FUNC_GENERATOR = (1 << 0),
    JS_FUNC_ASYNC = (1 << 1),
    JS_FUNC_ASYNC_GENERATOR = (JS_FUNC_GENERATOR | JS_FUNC_ASYNC),
} JSFunctionKindEnum;

typedef struct JSFunctionBytecode {
    JSGCObjectHeader header; /* must come first */
    uint8_t js_mode;
    uint8_t has_prototype : 1; /* true if a prototype field is necessary */
    uint8_t has_simple_parameter_list : 1;
    uint8_t is_derived_class_constructor : 1;
    /* true if home_object needs to be initialized */
    uint8_t need_home_object : 1;
    uint8_t func_kind : 2;
    uint8_t new_target_allowed : 1;
    uint8_t super_call_allowed : 1;
    uint8_t super_allowed : 1;
    uint8_t arguments_allowed : 1;
    uint8_t has_debug : 1;
    uint8_t read_only_bytecode : 1;
    uint8_t is_direct_or_indirect_eval : 1; /* used by JS_GetScriptOrModuleName() */
    /* XXX: 10 bits available */
    uint8_t *byte_code_buf; /* (self pointer) */
    int byte_code_len;
#ifdef __cplusplus
    Span<uint8_t> code() const { return Span<uint8_t>(byte_code_buf, (size_t)byte_code_len); }
    /* offset of pc in the bytecode, -1 if pc is outside of it */
    int pc_offset(const uint8_t *pc) const {
        if (pc < byte_code_buf || pc > byte_code_buf + byte_code_len)
            return -1;
        return (int)(pc - byte_code_buf);
    }
    /* address of the offset pos; false if pos is outside of the bytecode */
    bool pc_at(int pos, const uint8_t **ppc) const {
        if (pos < 0 || pos >= byte_code_len)
            return false;
        *ppc = byte_code_buf + pos;
        return true;
    }
#endif
    JSAtom func_name;
    JSBytecodeVarDef *vardefs; /* arguments + local variables (arg_count + var_count) (self pointer) */
    JSClosureVar *closure_var; /* list of variables in the closure (self pointer) */
    uint16_t arg_count;
    uint16_t var_count;
    uint16_t defined_arg_count; /* for length function property */
    uint16_t stack_size; /* maximum stack size */
    uint16_t var_ref_count; /* number of local variable references */
    JSContext *realm; /* function realm */
    JSValue *cpool; /* constant pool (self pointer) */
    int cpool_count;
    int closure_var_count;
    /* register VM translation, created on the first call (see vm/interpreter.cpp) */
    struct JSVMCode *vm_code;
    uint8_t vm_state; /* JSRegState */
    /* register IR emitted by the compiler (compiler/codegen.cpp), consumed by the first call */
    struct IRFunc *ir;
    uint32_t *ir_atoms; /* atoms the direct code names, owned */
    uint32_t ir_natoms;
    struct {
        /* debug info, move to separate structure to save memory? */
        JSAtom filename;
        int source_len; 
        int pc2line_len;
        uint8_t *pc2line_buf;
        char *source;
    } debug;
} JSFunctionBytecode;

typedef struct JSBoundFunction {
    JSValue func_obj;
    JSValue this_val;
    int argc;
    JSValue argv[0];
} JSBoundFunction;

typedef enum JSIteratorKindEnum {
    JS_ITERATOR_KIND_KEY,
    JS_ITERATOR_KIND_VALUE,
    JS_ITERATOR_KIND_KEY_AND_VALUE,
} JSIteratorKindEnum;

typedef struct JSForInIterator {
    JSValue obj;
    uint32_t idx;
    uint32_t atom_count;
    uint8_t in_prototype_chain;
    uint8_t is_array;
    JSPropertyEnum *tab_atom; /* is_array = FALSE */
} JSForInIterator;

typedef struct JSRegExp {
    JSString *pattern;
    JSString *bytecode; /* also contains the flags */
} JSRegExp;

typedef struct JSProxyData {
    JSValue target;
    JSValue handler;
    uint8_t is_func;
    uint8_t is_revoked;
} JSProxyData;

typedef struct JSArrayBuffer {
    int byte_length; /* 0 if detached */
    int max_byte_length; /* -1 if not resizable; >= byte_length otherwise */
    uint8_t detached;
    uint8_t immutable;
    uint8_t shared; /* if shared, the array buffer cannot be detached */
    uint8_t *data; /* NULL if detached */
    struct list_head array_list;
    void *opaque;
    JSFreeArrayBufferDataFunc *free_func;
} JSArrayBuffer;

typedef struct JSTypedArray {
    struct list_head link; /* link to arraybuffer */
    JSObject *obj; /* back pointer to the TypedArray/DataView object */
    JSObject *buffer; /* based array buffer */
    uint32_t offset; /* byte offset in the array buffer */
    uint32_t length; /* byte length in the array buffer */
    BOOL track_rab : 8; /* auto-track length of backing array buffer */
    BOOL immutable : 8; /* true if the underlying array buffer is immutable */
} JSTypedArray;

typedef struct JSGlobalObject {
    JSValue uninitialized_vars; /* hidden object containing the list of uninitialized variables */
} JSGlobalObject;

typedef struct JSAsyncFunctionState {
    JSGCObjectHeader header;
    JSValue this_val; /* 'this' argument */
    int argc; /* number of function arguments */
    BOOL throw_flag; /* used to throw an exception in JS_CallInternal() */
    BOOL is_completed; /* TRUE if the function has returned. The stack
                          frame is no longer valid */
    JSValue resolving_funcs[2]; /* only used in JS async functions */
    /* register VM frames: the frame holds nregs registers, a copy of the
       arguments and a two value mailbox exchanged with the driver (cur_sp
       points after the mailbox value while suspended) */
    uint32_t reg_ip; /* index of the instruction to resume at */
    uint8_t is_reg;
    uint8_t reg_nhandlers;
    uint32_t reg_handlers[JS_VM_MAX_HANDLERS]; /* instruction index of the active handlers */
    JSStackFrame frame;
    /* arg_buf, var_buf, stack_buf and var_refs follow */
} JSAsyncFunctionState;

typedef enum {
   /* binary operators */
   JS_OVOP_ADD,
   JS_OVOP_SUB,
   JS_OVOP_MUL,
   JS_OVOP_DIV,
   JS_OVOP_MOD,
   JS_OVOP_POW,
   JS_OVOP_OR,
   JS_OVOP_AND,
   JS_OVOP_XOR,
   JS_OVOP_SHL,
   JS_OVOP_SAR,
   JS_OVOP_SHR,
   JS_OVOP_EQ,
   JS_OVOP_LESS,

   JS_OVOP_BINARY_COUNT,
   /* unary operators */
   JS_OVOP_POS = JS_OVOP_BINARY_COUNT,
   JS_OVOP_NEG,
   JS_OVOP_INC,
   JS_OVOP_DEC,
   JS_OVOP_NOT,

   JS_OVOP_COUNT,
} JSOverloadableOperatorEnum;

typedef struct {
    uint32_t operator_index;
    JSObject *ops[JS_OVOP_BINARY_COUNT]; /* self operators */
} JSBinaryOperatorDefEntry;

typedef struct {
    int count;
    JSBinaryOperatorDefEntry *tab;
} JSBinaryOperatorDef;

typedef struct {
    uint32_t operator_counter;
    BOOL is_primitive; /* OperatorSet for a primitive type */
    /* NULL if no operator is defined */
    JSObject *self_ops[JS_OVOP_COUNT]; /* self operators */
    JSBinaryOperatorDef left;
    JSBinaryOperatorDef right;
} JSOperatorSetData;

typedef struct JSReqModuleEntry {
    JSAtom module_name;
    JSModuleDef *module; /* used using resolution */
    JSValue attributes; /* JS_UNDEFINED or an object contains the attributes as key/value */
} JSReqModuleEntry;

enum class JSExportTypeEnum {
    JS_EXPORT_TYPE_LOCAL,
    JS_EXPORT_TYPE_INDIRECT,
};

typedef struct JSExportEntry {
    union {
        struct {
            int var_idx; /* closure variable index */
            JSVarRef *var_ref; /* if != NULL, reference to the variable */
        } local; /* for local export */
        int req_module_idx; /* module for indirect export */
    } u;
    JSExportTypeEnum export_type;
    JSAtom local_name; /* '*' if export ns from. not used for local
                          export after compilation */
    JSAtom export_name; /* exported variable name */
} JSExportEntry;

typedef struct JSStarExportEntry {
    int req_module_idx; /* in req_module_entries */
} JSStarExportEntry;

typedef struct JSImportEntry {
    int var_idx; /* closure variable index */
    BOOL is_star; /* import_name = '*' is a valid import name, so need a flag */
    JSAtom import_name;
    int req_module_idx; /* in req_module_entries */
} JSImportEntry;

enum class JSModuleStatus {
    JS_MODULE_STATUS_UNLINKED,
    JS_MODULE_STATUS_LINKING,
    JS_MODULE_STATUS_LINKED,
    JS_MODULE_STATUS_EVALUATING,
    JS_MODULE_STATUS_EVALUATING_ASYNC,
    JS_MODULE_STATUS_EVALUATED,
};

struct JSModuleDef {
    JSGCObjectHeader header; /* must come first */
    JSAtom module_name;
    struct list_head link;

    JSReqModuleEntry *req_module_entries;
    int req_module_entries_count;
    int req_module_entries_size;

    JSExportEntry *export_entries;
    int export_entries_count;
    int export_entries_size;

    JSStarExportEntry *star_export_entries;
    int star_export_entries_count;
    int star_export_entries_size;

    JSImportEntry *import_entries;
    int import_entries_count;
    int import_entries_size;

    JSValue attributes;
    JSValue module_ns;
    JSValue func_obj; /* only used for JS modules */
    JSModuleInitFunc *init_func; /* only used for C modules */
    BOOL has_tla : 8; /* true if func_obj contains await */
    BOOL resolved : 8;
    BOOL func_created : 8;
    JSModuleStatus status : 8;
    /* temp use during js_module_link() & js_module_evaluate() */
    int dfs_index, dfs_ancestor_index;
    JSModuleDef *stack_prev;
    /* temp use during js_module_evaluate() */
    JSModuleDef **async_parent_modules;
    int async_parent_modules_count;
    int async_parent_modules_size;
    int pending_async_dependencies;
    BOOL async_evaluation; /* true: async_evaluation_timestamp corresponds to [[AsyncEvaluationOrder]] 
                              false: [[AsyncEvaluationOrder]] is UNSET or DONE */
    int64_t async_evaluation_timestamp;
    JSModuleDef *cycle_root;
    JSValue promise; /* corresponds to spec field: capability */
    JSValue resolving_funcs[2]; /* corresponds to spec field: capability */

    /* true if evaluation yielded an exception. It is saved in
       eval_exception */
    BOOL eval_has_exception : 8;
    JSValue eval_exception;
    JSValue meta_obj; /* for import.meta */
    JSValue private_value; /* private value for C modules */
};

typedef struct JSJobEntry {
    struct list_head link;
    JSContext *realm;
    JSJobFunc *job_func;
    int argc;
    JSValue argv[0];
} JSJobEntry;

typedef struct {
    JSObject *getter; /* NULL if undefined */
    JSObject *setter; /* NULL if undefined */
} JSPropertyGetSet;

typedef struct {
    /* in order to use only 2 pointers, we compress the realm
       and the init function pointer */
    uintptr_t realm_and_id; /* realm and init_id (JS_AUTOINIT_ID_x)
                               in the 2 low bits */
    void *opaque;
} JSPropertyAutoInit;

typedef struct JSProperty {
    union {
        JSValue value;      /* JS_PROP_NORMAL */
        JSPropertyGetSet *getset;            /* JS_PROP_GETSET */
        JSVarRef *var_ref;  /* JS_PROP_VARREF */
        JSPropertyAutoInit *init;            /* JS_PROP_AUTOINIT */
    } u;
} JSProperty;

#define JS_PROP_INITIAL_SIZE 2
#define JS_PROP_INITIAL_HASH_SIZE 4 /* must be a power of two */

typedef struct JSShapeProperty {
    uint32_t hash_next : 26; /* 0 if last in list */
    uint32_t flags : 6;   /* JS_PROP_XXX */
    JSAtom atom; /* JS_ATOM_NULL = free property entry */
} JSShapeProperty;

struct JSShape {
    JSGCObjectHeader header;
    /* true if the shape is inserted in the shape hash table. If not,
       JSShape.hash is not valid */
    uint8_t is_hashed;
    uint32_t hash; /* current hash value */
    uint32_t prop_hash_mask; /* >= 2 */
    int prop_size; /* allocated properties */
    int prop_count; /* include deleted properties */
    int deleted_prop_count;
    JSShape *shape_hash_next; /* in JSRuntime.shape_hash[h] list */
    JSObject *proto;
    uint32_t hash_table[]; /* prop_hash_mask + 1 elements */
    /* followed by JSShapeProperty prop[prop_size]; */
};

struct JSObject {
    JSGCObjectHeader header;
    /* TRUE if the array prototype is "normal":
       - no small index properties which are get/set or non writable
       - its prototype is Object.prototype
       - Object.prototype has no small index properties which are get/set or non writable
       - the prototype of Object.prototype is null (always true as it is immutable)
    */
    uint8_t is_std_array_prototype : 1;
    
    uint8_t extensible : 1;
    uint8_t free_mark : 1; /* only used when freeing objects with cycles */
    uint8_t is_exotic : 1; /* TRUE if object has exotic property handlers */
    uint8_t fast_array : 1; /* TRUE if u.array is used for get/put (for JS_CLASS_ARRAY, JS_CLASS_ARGUMENTS, JS_CLASS_MAPPED_ARGUMENTS and typed arrays) */
    uint8_t is_constructor : 1; /* TRUE if object is a constructor function */
    uint8_t has_immutable_prototype : 1; /* cannot modify the prototype */
    uint8_t tmp_mark : 1; /* used in JS_WriteObjectRec() */
    uint8_t is_HTMLDDA : 1; /* specific annex B IsHtmlDDA behavior */
    uint16_t class_id; /* see JS_CLASS_x */
    /* count the number of weak references to this object. The object
       structure is freed only if header.ref_count = 0 and
       weakref_count = 0 */
    uint32_t weakref_count; 
    JSShape *shape; /* prototype and property names + flag */
    JSProperty *prop; /* array of properties */
    union {
        void *opaque;
        struct JSBoundFunction *bound_function; /* JS_CLASS_BOUND_FUNCTION */
        struct JSCFunctionDataRecord *c_function_data_record; /* JS_CLASS_C_FUNCTION_DATA */
        struct JSForInIterator *for_in_iterator; /* JS_CLASS_FOR_IN_ITERATOR */
        struct JSArrayBuffer *array_buffer; /* JS_CLASS_ARRAY_BUFFER, JS_CLASS_SHARED_ARRAY_BUFFER */
        struct JSTypedArray *typed_array; /* JS_CLASS_UINT8C_ARRAY..JS_CLASS_DATAVIEW */
        struct JSMapState *map_state;   /* JS_CLASS_MAP..JS_CLASS_WEAKSET */
        struct JSMapIteratorData *map_iterator_data; /* JS_CLASS_MAP_ITERATOR, JS_CLASS_SET_ITERATOR */
        struct JSArrayIteratorData *array_iterator_data; /* JS_CLASS_ARRAY_ITERATOR, JS_CLASS_STRING_ITERATOR */
        struct JSRegExpStringIteratorData *regexp_string_iterator_data; /* JS_CLASS_REGEXP_STRING_ITERATOR */
        struct JSGeneratorData *generator_data; /* JS_CLASS_GENERATOR */
        struct JSIteratorConcatData *iterator_concat_data; /* JS_CLASS_ITERATOR_CONCAT */
        struct JSIteratorHelperData *iterator_helper_data; /* JS_CLASS_ITERATOR_HELPER */
        struct JSIteratorWrapData *iterator_wrap_data; /* JS_CLASS_ITERATOR_WRAP */
        struct JSIteratorZipData *iterator_zip_data; /* JS_CLASS_ITERATOR_ZIP */
        struct JSArrayFromAsyncData *array_from_async_data; /* JS_CLASS_ARRAY_FROM_ASYNC */
        struct JSProxyData *proxy_data; /* JS_CLASS_PROXY */
        struct JSPromiseData *promise_data; /* JS_CLASS_PROMISE */
        struct JSPromiseFunctionData *promise_function_data; /* JS_CLASS_PROMISE_RESOLVE_FUNCTION, JS_CLASS_PROMISE_REJECT_FUNCTION */
        struct JSAsyncFunctionState *async_function_data; /* JS_CLASS_ASYNC_FUNCTION_RESOLVE, JS_CLASS_ASYNC_FUNCTION_REJECT */
        struct JSAsyncFromSyncIteratorData *async_from_sync_iterator_data; /* JS_CLASS_ASYNC_FROM_SYNC_ITERATOR */
        struct JSAsyncGeneratorData *async_generator_data; /* JS_CLASS_ASYNC_GENERATOR */
        struct { /* JS_CLASS_BYTECODE_FUNCTION: 12/24 bytes */
            /* also used by JS_CLASS_GENERATOR_FUNCTION, JS_CLASS_ASYNC_FUNCTION and JS_CLASS_ASYNC_GENERATOR_FUNCTION */
            struct JSFunctionBytecode *function_bytecode;
            JSVarRef **var_refs;
            JSObject *home_object; /* for 'super' access */
        } func;
        struct { /* JS_CLASS_C_FUNCTION: 12/20 bytes */
            JSContext *realm;
            JSCFunctionType c_function;
            uint8_t length;
            uint8_t cproto;
            int16_t magic;
        } cfunc;
        /* array part for fast arrays and typed arrays */
        struct { /* JS_CLASS_ARRAY, JS_CLASS_ARGUMENTS, JS_CLASS_MAPPED_ARGUMENTS, JS_CLASS_UINT8C_ARRAY..JS_CLASS_FLOAT64_ARRAY */
            union {
                uint32_t size;          /* JS_CLASS_ARRAY */
                struct JSTypedArray *typed_array; /* JS_CLASS_UINT8C_ARRAY..JS_CLASS_FLOAT64_ARRAY */
            } u1;
            union {
                JSValue *values;        /* JS_CLASS_ARRAY, JS_CLASS_ARGUMENTS */
                JSVarRef **var_refs;     /* JS_CLASS_MAPPED_ARGUMENTS */
                void *ptr;              /* JS_CLASS_UINT8C_ARRAY..JS_CLASS_FLOAT64_ARRAY */
                int8_t *int8_ptr;       /* JS_CLASS_INT8_ARRAY */
                uint8_t *uint8_ptr;     /* JS_CLASS_UINT8_ARRAY, JS_CLASS_UINT8C_ARRAY */
                int16_t *int16_ptr;     /* JS_CLASS_INT16_ARRAY */
                uint16_t *uint16_ptr;   /* JS_CLASS_UINT16_ARRAY */
                int32_t *int32_ptr;     /* JS_CLASS_INT32_ARRAY */
                uint32_t *uint32_ptr;   /* JS_CLASS_UINT32_ARRAY */
                int64_t *int64_ptr;     /* JS_CLASS_INT64_ARRAY */
                uint64_t *uint64_ptr;   /* JS_CLASS_UINT64_ARRAY */
                uint16_t *fp16_ptr;     /* JS_CLASS_FLOAT16_ARRAY */
                float *float_ptr;       /* JS_CLASS_FLOAT32_ARRAY */
                double *double_ptr;     /* JS_CLASS_FLOAT64_ARRAY */
            } u;
            uint32_t count; /* <= 2^31-1. 0 for a detached typed array */
        } array;    /* 12/20 bytes */
        JSRegExp regexp;    /* JS_CLASS_REGEXP: 8/16 bytes */
        JSValue object_data;    /* for JS_SetObjectData(): 8/16/16 bytes */
        JSGlobalObject global_object;
    } u;
};

typedef struct JSMapRecord {
    JSValue key; /* JS_UNINITIALIZED if deleted */
    JSValue value;
    uint32_t hash_next; /* 0 = end, otherwise index + 1 */
} JSMapRecord;

typedef struct JSMapState {
    BOOL is_weak : 8; /* TRUE if WeakSet/WeakMap */
    uint8_t hash_bits;
    JSMapRecord *records;
    int record_size; /* allocated records */
    int record_total; /* including deleted records */
    int deleted_record_count;
    uint32_t record_count_threshold; /* count at which a hash table
                                        resize is needed */
    uint32_t *hash_table;
    uint32_t hash_size; /* = 2 ^ hash_bits */
    struct list_head iterators; /* list of JSMapIteratorData.link */
    JSWeakRefHeader weakref_header; /* only used if is_weak = TRUE */
} JSMapState;

typedef struct JSMapIteratorData {
    struct list_head link;
    JSValue obj;
    JSIteratorKindEnum kind;
    int idx; /* -1 or index of the current element in JSMapState.records */
} JSMapIteratorData;

enum {
    __JS_ATOM_NULL = JS_ATOM_NULL,
#define DEF(name, str) JS_ATOM_ ## name,
#include "core/quickjs-atom.h"
#undef DEF
    JS_ATOM_END,
};
#define JS_ATOM_LAST_KEYWORD JS_ATOM_super
#define JS_ATOM_LAST_STRICT_KEYWORD JS_ATOM_yield

static const char js_atom_init[] =
#define DEF(name, str) str "\0"
#include "core/quickjs-atom.h"
#undef DEF
;


/* the parser tracks its last instruction by one of these, and the variable resolver hands
   its result to the code generator as a short sequence of them; they are never executed
   or serialized. The order matters: some values are computed from others (OP_get_arg + is_put). */
enum OPCodeEnum : int {
    OP_invalid,
    OP_push_i32,
    OP_push_const,
    OP_fclosure,
    OP_push_atom_value,
    OP_private_symbol,
    OP_undefined,
    OP_null,
    OP_push_this,
    OP_push_false,
    OP_push_true,
    OP_object,
    OP_special_object,
    OP_rest,
    OP_drop,
    OP_nip,
    OP_nip1,
    OP_dup,
    OP_dup1,
    OP_dup2,
    OP_dup3,
    OP_insert2,
    OP_insert3,
    OP_insert4,
    OP_perm3,
    OP_perm4,
    OP_perm5,
    OP_swap,
    OP_swap2,
    OP_rot3l,
    OP_rot3r,
    OP_rot4l,
    OP_rot5l,
    OP_call_constructor,
    OP_call,
    OP_tail_call,
    OP_call_method,
    OP_tail_call_method,
    OP_array_from,
    OP_apply,
    OP_return,
    OP_return_undef,
    OP_check_ctor_return,
    OP_check_ctor,
    OP_init_ctor,
    OP_check_brand,
    OP_add_brand,
    OP_return_async,
    OP_throw,
    OP_throw_error,
    OP_eval,
    OP_apply_eval,
    OP_regexp,
    OP_get_super,
    OP_import,
    OP_get_var_undef,
    OP_get_var,
    OP_put_var,
    OP_put_var_init,
    OP_get_ref_value,
    OP_put_ref_value,
    OP_get_field,
    OP_get_field2,
    OP_put_field,
    OP_get_private_field,
    OP_put_private_field,
    OP_define_private_field,
    OP_get_array_el,
    OP_get_array_el2,
    OP_get_array_el3,
    OP_put_array_el,
    OP_get_super_value,
    OP_put_super_value,
    OP_define_field,
    OP_set_name,
    OP_set_name_computed,
    OP_set_proto,
    OP_set_home_object,
    OP_define_array_el,
    OP_append,
    OP_copy_data_properties,
    OP_define_method,
    OP_define_method_computed,
    OP_define_class,
    OP_define_class_computed,
    OP_get_loc,
    OP_put_loc,
    OP_set_loc,
    OP_get_arg,
    OP_put_arg,
    OP_set_arg,
    OP_get_var_ref,
    OP_put_var_ref,
    OP_set_var_ref,
    OP_set_loc_uninitialized,
    OP_get_loc_check,
    OP_put_loc_check,
    OP_set_loc_check,
    OP_put_loc_check_init,
    OP_get_loc_checkthis,
    OP_get_var_ref_check,
    OP_put_var_ref_check,
    OP_put_var_ref_check_init,
    OP_close_loc,
    OP_if_false,
    OP_if_true,
    OP_goto,
    OP_catch,
    OP_gosub,
    OP_ret,
    OP_nip_catch,
    OP_to_object,
    OP_to_propkey,
    OP_with_get_var,
    OP_with_put_var,
    OP_with_delete_var,
    OP_with_make_ref,
    OP_with_get_ref,
    OP_make_loc_ref,
    OP_make_arg_ref,
    OP_make_var_ref_ref,
    OP_make_var_ref,
    OP_for_in_start,
    OP_for_of_start,
    OP_for_await_of_start,
    OP_for_in_next,
    OP_for_of_next,
    OP_for_await_of_next,
    OP_iterator_check_object,
    OP_iterator_get_value_done,
    OP_iterator_close,
    OP_iterator_next,
    OP_iterator_call,
    OP_initial_yield,
    OP_yield,
    OP_yield_star,
    OP_async_yield_star,
    OP_await,
    OP_neg,
    OP_plus,
    OP_dec,
    OP_inc,
    OP_post_dec,
    OP_post_inc,
    OP_dec_loc,
    OP_inc_loc,
    OP_add_loc,
    OP_not,
    OP_lnot,
    OP_typeof,
    OP_delete,
    OP_delete_var,
    OP_mul,
    OP_div,
    OP_mod,
    OP_add,
    OP_sub,
    OP_pow,
    OP_shl,
    OP_sar,
    OP_shr,
    OP_lt,
    OP_lte,
    OP_gt,
    OP_gte,
    OP_instanceof,
    OP_in,
    OP_eq,
    OP_neq,
    OP_strict_eq,
    OP_strict_neq,
    OP_and,
    OP_xor,
    OP_or,
    OP_is_undefined_or_null,
    OP_private_in,
    OP_push_bigint_i32,
    OP_using_dispose_init,
    OP_using_dispose,
    OP_using_dispose_async,
    OP_using_dispose_merge,
    OP_using_dispose_end,
    OP_using_check,
    OP_check_i32,
    OP_check_f64,
    OP_add_i32,
    OP_sub_i32,
    OP_mul_i32,
    OP_check_type,
    OP_get_el_f64,
    OP_get_el_i32,
    OP_put_el_f64,
    OP_put_el_i32,
    OP_nop,
    OP_push_minus1,
    OP_push_0,
    OP_push_1,
    OP_push_2,
    OP_push_i8,
    OP_push_i16,
    OP_push_const8,
    OP_fclosure8,
    OP_push_empty_string,
    OP_get_loc8,
    OP_put_loc8,
    OP_set_loc8,
    OP_get_loc0,
    OP_get_loc1,
    OP_get_loc2,
    OP_get_loc3,
    OP_put_loc0,
    OP_put_loc1,
    OP_put_loc2,
    OP_put_loc3,
    OP_set_loc0,
    OP_set_loc1,
    OP_set_loc2,
    OP_set_loc3,
    OP_get_arg0,
    OP_get_arg1,
    OP_get_arg2,
    OP_get_arg3,
    OP_put_arg0,
    OP_put_arg1,
    OP_put_arg2,
    OP_put_arg3,
    OP_set_arg0,
    OP_set_arg1,
    OP_set_arg2,
    OP_set_arg3,
    OP_get_var_ref0,
    OP_get_var_ref1,
    OP_get_var_ref2,
    OP_get_var_ref3,
    OP_put_var_ref0,
    OP_put_var_ref1,
    OP_put_var_ref2,
    OP_put_var_ref3,
    OP_set_var_ref0,
    OP_set_var_ref1,
    OP_set_var_ref2,
    OP_set_var_ref3,
    OP_get_length,
    OP_if_false8,
    OP_if_true8,
    OP_goto8,
    OP_goto16,
    OP_call0,
    OP_call1,
    OP_call2,
    OP_call3,
    OP_is_undefined,
    OP_is_null,
    OP_typeof_is_undefined,
    OP_typeof_is_function,
    OP_enter_scope = OP_nop + 1, /* the temporary opcodes overlap the short ones: values stay below 256 */
    OP_leave_scope,
    OP_label,
    OP_scope_get_var_undef,
    OP_scope_get_var,
    OP_scope_put_var,
    OP_scope_delete_var,
    OP_scope_make_ref,
    OP_scope_get_ref,
    OP_scope_put_var_init,
    OP_scope_get_var_checkthis,
    OP_scope_get_private_field,
    OP_scope_get_private_field2,
    OP_scope_put_private_field,
    OP_scope_in_private_field,
    OP_get_field_opt_chain,
    OP_get_array_el_opt_chain,
    OP_set_class_name,
    OP_line_num,
};

/* one step of what the variable resolver found for a name: an access, a test of a with
   object, an error to throw... The resolver appends them to a DynBuf; the code generator
   reads them back as an array. */
struct ResIns {
    uint8_t op;     /* OP_xxx */
    uint8_t flag;   /* error type, is_with, or the static type of a checked store */
    uint16_t idx;   /* variable, argument or closure variable index */
    uint32_t atom;
    uint32_t label;
};

static inline void rs_op(DynBuf *b, int op)
{
    ResIns r;
    memset(&r, 0, sizeof(r));
    r.op = (uint8_t)op;
    dbuf_put(b, (const uint8_t *)&r, sizeof(r));
}
static inline ResIns *rs_last(DynBuf *b)
{
    static ResIns dummy;
    if (b->error || b->size < sizeof(ResIns))
        return &dummy;
    return (ResIns *)(void *)(b->buf + b->size - sizeof(ResIns));
}
static inline void rs_flag(DynBuf *b, int v) { rs_last(b)->flag = (uint8_t)v; }
static inline void rs_idx(DynBuf *b, int v) { rs_last(b)->idx = (uint16_t)v; }
static inline void rs_atom(DynBuf *b, uint32_t v) { rs_last(b)->atom = v; }
static inline void rs_label(DynBuf *b, uint32_t v) { rs_last(b)->label = v; }

/* macros shared by the fragments, moved out of the .c files */
/* from core/runtime.c */
#define js_expand_array(ctx, parray, psize, req_size) __js_expand_array(ctx, (void **)(parray), sizeof(**(parray)), psize, req_size, 1)
#define js_expand_array_min(ctx, parray, psize, req_size, min_size) __js_expand_array(ctx, (void **)(parray), sizeof(**(parray)), psize, req_size, min_size)
#define js_expand_array_static(ctx, parray, psize, req_size, static_buf) __js_expand_array_static(ctx, (void **)(parray), sizeof(**(parray)), psize, req_size, static_buf)

/* from core/atom.c */
#define JS_ATOM_TAG_INT (1U << 31)
#define ATOM_GET_STR_BUF_SIZE 64

/* from core/exception.c */
#define JS_BACKTRACE_FLAG_SKIP_FIRST_LEVEL (1 << 0)

/* from core/bigint.c */
#define ATOD_INT_ONLY        (1 << 0)
/* accept -0x1 */
#define ATOD_ACCEPT_PREFIX_AFTER_SIGN (1 << 10)

/* from core/convert.c */
#define JS_TO_INT64_SAT_INF 1 /* result was +/-Infinity */
#define JS_TO_INT64_SAT_NAN 2 /* result was NaN */
#define MAX_SAFE_INTEGER (((int64_t)1 << 53) - 1)

/* from vm/generator.c */
/* XXX: use enum */
#define GEN_MAGIC_NEXT   0
#define GEN_MAGIC_RETURN 1
#define GEN_MAGIC_THROW  2

/* types and macros shared by the fragments, moved out of the .c files */

/* from core/proto.h */
#define JS_HINT_FORCE_ORDINARY (1 << 4) // don't try Symbol.toPrimitive
enum class JSStrictEqModeEnum {
    JS_EQ_STRICT,
    JS_EQ_SAME_VALUE,
    JS_EQ_SAME_VALUE_ZERO,
};

/* from builtins/array.c */
typedef struct JSArrayFromAsyncData {
    JSValue promise;
    JSValue resolving_funcs[2];
    JSValue items;
    JSValue ctor;
    JSValue mapper, this_arg;
    JSValue iterator, next_method;
    JSValue array, array_like;
    JSValue value;  /* value returned by the last Await */
    JSValue error;  /* error propagated while closing the iterator */
    int64_t k, length;
    int state;
    BOOL mapping;
    BOOL has_iterator;
} JSArrayFromAsyncData;
#define special_every    0
#define special_some     1
#define special_forEach  2
#define special_map      3
#define special_filter   4
#define special_TA       8
#define special_reduce       0
#define special_reduceRight  1
enum {
    ArrayFind,
    ArrayFindIndex,
    ArrayFindLast,
    ArrayFindLastIndex,
};
typedef struct JSArrayIteratorData {
    JSValue obj;
    JSIteratorKindEnum kind;
    int64_t idx;
} JSArrayIteratorData;

/* from builtins/iterator.c */
typedef struct JSIteratorWrapData {
    JSValue wrapped_iter;
    JSValue wrapped_next;
} JSIteratorWrapData;
typedef struct JSIteratorConcatData {
    uint32_t index, count;             // elements (not pairs!) in values[] array
    BOOL running;
    JSValue iter, next, values[]; // array of (object, method) pairs
} JSIteratorConcatData;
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

/* from builtins/promise.c */
typedef struct JSPromiseData {
    JSPromiseStateEnum promise_state;
    /* 0=fulfill, 1=reject, list of JSPromiseReactionData.link */
    struct list_head promise_reactions[2];
    BOOL is_handled; /* Note: only useful to debug */
    JSValue promise_result;
} JSPromiseData;
typedef struct JSPromiseFunctionDataResolved {
    int ref_count;
    BOOL already_resolved;
} JSPromiseFunctionDataResolved;
typedef struct JSPromiseFunctionData {
    JSValue promise;
    JSPromiseFunctionDataResolved *presolved;
} JSPromiseFunctionData;
typedef struct JSAsyncFromSyncIteratorData {
    JSValue sync_iter;
    JSValue next_method;
} JSAsyncFromSyncIteratorData;

/* from builtins/regexp.c */
typedef struct JSRegExpStringIteratorData {
    JSValue iterating_regexp;
    JSValue iterated_string;
    BOOL global;
    BOOL unicode;
    BOOL done;
} JSRegExpStringIteratorData;

/* from core/runtime.c */
typedef struct JSClassShortDef {
    JSAtom class_name;
    JSClassFinalizer *finalizer;
    JSClassGCMark *gc_mark;
} JSClassShortDef;

/* from core/string.c */
typedef struct StringBuffer {
    JSContext *ctx;
    JSString *str;
    int len;
    int size;
    int is_wide_char;
    int error_status;
} StringBuffer;

/* from core/shape.c */
typedef struct JSCFunctionDataRecord {
    JSCFunctionData *func;
    uint8_t length;
    uint8_t data_len;
    uint16_t magic;
    JSValue data[0];
} JSCFunctionDataRecord;

/* from core/convert.c */
#define JS_PRINT_MAX_DEPTH 8
typedef struct {
    JSRuntime *rt;
    JSContext *ctx; /* may be NULL */
    JSPrintValueOptions options;
    JSPrintValueWrite *write_func;
    void *write_opaque;
    int level;
    JSObject *print_stack[JS_PRINT_MAX_DEPTH]; /* level values */
} JSPrintValueState;

/* from vm/generator.c */
enum class JSGeneratorStateEnum {
    JS_GENERATOR_STATE_SUSPENDED_START,
    JS_GENERATOR_STATE_SUSPENDED_YIELD,
    JS_GENERATOR_STATE_SUSPENDED_YIELD_STAR,
    JS_GENERATOR_STATE_EXECUTING,
    JS_GENERATOR_STATE_COMPLETED,
};
typedef struct JSGeneratorData {
    JSGeneratorStateEnum state;
    JSAsyncFunctionState *func_state;
} JSGeneratorData;
enum class JSAsyncGeneratorStateEnum {
    JS_ASYNC_GENERATOR_STATE_SUSPENDED_START,
    JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD,
    JS_ASYNC_GENERATOR_STATE_SUSPENDED_YIELD_STAR,
    JS_ASYNC_GENERATOR_STATE_EXECUTING,
    JS_ASYNC_GENERATOR_STATE_AWAITING_RETURN,
    JS_ASYNC_GENERATOR_STATE_COMPLETED,
};
typedef struct JSAsyncGeneratorData {
    JSObject *generator; /* back pointer to the object (const) */
    JSAsyncGeneratorStateEnum state;
    /* func_state is NULL is state AWAITING_RETURN and COMPLETED */
    JSAsyncFunctionState *func_state;
    struct list_head queue; /* list of JSAsyncGeneratorRequest.link */
} JSAsyncGeneratorData;
