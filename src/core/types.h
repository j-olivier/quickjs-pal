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
#define printf(...) jspal_printf(runtime->pal, __VA_ARGS__)


/* Only js_def_malloc & co below use the OS allocator; other names are blocked. */
#define malloc(s) mallocIsForbidden(s)
#define free(p) freeIsForbidden(p)
#define realloc(p,s) reallocateIsForbidden(p,s)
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
#define typedArraySizeLog2(classid)  (typedArraySizeLog2[(classid)- JS_CLASS_UINT8C_ARRAY])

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

#define JS_VALUE_GET_OBJ(v) ((JSObject *)(v).asPointer())
#define JS_VALUE_GET_STRING(v) ((JSString *)(v).asPointer())
#define JS_VALUE_GET_STRING_ROPE(v) ((JSStringRope *)(v).asPointer())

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
        uint16_t blockIndex; /* FREE_NIL if large block */
        uint16_t freeNext; /* FREE_NIL if none */
    } u;
    uint8_t blockSizeIndex;
    uint8_t gcObjectType : 7;
    uint8_t mark : 1;
    int ref_count;
    __attribute__((aligned(JS_MALLOC_ALIGN))) uint8_t user_data[];
} JSMallocBlockHeader;

typedef struct JSMallocLargeBlockHeader {
#ifdef JS_MALLOC_USE_ITER    
    struct listHead link;
#endif
    JSMallocBlockHeader header;
} JSMallocLargeBlockHeader;

typedef struct {
    struct listHead freeLink;
    struct listHead link;
    uint8_t blockSizeIndex;
    uint16_t nUsedBlocks; /* number of allocated blocks */
    uint16_t n_blocks; /* total number of blocks */
    uint16_t firstFreeBlock; /* FREE_NIL if none */
#ifdef JS_MALLOC_USE_ITER    
    /* bit set to 1 for allocated block */
    uint32_t bitmap[((JS_MALLOC_ARENA_SIZE / JS_MALLOC_MIN_SMALL_SIZE) + 31) / 32]; 
#endif
    /* n_blocks memory blocks of identical size */
    __attribute__((aligned(JS_MALLOC_ALIGN))) uint8_t blocks[];
} JSMallocArena;

typedef struct {
    struct listHead arenaList[JS_MALLOC_BLOCK_SIZE_COUNT]; /* list of JSMallocArena.link (all arenas) */
    struct listHead freeArenaList[JS_MALLOC_BLOCK_SIZE_COUNT]; /* list of JSMallocArena.free_link (arenas where n_used_blocks < n_blocks) */
#ifdef JS_MALLOC_USE_ITER
    struct listHead largeBlockList; /* list of JSMallocLargeBlockHeader.link */
#endif
    __attribute__((aligned(JS_MALLOC_ALIGN))) uint8_t zeroSizeBlock[sizeof(JSMallocBlockHeader)];

    /* callbacks to the host malloc */
    JSMallocFunctions mf;
    JSMallocState mallocState;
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
    void *Realloc(void *pointer, size_t size);
    void Free(void *pointer);
    size_t UsableSize(const void *pointer);
    void ThrowFatalError(int32_t code, const char *format, ...) __attribute__((format(printf, 3, 4)));

    /* runtime */
    JSString * AllocString(int max_len, int isWideChar);
    void * CallStackAlloc(size_t size);
    BOOL CheckStackOverflow(size_t allocaSize);
    void RecordFatalError(int32_t code, const char *format, va_list ap);
    void FreeString(JSString *str);
    void FreeShape(JSShape *shape);
    void FreeShape0(JSShape *shape);
    void FreeShapeNull(JSShape *shape);
    void FreeModuleDef(JSModuleDef *m);
    void MarkModuleDef(JSModuleDef *m, JS_MarkFunc *markFunction);
    JSAtom GetAtomIndex(JSAtomStruct *p);
    __maybe_unused void MallocDumpArenas();
    void ShapeHashLink(JSShape *shape);
    void ShapeHashUnlink(JSShape *shape);
    void TriggerGC(size_t size);
    void AtomicsFreeWaiters();
    void AutoinitFree(JSProperty *propertySlot);
    void AutoinitMark(JSProperty *propertySlot, JS_MarkFunc *markFunction);
    void FreeMapIteratorInternal(JSMapIteratorData *it);
    void WeakrefFree(JSValue value);
    void DisposableStackClear(struct JSDisposableStack *ds);
    void AsyncGeneratorFree(JSAsyncGeneratorData *s);
    void PromiseResolveFunctionFreeResolved(JSPromiseFunctionDataResolved *sr);

    /* runtime */
    void SetRuntimeInfo(const char *s);
    void SetMemoryLimit(size_t limit);
    void SetGCThreshold(size_t gcThreshold);
    void SetMaxStackSize(size_t stackSize);
    void UpdateStackTop();
    void SetRuntimeStack(void *buffer, size_t size);
    void FreeRuntime();
    void * GetRuntimeOpaque();
    void SetRuntimeOpaque(void *opaque);
    JSPal * GetRuntimePal();
    void MarkValue(JSValueConst value, JS_MarkFunc *markFunction);
    void RunGC();
    BOOL IsLiveObject(JSValueConst object);
    JSContext * NewContext();
    JSContext * NewContextRaw();
    void ComputeMemoryUsage(JSMemoryUsage *s);
    void FreeAtom(JSAtom v);
    int NewClass(JSClassID class_id, const JSClassDef *classDefinition);
    BOOL IsRegisteredClass(JSClassID class_id);
    JS_BOOL HasFatalError();
    int32_t GetFatalErrorCode();
    const char * GetFatalErrorMessage();
    void FreeValue(JSValue v);
    JSValue DupValue(JSValueConst v);
    void SetSharedArrayBufferFunctions(const JSSharedArrayBufferFunctions *frame);
    void AtomicsSetAsyncWaker(JS_AtomicsAsyncWaker *cb, void *opaque);
    void SetHostPromiseRejectionTracker(JSHostPromiseRejectionTracker *cb, void *opaque);
    void SetInterruptHandler(JSInterruptHandler *cb, void *opaque);
    void SetCanBlock(BOOL canBlock);
    void SetStripInfo(int flags);
    int GetStripInfo();
    void SetModuleLoaderFunc(JSModuleNormalizeFunc *moduleNormalize, JSModuleLoaderFunc *moduleLoader, void *opaque);
    void SetModuleLoaderFunc2(JSModuleNormalizeFunc *moduleNormalize, JSModuleLoaderFunc2 *moduleLoader, JSModuleCheckSupportedImportAttributes *moduleCheckAttrs, void *opaque);
    BOOL IsJobPending();
    int ExecutePendingJob(JSContext **pctx);
    void PrintValue(JSPrintValueWrite *writeFunction, void *writeOpaque, JSValueConst value, const JSPrintValueOptions *options);
    const char * AtomGetStr(char *buffer, int buf_size, JSAtom atom);
    JSAtom DupAtom(JSAtom v);
    __maybe_unused void DumpValue(const char *str, JSValueConst value);
    void FreeAtomStruct(JSAtomStruct *p);
    int InitAtoms();
    void MarkContext(JSContext *context, JS_MarkFunc *markFunction);
    int NewClass1(JSClassID class_id, const JSClassDef *classDefinition, JSAtom name);
    int ResizeAtomHash(int newHashSize);
    void RunGCInternal(BOOL removeWeakObjects);
    void PrintValueInternal(JSContext *context, JSPrintValueWrite *writeFunction, void *writeOpaque, JSValueConst value, const JSPrintValueOptions *options);
    __maybe_unused void DumpAtoms();
    __maybe_unused void DumpGCObject(JSGCObjectHeader *p);
    __maybe_unused void DumpObject(JSObject *p);
    __maybe_unused void DumpObjectHeader();
    __maybe_unused void DumpShape(int i, JSShape *shape);
    __maybe_unused void DumpShapes();
    __maybe_unused void DumpString(const JSString *p);

    JSMallocContext mallocContext;
    JSPal* pal; /* opaque data for jspal OS primitives */
    const char *runtimeInfo;

    int atomHashSize; /* power of two */
    int atomCount;
    int atomSize;
    int atomCountResize; /* resize hash table at this count */
    uint32_t *atomHash;
    JSAtomStruct **atomArray;
    int atomFreeIndex; /* 0 = none */

    int class_count;    /* size of class_array */
    JSClass *classArray;

    struct listHead contextList; /* list of JSContext.link */
    /* list of JSGCObjectHeader.link. List of allocated GC objects (used
       by the garbage collector) */
    struct listHead gcObjectList;
    /* list of JSGCObjectHeader.link. Used during JS_FreeValueRT() */
    struct listHead gcZeroReferenceCountList;
    struct listHead temporaryObjectList; /* used during GC */
    JSGCPhaseEnum gcPhase : 8;
    size_t mallocGcThreshold;
    struct listHead weakrefList; /* list of JSWeakRefHeader.link */
#ifdef DUMP_LEAKS
    struct listHead stringList; /* list of JSString.link */
#endif
    /* stack limitation */
    uintptr_t stackSize; /* in bytes, 0 if no limit */
    uintptr_t stack_top;
    uintptr_t stackLimit; /* lower stack limit */

    /* fixed-size buffer for JS call frames (args, locals, operand
       stack). Set with JS_SetRuntimeStack(), or allocated with a
       default size if not set. */
    uint8_t *callStackBuffer;
    uint8_t *callStackBufferEnd;
    uint8_t *callStackTop;
    BOOL callStackBufferOwned;

    JSValue current_exception;
    /* true if the current exception cannot be catched */
    BOOL currentExceptionIsUncatchable : 8;
    /* true if inside an out of memory error, to avoid recursing */
    BOOL inOutOfMemory : 8;

    /* set by JS_ThrowFatalError(); kept after JS_GetException() so the host can read it. */
    BOOL fatal_error : 8;
    int32_t fatalErrorCode;
    char fatalErrorMsg[256]; /* fixed size: may be set when memory is low */

    struct JSStackFrame *currentStackFrame;
    int vmOpt; /* 1: optimize the register code, 2: run it unoptimized */
    int dumpIr; /* nonzero: print the final register IR of each converted function */

    JSInterruptHandler *interruptHandler;
    void *interruptOpaque;

    JSHostPromiseRejectionTracker *hostPromiseRejectionTracker;
    void *hostPromiseRejectionTrackerOpaque;

    struct listHead jobList; /* list of JSJobEntry.link */

    JSModuleNormalizeFunc *moduleNormalizeFunction;
    BOOL moduleLoaderHasAttribute;
    union {
        JSModuleLoaderFunc *moduleLoaderFunction;
        JSModuleLoaderFunc2 *moduleLoaderFunc2;
    } u;
    JSModuleCheckSupportedImportAttributes *moduleCheckAttrs;
    void *moduleLoaderOpaque;
    /* timestamp for internal use in module evaluation */
    int64_t moduleAsyncEvaluationNextTimestamp;

    BOOL canBlock : 8; /* TRUE if Atomics.wait can block */
    /* used to allocate, free and clone SharedArrayBuffers */
    JSSharedArrayBufferFunctions sharedArrayBufferFunctions;
    /* see JS_SetStripInfo() */
    uint8_t stripFlags;
    
    /* Shape hash table */
    int shapeHashBits;
    int shapeHashSize;
    int shapeHashCount; /* number of hashed shapes */
    JSShape **shapeHash;
    void *userOpaque;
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
    struct JSStackFrame *previousFrame; /* NULL if first stack frame */
    JSValue currentFunction; /* current function, JS_UNDEFINED if the frame is detached */
    JSValue *argumentBuffer; /* arguments */
    JSValue *variableBuffer; /* variables */
    struct JSVarRef **variableReferences; /* references to arguments or local variables */ 
    const uint8_t *currentProgramCounter; /* only used in bytecode functions : PC of the
                        instruction after the call */
    int arg_count;
    int jsMode; /* not supported for C functions */
    /* only used in generators. Current stack pointer value. NULL if
       the function is running. */
    JSValue *currentStackPointer;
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
    struct listHead link;
};

enum class JSWeakRefHeaderTypeEnum {
    JS_WEAKREF_TYPE_MAP,
    JS_WEAKREF_TYPE_WEAKREF,
    JS_WEAKREF_TYPE_FINREC,
};

typedef struct {
    struct listHead link;
    JSWeakRefHeaderTypeEnum weakrefType;
} JSWeakRefHeader;

typedef struct JSVarRef {
    JSGCObjectHeader header; /* must come first */
    uint8_t isDetached;
    uint8_t isLexical; /* only used with global variables */
    uint8_t is_const; /* only used with global variables */
    JSValue *pvalue; /* pointer to the value, either on the stack or
                        to 'value' */
    union {
        JSValue value; /* used when is_detached = TRUE */
        struct {
            uint16_t variableReferenceIndex; /* index in JSStackFrame.var_refs[] */
            JSStackFrame *stackFrame;
        }; /* used when is_detached = FALSE */
    };
} JSVarRef;

/* bigint */

#if JS_LIMB_BITS == 32

typedef int32_t jsSlimbT;
typedef uint32_t jsLimbT;
typedef int64_t jsSdlimbT;
typedef uint64_t jsDlimbT;

#define JS_LIMB_DIGITS 9

#else

typedef __int128 int128_t;
typedef unsigned __int128 uint128_t;
typedef int64_t jsSlimbT;
typedef uint64_t jsLimbT;
typedef int128_t jsSdlimbT;
typedef uint128_t jsDlimbT;

#define JS_LIMB_DIGITS 19

#endif

typedef struct JSBigInt {
    uint32_t length; /* number of limbs, >= 1 */
    jsLimbT tab[]; /* two's complement representation, always
                        normalized so that 'len' is the minimum
                        possible length >= 1 */
} JSBigInt;

/* this bigint structure can hold a 64 bit integer */
typedef struct {
    jsLimbT bigIntBuffer[sizeof(JSBigInt) / sizeof(jsLimbT)]; /* for JSBigInt */
    /* must come just after */
    jsLimbT tab[(64 + JS_LIMB_BITS - 1) / JS_LIMB_BITS];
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
    void *Realloc(void *pointer, size_t size);
    /* store the extra allocated number of elements in *pslack */
    void *Realloc2(void *pointer, size_t size, size_t *pslack);
    void Free(void *pointer);
    size_t UsableSize(const void *pointer);
    void *MallocArray(size_t nmemb, size_t elementSize);
    void *MalloczArray(size_t nmemb, size_t elementSize);
    void *ReallocArray(void *pointer, size_t nmemb, size_t elementSize, size_t *pslack);
    char *Strdup(CString str);

    /* exceptions */
    JSValue ThrowTypeErrorDetachedArrayBuffer();
    JSValue ThrowTypeErrorImmutableArrayBuffer();
    JSValue ThrowTypeErrorArrayBufferOOB();
    JSValue ThrowTypeErrorRevokedProxy();
    JSValue Throw(JSValue object);
    JSValue GetException();
    JS_BOOL HasException();
    JSValue NewError();
    JSValue ThrowError2(JSErrorEnum error_num, const char *format, va_list ap, BOOL addBacktrace);
    JSValue ThrowError(JSErrorEnum error_num, const char *format, va_list ap);
    JSValue __attribute__((format(printf, 2, 3))) ThrowSyntaxError(const char *format, ...);
    JSValue __attribute__((format(printf, 2, 3))) ThrowTypeError(const char *format, ...);
    int __attribute__((format(printf, 3, 4))) ThrowTypeErrorOrFalse(int flags, const char *format, ...);
    int ThrowTypeErrorReadOnly(int flags, JSAtom atom);
    JSValue __attribute__((format(printf, 2, 3))) ThrowReferenceError(const char *format, ...);
    JSValue __attribute__((format(printf, 2, 3))) ThrowRangeError(const char *format, ...);
    JSValue __attribute__((format(printf, 2, 3))) ThrowInternalError(const char *format, ...);
    JSValue ThrowOutOfMemory();
    JSValue ThrowStackOverflow();
    JSValue ThrowTypeErrorNotAnObject();
    JSValue ThrowTypeErrorNotAConstructor(JSValueConst functionObject);
    JSValue ThrowTypeErrorNotASymbol();
    JSValue ThrowReferenceErrorNotDefined(JSAtom name);
    JSValue ThrowReferenceErrorUninitialized(JSAtom name);
    JSValue ThrowReferenceErrorUninitialized2(JSFunctionBytecode *b, int index, BOOL isReference);
    JSValue ThrowTypeErrorInvalidClass(int class_id);
    void ThrowInterrupted();
    JSValue ThrowFatalError(int32_t code, const char *format, ...) __attribute__((format(printf, 3, 4)));
    JSValue ThrowTypeErrorPrivateNotFound(JSAtom atom);
    JSValue ThrowSyntaxErrorVarRedeclaration(JSAtom property);
    BOOL IsError(JSValueConst value);
    void SetUncatchableException(BOOL flag);
    /* values */
    JSValue NewBool(JS_BOOL value);
    JSValue NewInt32(int32_t value);
    JSValue NewCatchOffset(int32_t value);
    JSValue NewInt64(int64_t value);
    JSValue NewUint32(uint32_t value);
    JSValue NewBigInt64(int64_t v);
    JSValue NewBigUint64(uint64_t v);
    JSValue NewFloat64(double d);
    JSValue NewBigInt128(uint64_t low, uint64_t high);
    JSValue NewStringLen(const char *buffer, size_t bufferLength);
    JSValue NewString(CString str);
    JSValue NewAtomString(CString str);
    JSValue NewSymbol(CString description, BOOL isGlobal);
    JSValue NewObjectProtoClass(JSValueConst prototypeValue, JSClassID class_id);
    JSValue NewObjectClass(int class_id);
    JSValue NewObjectProto(JSValueConst prototype);
    JSValue NewObject();
    JSValue NewArray();
    JSValue NewDate(double epochMilliseconds);
    JS_BOOL IsBigInt(JSValueConst v);
    void FreeValue(JSValue v);
    JSValue DupValue(JSValueConst v);
    BOOL StrictEq(JSValueConst op1, JSValueConst op2);
    BOOL SameValue(JSValueConst op1, JSValueConst op2);
    BOOL SameValueZero(JSValueConst op1, JSValueConst op2);
    int IsArray(JSValueConst value);
    int IsInstanceOf(JSValueConst value, JSValueConst object);
    int OrdinaryIsInstanceOf(JSValueConst value, JSValueConst object);
    JSValue ToObject(JSValueConst value);
    JSValue ToPrimitive(JSValueConst value, int hint);
    int ToBool(JSValueConst value);
    int ToInt32(int32_t *pres, JSValueConst value);
    int ToUint32(uint32_t *pres, JSValueConst value);
    int ToInt32Sat(int *pres, JSValueConst value);
    int ToInt64(int64_t *pres, JSValueConst value);
    int ToIndex(uint64_t *plen, JSValueConst value);
    int ToFloat64(double *pres, JSValueConst value);
    int ToBigInt64(int64_t *pres, JSValueConst value);
    int ToInt64Ext(int64_t *pres, JSValueConst value);
    int ToBigInt128(uint64_t *plow, uint64_t *phigh, JSValueConst value);
    int ToBigInt128Sat(uint64_t *plow, uint64_t *phigh, JSValueConst value);
    JSValue ToString(JSValueConst value);
    JSValue ToPropertyKey(JSValueConst value);
    const char * ToCStringLen2(size_t *plen, JSValueConst val1, BOOL cesu8);
    const char * ToCStringLen(size_t *plen, JSValueConst val1);
    const char * ToCString(JSValueConst val1);
    const char * ToCStringNZ(JSValueConst val1);
    void FreeCString(const char *pointer);
    int ToUTF32String(uint32_t **pbuf, JSValueConst val1);
    JSValue GetPropertyInternal(JSValueConst object, JSAtom property, JSValueConst this_obj, BOOL throwReferenceError);
    JSValue GetProperty(JSValueConst this_obj, JSAtom property);
    JSValue GetPropertyStr(JSValueConst this_obj, CString property);
    JSValue GetPropertyUint32(JSValueConst this_obj, uint32_t index);
    int SetPropertyInternal(JSValueConst object, JSAtom property, JSValue value, JSValueConst this_obj, int flags);
    int SetProperty(JSValueConst this_obj, JSAtom property, JSValue value);
    int SetPropertyUint32(JSValueConst this_obj, uint32_t index, JSValue value);
    int SetPropertyInt64(JSValueConst this_obj, int64_t index, JSValue value);
    int SetPropertyStr(JSValueConst this_obj, CString property, JSValue value);
    int HasProperty(JSValueConst object, JSAtom property);
    int IsExtensible(JSValueConst object);
    int PreventExtensions(JSValueConst object);
    int DeleteProperty(JSValueConst object, JSAtom property, int flags);
    int SetPrototype(JSValueConst object, JSValueConst prototypeValue);
    JSValue GetPrototype(JSValueConst object);
    int GetOwnPropertyNames(JSPropertyEnum **ptab, uint32_t *plen, JSValueConst object, int flags);
    void FreePropertyEnum(JSPropertyEnum *tab, uint32_t length);
    int GetOwnProperty(JSPropertyDescriptor *descriptor, JSValueConst object, JSAtom property);
    int DefineProperty(JSValueConst this_obj, JSAtom property, JSValueConst value, JSValueConst getter, JSValueConst setter, int flags);
    int DefinePropertyValue(JSValueConst this_obj, JSAtom property, JSValue value, int flags);
    int DefinePropertyValueUint32(JSValueConst this_obj, uint32_t index, JSValue value, int flags);
    int DefinePropertyValueStr(JSValueConst this_obj, CString property, JSValue value, int flags);
    int DefinePropertyGetSet(JSValueConst this_obj, JSAtom property, JSValue getter, JSValue setter, int flags);
    JSValue Call(JSValueConst functionObject, JSValueConst this_obj, int argumentCount, JSValueConst *argumentValues);
    JSValue Invoke(JSValueConst thisValue, JSAtom atom, int argumentCount, JSValueConst *argumentValues);
    JSValue CallConstructor(JSValueConst functionObject, int argumentCount, JSValueConst *argumentValues);
    JSValue CallConstructor2(JSValueConst functionObject, JSValueConst new_target, int argumentCount, JSValueConst *argumentValues);
    /* values */
    JSAtom NewAtomLen(const char *str, size_t length);
    JSAtom NewAtom(CString str);
    JSAtom NewAtomUInt32(uint32_t n);
    JSAtom DupAtom(JSAtom v);
    void FreeAtom(JSAtom v);
    JSValue AtomToValue(JSAtom atom);
    JSValue AtomToString(JSAtom atom);
    const char * AtomToCStringLen(size_t *plen, JSAtom atom);
    const char * AtomToCString(JSAtom atom);
    JSAtom ValueToAtom(JSValueConst value);
    JSValue GetImportMeta(JSModuleDef *m);
    JSAtom GetModuleName(JSModuleDef *m);
    JSValue GetModuleNamespace(JSModuleDef *m);
    int ResolveModule(JSValueConst object);
    JSAtom GetScriptOrModuleName(int nStackLevels);
    JSValue LoadModule(const char *basename, const char *filename);
    JSModuleDef * NewCModule(CString nameString, JSModuleInitFunc *func);
    int AddModuleExport(JSModuleDef *m, CString nameString);
    int AddModuleExportList(JSModuleDef *m, const JSCFunctionListEntry *tab, int length);
    int SetModuleExport(JSModuleDef *m, CString export_name, JSValue value);
    int SetModuleExportList(JSModuleDef *m, const JSCFunctionListEntry *tab, int length);
    int SetModulePrivateValue(JSModuleDef *m, JSValue value);
    JSValue GetModulePrivateValue(JSModuleDef *m);
    JSValue EvalFunction(JSValue funObject);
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
    JSValue Eval(const char *input, size_t inputLength, const char *filename, int evalFlags);
    JSValue EvalThis(JSValueConst this_obj, const char *input, size_t inputLength, const char *filename, int evalFlags);
    JSValue NewArrayBuffer(uint8_t *buffer, size_t length, JSFreeArrayBufferDataFunc *free_func, void *opaque, BOOL isShared);
    JSValue NewArrayBufferCopy(const uint8_t *buffer, size_t length);
    void DetachArrayBuffer(JSValueConst object);
    uint8_t * GetArrayBuffer(size_t *psize, JSValueConst object);
    JSValue NewTypedArray(int argumentCount, JSValueConst *argumentValues, JSTypedArrayEnum type);
    JSValue GetTypedArrayBuffer(JSValueConst object, size_t *pbyteOffset, size_t *pbyteLength, size_t *pbytesPerElement);
    JSValue NewUint8Array(uint8_t *buffer, size_t length, JSFreeArrayBufferDataFunc *free_func, void *opaque, BOOL isShared);
    JSValue NewUint8ArrayCopy(const uint8_t *buffer, size_t length);
    JSValue NewUint8ArrayCopy2(const uint8_t *buffer, size_t length, BOOL isImmutable);
    /* values */
    JSValue NewPromiseCapability(JSValue *resolvingFunctions);
    JSPromiseStateEnum PromiseState(JSValue promise);
    JSValue PromiseResult(JSValue promise);
    uint8_t * WriteObject(size_t *psize, JSValueConst object, int flags);
    uint8_t * WriteObject2(size_t *psize, JSValueConst object, int flags, uint8_t ***psabTable, size_t *psabTableLength);
    JSValue ReadObject(const uint8_t *buffer, size_t bufferLength, int flags);
    JSValue ParseJSON(const char *buffer, size_t bufferLength, const char *filename);
    JSValue ParseJSON2(const char *buffer, size_t bufferLength, const char *filename, int flags);
    JSValue JSONStringify(JSValueConst object, JSValueConst replacer, JSValueConst space0);
    JSValue NewCFunction2(JSCFunction *func, CString name, int length, JSCFunctionEnum cproto, int magic);
    JSValue NewCFunctionData(JSCFunctionData *func, int length, int magic, int data_len, JSValueConst *data);
    JSValue NewCFunction(JSCFunction *func, CString name, int length);
    JSValue NewCFunctionMagic(JSCFunctionMagic *func, CString name, int length, JSCFunctionEnum cproto, int magic);
    int SetConstructor(JSValueConst functionObject, JSValueConst prototype);
    int SetPropertyFunctionList(JSValueConst object, const JSCFunctionListEntry *tab, int length);
    JSValue NewCConstructor(int class_id, CString name, JSCFunction *func, int length, JSCFunctionEnum cproto, int magic, JSValueConst parentConstructor, const JSCFunctionListEntry *constructorFields, int nConstructorFields, const JSCFunctionListEntry *prototypeFields, int nPrototypeFields, int flags);
    /* values */
    JSValue GetIterator(JSValueConst object, JS_BOOL isAsync);
    JSValue IteratorNext(JSValueConst enum_obj, JSValueConst method, JS_BOOL *pdone);
    int IteratorClose(JSValueConst enum_obj, JS_BOOL isExceptionPending);
    void SetClassProto(JSClassID class_id, JSValue object);
    JSValue GetClassProto(JSClassID class_id);
    void SetContextValue(int index, JSValue value);
    JSValue GetContextValue(int index);
    JSContext * DupContext();
    void * GetContextOpaque();
    void SetContextOpaque(void *opaque);
    JSRuntime * GetRuntime();
    void * GetOpaque2(JSValueConst object, JSClassID class_id);
    void SetIsHTMLDDA(JSValueConst object);
    JSValue CreateFromConstructor(JSValueConst constructor, int class_id);
    BOOL SetConstructorBit(JSValueConst functionObject, BOOL value);
    __exception int ThisDateValue(double *valp, JSValueConst thisValue);
    int64_t AtomicsPollWaiters();
    void SetLocaleCallbacks(const JSLocaleCallbacks *callbacks);
    void PrintValue(JSPrintValueWrite *writeFunction, void *writeOpaque, JSValueConst value, const JSPrintValueOptions *options);
    /* %s is replaced by the name of the atom */
    JSValue ThrowTypeErrorAtom(const char *format, JSAtom atom);
    JSValue ThrowSyntaxErrorAtom(const char *format, JSAtom atom);

    JSGCObjectHeader header; /* must come first */
    JSRuntime *runtime;
    struct listHead link;

    uint16_t binaryObjectCount;
    int binaryObjectSize;
    
    JSShape *arrayShape;   /* initial shape for Array objects */
    JSShape *argumentsShape;  /* shape for arguments objects */
    JSShape *mappedArgumentsShape;  /* shape for mapped arguments objects */
    JSShape *regexpShape;  /* shape for regexp objects */
    JSShape *regexpResultShape;  /* shape for regexp result objects */

    JSValue *classPrototype;
    JSValue functionPrototype;
    JSValue functionConstructor;
    JSValue arrayConstructor;
    JSValue regexpConstructor;
    JSValue promiseConstructor;
    JSValue nativeErrorPrototype[JS_NATIVE_ERROR_COUNT];
    JSValue iteratorConstructor;
    JSValue asyncIteratorPrototype;
    JSValue arrayPrototypeValues;
    JSValue throwTypeError;
    JSValue evalObject;
    JSValue userValues[JS_CONTEXT_VALUE_COUNT];

    JSValue globalObject; /* global object */
    JSValue globalVariableObject; /* contains the global let/const definitions */

    uint64_t randomState;

    /* when the counter reaches zero, JSRutime.interrupt_handler is called */
    int interruptCounter;

    struct listHead loadedModules; /* list of JSModuleDef.link */

    /* if NULL, RegExp compilation is not supported */
    JSValue (*compileRegexp)(JSContext *context, JSValueConst pattern,
                              JSValueConst flags);
    /* if NULL, eval is not supported */
    JSValue (*evalInternal)(JSContext *context, JSValueConst this_obj,
                             const char *input, size_t inputLength,
                             const char *filename, int flags, int scopeIndex);
    const JSLocaleCallbacks *localeCallbacks;
    void *userOpaque;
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
    uint32_t length : 31;
    uint8_t isWideChar : 1; /* 0 = 8 bits, 1 = 16 bits characters */
    /* for JS_ATOM_TYPE_SYMBOL: hash = weakref_count, atom_type = 3,
       for JS_ATOM_TYPE_PRIVATE: hash = JS_ATOM_HASH_PRIVATE, atom_type = 3
       XXX: could change encoding to have one more bit in hash */
    uint32_t hash : 30;
    uint8_t atomType : 2; /* != 0 if atom, JS_ATOM_TYPE_x */
    uint32_t hashNext; /* atom_index for JS_ATOM_TYPE_SYMBOL */
#ifdef DUMP_LEAKS
    struct listHead link; /* string list */
#endif
    union {
        uint8_t str8[0]; /* 8 bit strings will get an extra null terminator */
        uint16_t str16[0];
    } u;
};

typedef struct JSStringRope {
    uint32_t length;
    uint8_t isWideChar; /* 0 = 8 bits, 1 = 16 bits characters */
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
static inline JSVarKindEnum jsVariableKindAdd(JSVarKindEnum k, int delta)
{
    return (JSVarKindEnum)((int)k + delta);
}

typedef struct JSClosureVar {
    JSClosureTypeEnum closureType : 3;
    uint8_t isLexical : 1; /* lexical variable */
    uint8_t is_const : 1; /* const variable (is_lexical = 1 if is_const = 1 */
    JSVarKindEnum variableKind : 4;
    uint16_t variableIndex; /* is_local = TRUE: index to a normal variable of the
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
    int scopeNext; /* XXX: store on 16 bits */
    uint8_t is_const : 1;
    uint8_t isLexical : 1;
    uint8_t isCaptured : 1; /* XXX: could remove and use a var_ref_idx value */
    uint8_t hasScope: 1; /* true if JSVarDef.scope_level != 0 */
    JSVarKindEnum variableKind : 4;
    /* If is_captured = TRUE, provides, the index of the corresponding
       JSVarRef on stack. It would be more compact to have a separate
       table with the corresponding inverted table but it requires
       more modifications in the code. */
    JSStaticType var_type; /* declared type, JSStaticType::JS_TYPE_NONE if untyped */
    uint16_t variableReferenceIndex;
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
    uint8_t jsMode;
    uint8_t hasPrototype : 1; /* true if a prototype field is necessary */
    uint8_t hasSimpleParameterList : 1;
    uint8_t isDerivedClassConstructor : 1;
    /* true if home_object needs to be initialized */
    uint8_t needHomeObject : 1;
    uint8_t functionKind : 2;
    uint8_t newTargetAllowed : 1;
    uint8_t superCallAllowed : 1;
    uint8_t superAllowed : 1;
    uint8_t argumentsAllowed : 1;
    uint8_t hasDebug : 1;
    uint8_t readOnlyBytecode : 1;
    uint8_t isDirectOrIndirectEval : 1; /* used by JS_GetScriptOrModuleName() */
    /* XXX: 10 bits available */
    uint8_t *byteCodeBuffer; /* (self pointer) */
    int byteCodeLength;
#ifdef __cplusplus
    Span<uint8_t> code() const { return Span<uint8_t>(byteCodeBuffer, (size_t)byteCodeLength); }
    /* offset of pc in the bytecode, -1 if pc is outside of it */
    int pc_offset(const uint8_t *programCounter) const {
        if (programCounter < byteCodeBuffer || programCounter > byteCodeBuffer + byteCodeLength)
            return -1;
        return (int)(programCounter - byteCodeBuffer);
    }
    /* address of the offset pos; false if pos is outside of the bytecode */
    bool programCounterAt(int position, const uint8_t **ppc) const {
        if (position < 0 || position >= byteCodeLength)
            return false;
        *ppc = byteCodeBuffer + position;
        return true;
    }
#endif
    JSAtom func_name;
    JSBytecodeVarDef *vardefs; /* arguments + local variables (arg_count + var_count) (self pointer) */
    JSClosureVar *closureVariable; /* list of variables in the closure (self pointer) */
    uint16_t arg_count;
    uint16_t variableCount;
    uint16_t definedArgumentCount; /* for length function property */
    uint16_t stackSize; /* maximum stack size */
    uint16_t variableReferenceCount; /* number of local variable references */
    JSContext *realm; /* function realm */
    JSValue *constantPool; /* constant pool (self pointer) */
    int constantPoolCount;
    int closureVariableCount;
    /* register VM translation, created on the first call (see vm/interpreter.cpp) */
    struct JSVMCode *vmCode;
    uint8_t vmState; /* JSRegState */
    /* register IR emitted by the compiler (compiler/codegen.cpp), consumed by the first call */
    struct IRFunc *ir;
    uint32_t *irAtoms; /* atoms the direct code names, owned */
    uint32_t irNatoms;
    struct {
        /* debug info, move to separate structure to save memory? */
        JSAtom filename;
        int sourceLength; 
        int pc2lineLength;
        uint8_t *pc2lineBuffer;
        char *source;
    } debug;
} JSFunctionBytecode;

typedef struct JSBoundFunction {
    JSValue functionObject;
    JSValue thisValue;
    int argumentCount;
    JSValue argumentValues[0];
} JSBoundFunction;

typedef enum JSIteratorKindEnum {
    JS_ITERATOR_KIND_KEY,
    JS_ITERATOR_KIND_VALUE,
    JS_ITERATOR_KIND_KEY_AND_VALUE,
} JSIteratorKindEnum;

typedef struct JSForInIterator {
    JSValue object;
    uint32_t index;
    uint32_t atomCount;
    uint8_t inPrototypeChain;
    uint8_t is_array;
    JSPropertyEnum *tableAtom; /* is_array = FALSE */
} JSForInIterator;

typedef struct JSRegExp {
    JSString *pattern;
    JSString *bytecode; /* also contains the flags */
} JSRegExp;

typedef struct JSProxyData {
    JSValue target;
    JSValue handler;
    uint8_t isFunction;
    uint8_t isRevoked;
} JSProxyData;

typedef struct JSArrayBuffer {
    int byte_length; /* 0 if detached */
    int maximumByteLength; /* -1 if not resizable; >= byte_length otherwise */
    uint8_t detached;
    uint8_t immutable;
    uint8_t shared; /* if shared, the array buffer cannot be detached */
    uint8_t *data; /* NULL if detached */
    struct listHead arrayList;
    void *opaque;
    JSFreeArrayBufferDataFunc *free_func;
} JSArrayBuffer;

typedef struct JSTypedArray {
    struct listHead link; /* link to arraybuffer */
    JSObject *object; /* back pointer to the TypedArray/DataView object */
    JSObject *buffer; /* based array buffer */
    uint32_t offset; /* byte offset in the array buffer */
    uint32_t length; /* byte length in the array buffer */
    BOOL trackRab : 8; /* auto-track length of backing array buffer */
    BOOL immutable : 8; /* true if the underlying array buffer is immutable */
} JSTypedArray;

typedef struct JSGlobalObject {
    JSValue uninitializedVariables; /* hidden object containing the list of uninitialized variables */
} JSGlobalObject;

typedef struct JSAsyncFunctionState {
    JSGCObjectHeader header;
    JSValue thisValue; /* 'this' argument */
    int argumentCount; /* number of function arguments */
    BOOL throwFlag; /* used to throw an exception in JS_CallInternal() */
    BOOL isCompleted; /* TRUE if the function has returned. The stack
                          frame is no longer valid */
    JSValue resolvingFunctions[2]; /* only used in JS async functions */
    /* register VM frames: the frame holds nregs registers, a copy of the
       arguments and a two value mailbox exchanged with the driver (cur_sp
       points after the mailbox value while suspended) */
    uint32_t registerIp; /* index of the instruction to resume at */
    uint8_t is_reg;
    uint8_t registerHandlerCount;
    uint32_t registerHandlers[JS_VM_MAX_HANDLERS]; /* instruction index of the active handlers */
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
    uint32_t operatorIndex;
    JSObject *ops[JS_OVOP_BINARY_COUNT]; /* self operators */
} JSBinaryOperatorDefEntry;

typedef struct {
    int count;
    JSBinaryOperatorDefEntry *tab;
} JSBinaryOperatorDef;

typedef struct {
    uint32_t operatorCounter;
    BOOL isPrimitive; /* OperatorSet for a primitive type */
    /* NULL if no operator is defined */
    JSObject *selfOperations[JS_OVOP_COUNT]; /* self operators */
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
            int variableIndex; /* closure variable index */
            JSVarRef *variableReference; /* if != NULL, reference to the variable */
        } local; /* for local export */
        int reqModuleIndex; /* module for indirect export */
    } u;
    JSExportTypeEnum exportType;
    JSAtom local_name; /* '*' if export ns from. not used for local
                          export after compilation */
    JSAtom export_name; /* exported variable name */
} JSExportEntry;

typedef struct JSStarExportEntry {
    int reqModuleIndex; /* in req_module_entries */
} JSStarExportEntry;

typedef struct JSImportEntry {
    int variableIndex; /* closure variable index */
    BOOL isStar; /* import_name = '*' is a valid import name, so need a flag */
    JSAtom importName;
    int reqModuleIndex; /* in req_module_entries */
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
    struct listHead link;

    JSReqModuleEntry *reqModuleEntries;
    int reqModuleEntriesCount;
    int reqModuleEntriesSize;

    JSExportEntry *exportEntries;
    int exportEntriesCount;
    int exportEntriesSize;

    JSStarExportEntry *starExportEntries;
    int starExportEntriesCount;
    int starExportEntriesSize;

    JSImportEntry *importEntries;
    int importEntriesCount;
    int importEntriesSize;

    JSValue attributes;
    JSValue moduleNanoseconds;
    JSValue functionObject; /* only used for JS modules */
    JSModuleInitFunc *initializeFunction; /* only used for C modules */
    BOOL hasTla : 8; /* true if func_obj contains await */
    BOOL resolved : 8;
    BOOL functionCreated : 8;
    JSModuleStatus status : 8;
    /* temp use during js_module_link() & js_module_evaluate() */
    int dfsIndex, dfsAncestorIndex;
    JSModuleDef *stackPrevious;
    /* temp use during js_module_evaluate() */
    JSModuleDef **asyncParentModules;
    int asyncParentModulesCount;
    int asyncParentModulesSize;
    int pendingAsyncDependencies;
    BOOL asyncEvaluation; /* true: async_evaluation_timestamp corresponds to [[AsyncEvaluationOrder]] 
                              false: [[AsyncEvaluationOrder]] is UNSET or DONE */
    int64_t asyncEvaluationTimestamp;
    JSModuleDef *cycleRoot;
    JSValue promise; /* corresponds to spec field: capability */
    JSValue resolvingFunctions[2]; /* corresponds to spec field: capability */

    /* true if evaluation yielded an exception. It is saved in
       eval_exception */
    BOOL evalHasException : 8;
    JSValue evalException;
    JSValue metaObject; /* for import.meta */
    JSValue privateValue; /* private value for C modules */
};

typedef struct JSJobEntry {
    struct listHead link;
    JSContext *realm;
    JSJobFunc *jobFunction;
    int argumentCount;
    JSValue argumentValues[0];
} JSJobEntry;

typedef struct {
    JSObject *getter; /* NULL if undefined */
    JSObject *setter; /* NULL if undefined */
} JSPropertyGetSet;

typedef struct {
    /* in order to use only 2 pointers, we compress the realm
       and the init function pointer */
    uintptr_t realmAndId; /* realm and init_id (JS_AUTOINIT_ID_x)
                               in the 2 low bits */
    void *opaque;
} JSPropertyAutoInit;

typedef struct JSProperty {
    union {
        JSValue value;      /* JS_PROP_NORMAL */
        JSPropertyGetSet *getset;            /* JS_PROP_GETSET */
        JSVarRef *variableReference;  /* JS_PROP_VARREF */
        JSPropertyAutoInit *initialize;            /* JS_PROP_AUTOINIT */
    } u;
} JSProperty;

#define JS_PROP_INITIAL_SIZE 2
#define JS_PROP_INITIAL_HASH_SIZE 4 /* must be a power of two */

typedef struct JSShapeProperty {
    uint32_t hashNext : 26; /* 0 if last in list */
    uint32_t flags : 6;   /* JS_PROP_XXX */
    JSAtom atom; /* JS_ATOM_NULL = free property entry */
} JSShapeProperty;

struct JSShape {
    JSGCObjectHeader header;
    /* true if the shape is inserted in the shape hash table. If not,
       JSShape.hash is not valid */
    uint8_t isHashed;
    uint32_t hash; /* current hash value */
    uint32_t propertyHashMask; /* >= 2 */
    int propertySize; /* allocated properties */
    int prop_count; /* include deleted properties */
    int deletedPropertyCount;
    JSShape *shapeHashNext; /* in JSRuntime.shape_hash[h] list */
    JSObject *prototype;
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
    uint8_t isStdArrayPrototype : 1;
    
    uint8_t extensible : 1;
    uint8_t freeMark : 1; /* only used when freeing objects with cycles */
    uint8_t isExotic : 1; /* TRUE if object has exotic property handlers */
    uint8_t fastArray : 1; /* TRUE if u.array is used for get/put (for JS_CLASS_ARRAY, JS_CLASS_ARGUMENTS, JS_CLASS_MAPPED_ARGUMENTS and typed arrays) */
    uint8_t is_constructor : 1; /* TRUE if object is a constructor function */
    uint8_t hasImmutablePrototype : 1; /* cannot modify the prototype */
    uint8_t temporaryMark : 1; /* used in JS_WriteObjectRec() */
    uint8_t is_HTMLDDA : 1; /* specific annex B IsHtmlDDA behavior */
    uint16_t class_id; /* see JS_CLASS_x */
    /* count the number of weak references to this object. The object
       structure is freed only if header.ref_count = 0 and
       weakref_count = 0 */
    uint32_t weakrefCount; 
    JSShape *shape; /* prototype and property names + flag */
    JSProperty *property; /* array of properties */
    union {
        void *opaque;
        struct JSBoundFunction *boundFunction; /* JS_CLASS_BOUND_FUNCTION */
        struct JSCFunctionDataRecord *cFunctionDataRecord; /* JS_CLASS_C_FUNCTION_DATA */
        struct JSForInIterator *forInIterator; /* JS_CLASS_FOR_IN_ITERATOR */
        struct JSArrayBuffer *arrayBuffer; /* JS_CLASS_ARRAY_BUFFER, JS_CLASS_SHARED_ARRAY_BUFFER */
        struct JSTypedArray *typedArray; /* JS_CLASS_UINT8C_ARRAY..JS_CLASS_DATAVIEW */
        struct JSMapState *mapState;   /* JS_CLASS_MAP..JS_CLASS_WEAKSET */
        struct JSMapIteratorData *mapIteratorData; /* JS_CLASS_MAP_ITERATOR, JS_CLASS_SET_ITERATOR */
        struct JSArrayIteratorData *arrayIteratorData; /* JS_CLASS_ARRAY_ITERATOR, JS_CLASS_STRING_ITERATOR */
        struct JSRegExpStringIteratorData *regexpStringIteratorData; /* JS_CLASS_REGEXP_STRING_ITERATOR */
        struct JSGeneratorData *generatorData; /* JS_CLASS_GENERATOR */
        struct JSIteratorConcatData *iteratorConcatData; /* JS_CLASS_ITERATOR_CONCAT */
        struct JSIteratorHelperData *iteratorHelperData; /* JS_CLASS_ITERATOR_HELPER */
        struct JSIteratorWrapData *iteratorWrapData; /* JS_CLASS_ITERATOR_WRAP */
        struct JSIteratorZipData *iteratorZipData; /* JS_CLASS_ITERATOR_ZIP */
        struct JSArrayFromAsyncData *arrayFromAsyncData; /* JS_CLASS_ARRAY_FROM_ASYNC */
        struct JSProxyData *proxyData; /* JS_CLASS_PROXY */
        struct JSPromiseData *promiseData; /* JS_CLASS_PROMISE */
        struct JSPromiseFunctionData *promiseFunctionData; /* JS_CLASS_PROMISE_RESOLVE_FUNCTION, JS_CLASS_PROMISE_REJECT_FUNCTION */
        struct JSAsyncFunctionState *asyncFunctionData; /* JS_CLASS_ASYNC_FUNCTION_RESOLVE, JS_CLASS_ASYNC_FUNCTION_REJECT */
        struct JSAsyncFromSyncIteratorData *asyncFromSyncIteratorData; /* JS_CLASS_ASYNC_FROM_SYNC_ITERATOR */
        struct JSAsyncGeneratorData *asyncGeneratorData; /* JS_CLASS_ASYNC_GENERATOR */
        struct { /* JS_CLASS_BYTECODE_FUNCTION: 12/24 bytes */
            /* also used by JS_CLASS_GENERATOR_FUNCTION, JS_CLASS_ASYNC_FUNCTION and JS_CLASS_ASYNC_GENERATOR_FUNCTION */
            struct JSFunctionBytecode *functionBytecode;
            JSVarRef **variableReferences;
            JSObject *home_object; /* for 'super' access */
        } func;
        struct { /* JS_CLASS_C_FUNCTION: 12/20 bytes */
            JSContext *realm;
            JSCFunctionType cFunction;
            uint8_t length;
            uint8_t cproto;
            int16_t magic;
        } cfunc;
        /* array part for fast arrays and typed arrays */
        struct { /* JS_CLASS_ARRAY, JS_CLASS_ARGUMENTS, JS_CLASS_MAPPED_ARGUMENTS, JS_CLASS_UINT8C_ARRAY..JS_CLASS_FLOAT64_ARRAY */
            union {
                uint32_t size;          /* JS_CLASS_ARRAY */
                struct JSTypedArray *typedArray; /* JS_CLASS_UINT8C_ARRAY..JS_CLASS_FLOAT64_ARRAY */
            } u1;
            union {
                JSValue *values;        /* JS_CLASS_ARRAY, JS_CLASS_ARGUMENTS */
                JSVarRef **variableReferences;     /* JS_CLASS_MAPPED_ARGUMENTS */
                void *pointer;              /* JS_CLASS_UINT8C_ARRAY..JS_CLASS_FLOAT64_ARRAY */
                int8_t *int8Pointer;       /* JS_CLASS_INT8_ARRAY */
                uint8_t *uint8Pointer;     /* JS_CLASS_UINT8_ARRAY, JS_CLASS_UINT8C_ARRAY */
                int16_t *int16Pointer;     /* JS_CLASS_INT16_ARRAY */
                uint16_t *uint16Pointer;   /* JS_CLASS_UINT16_ARRAY */
                int32_t *int32Pointer;     /* JS_CLASS_INT32_ARRAY */
                uint32_t *uint32Pointer;   /* JS_CLASS_UINT32_ARRAY */
                int64_t *int64Pointer;     /* JS_CLASS_INT64_ARRAY */
                uint64_t *uint64Pointer;   /* JS_CLASS_UINT64_ARRAY */
                uint16_t *fp16Pointer;     /* JS_CLASS_FLOAT16_ARRAY */
                float *floatPointer;       /* JS_CLASS_FLOAT32_ARRAY */
                double *doublePointer;     /* JS_CLASS_FLOAT64_ARRAY */
            } u;
            uint32_t count; /* <= 2^31-1. 0 for a detached typed array */
        } array;    /* 12/20 bytes */
        JSRegExp regexp;    /* JS_CLASS_REGEXP: 8/16 bytes */
        JSValue objectData;    /* for JS_SetObjectData(): 8/16/16 bytes */
        JSGlobalObject globalObject;
    } u;
};

typedef struct JSMapRecord {
    JSValue key; /* JS_UNINITIALIZED if deleted */
    JSValue value;
    uint32_t hashNext; /* 0 = end, otherwise index + 1 */
} JSMapRecord;

typedef struct JSMapState {
    BOOL isWeak : 8; /* TRUE if WeakSet/WeakMap */
    uint8_t hashBits;
    JSMapRecord *records;
    int recordSize; /* allocated records */
    int recordTotal; /* including deleted records */
    int deletedRecordCount;
    uint32_t recordCountThreshold; /* count at which a hash table
                                        resize is needed */
    uint32_t *hash_table;
    uint32_t hashSize; /* = 2 ^ hash_bits */
    struct listHead iterators; /* list of JSMapIteratorData.link */
    JSWeakRefHeader weakrefHeader; /* only used if is_weak = TRUE */
} JSMapState;

typedef struct JSMapIteratorData {
    struct listHead link;
    JSValue object;
    JSIteratorKindEnum kind;
    int index; /* -1 or index of the current element in JSMapState.records */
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

static const char jsAtomInitialize[] =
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
    uint16_t index;   /* variable, argument or closure variable index */
    uint32_t atom;
    uint32_t label;
};

static inline void rsOperation(DynBuf *b, int op)
{
    ResIns r;
    memset(&r, 0, sizeof(r));
    r.op = (uint8_t)op;
    dynamicBufferPut(b, (const uint8_t *)&r, sizeof(r));
}
static inline ResIns *rsLast(DynBuf *b)
{
    static ResIns dummy;
    if (b->error || b->size < sizeof(ResIns))
        return &dummy;
    return (ResIns *)(void *)(b->buffer + b->size - sizeof(ResIns));
}
static inline void rsFlag(DynBuf *b, int v) { rsLast(b)->flag = (uint8_t)v; }
static inline void rsIndex(DynBuf *b, int v) { rsLast(b)->index = (uint16_t)v; }
static inline void rsAtom(DynBuf *b, uint32_t v) { rsLast(b)->atom = v; }
static inline void rsLabel(DynBuf *b, uint32_t v) { rsLast(b)->label = v; }

/* macros shared by the fragments, moved out of the .c files */
/* from core/runtime.c */
#define jsExpandArray(context, parray, psize, reqSize) __js_expand_array(context, (void **)(parray), sizeof(**(parray)), psize, reqSize, 1)
#define jsExpandArrayMinimum(context, parray, psize, reqSize, min_size) __js_expand_array(context, (void **)(parray), sizeof(**(parray)), psize, reqSize, min_size)
#define jsExpandArrayStatic(context, parray, psize, reqSize, staticBuffer) __js_expand_array_static(context, (void **)(parray), sizeof(**(parray)), psize, reqSize, staticBuffer)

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
    JSValue resolvingFunctions[2];
    JSValue items;
    JSValue constructor;
    JSValue mapper, thisArgument;
    JSValue iterator, nextMethod;
    JSValue array, arrayLike;
    JSValue value;  /* value returned by the last Await */
    JSValue error;  /* error propagated while closing the iterator */
    int64_t k, length;
    int state;
    BOOL mapping;
    BOOL hasIterator;
} JSArrayFromAsyncData;
#define specialEvery    0
#define specialSome     1
#define special_forEach  2
#define specialMap      3
#define specialFilter   4
#define special_TA       8
#define specialReduce       0
#define special_reduceRight  1
enum {
    ArrayFind,
    ArrayFindIndex,
    ArrayFindLast,
    ArrayFindLastIndex,
};
typedef struct JSArrayIteratorData {
    JSValue object;
    JSIteratorKindEnum kind;
    int64_t index;
} JSArrayIteratorData;

/* from builtins/iterator.c */
typedef struct JSIteratorWrapData {
    JSValue wrappedIterator;
    JSValue wrappedNext;
} JSIteratorWrapData;
typedef struct JSIteratorConcatData {
    uint32_t index, count;             // elements (not pairs!) in values[] array
    BOOL running;
    JSValue iterator, next, values[]; // array of (object, method) pairs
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
    JSValue object;
    JSValue next;
    JSValue func; // predicate (filter) or mapper (flatMap, map)
    JSValue inner; // innerValue (flatMap)
    JSValue innerNext; // innerValue next method (flatMap)
    JSValue *buffer; // buffered values (chunks, windows)
    int64_t count; // limit (drop, take) or counter (filter, map, flatMap)
    int bufferCount; // number of values in |buf|
    int buf_size; // allocated size of |buf|
    JSIteratorHelperKindEnum kind : 8;
    uint8_t executing : 1;
    uint8_t done : 1;
    uint8_t allowPartial : 1; // yield a partial final window (windows)
} JSIteratorHelperData;

/* from builtins/promise.c */
typedef struct JSPromiseData {
    JSPromiseStateEnum promiseState;
    /* 0=fulfill, 1=reject, list of JSPromiseReactionData.link */
    struct listHead promiseReactions[2];
    BOOL isHandled; /* Note: only useful to debug */
    JSValue promiseResult;
} JSPromiseData;
typedef struct JSPromiseFunctionDataResolved {
    int ref_count;
    BOOL alreadyResolved;
} JSPromiseFunctionDataResolved;
typedef struct JSPromiseFunctionData {
    JSValue promise;
    JSPromiseFunctionDataResolved *presolved;
} JSPromiseFunctionData;
typedef struct JSAsyncFromSyncIteratorData {
    JSValue syncIterator;
    JSValue nextMethod;
} JSAsyncFromSyncIteratorData;

/* from builtins/regexp.c */
typedef struct JSRegExpStringIteratorData {
    JSValue iteratingRegexp;
    JSValue iteratedString;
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
    JSContext *context;
    JSString *str;
    int length;
    int size;
    int isWideChar;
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
    JSRuntime *runtime;
    JSContext *context; /* may be NULL */
    JSPrintValueOptions options;
    JSPrintValueWrite *writeFunction;
    void *writeOpaque;
    int level;
    JSObject *printStack[JS_PRINT_MAX_DEPTH]; /* level values */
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
    JSAsyncFunctionState *functionState;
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
    JSAsyncFunctionState *functionState;
    struct listHead queue; /* list of JSAsyncGeneratorRequest.link */
} JSAsyncGeneratorData;
