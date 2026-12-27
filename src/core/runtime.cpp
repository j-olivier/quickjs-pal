/*
 * QuickJS Javascript Engine
 *
 * runtime creation and management
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

void JSRuntime::TriggerGC(size_t size)
{
    JSRuntime *runtime = this;
    BOOL forceGc;
#ifdef FORCE_GC_AT_MALLOC
    forceGc = TRUE;
#else
    forceGc = ((runtime->mallocContext.mallocState.mallocSize + size) >
                runtime->mallocGcThreshold);
#endif
    if (forceGc) {
#ifdef DUMP_GC
        printf("GC: size=%" PRIu64 "\n",
               (uint64_t)runtime->mallocContext.mallocState.mallocSize);
#endif
        runtime->RunGC();
        runtime->mallocGcThreshold = runtime->mallocContext.mallocState.mallocSize +
            (runtime->mallocContext.mallocState.mallocSize >> 1);
    }
}

void *JSRuntime::Malloc(size_t size)
{
    JSRuntime *runtime = this;
    if (unlikely(size > JS_MALLOC_MAX_SIZE))
        return NULL;
    return __js_malloc(&runtime->mallocContext, size);
}

void JSRuntime::Free(void *pointer)
{
    JSRuntime *runtime = this;
    __js_free(&runtime->mallocContext, pointer);
}

void *JSRuntime::Realloc(void *pointer, size_t size)
{
    JSRuntime *runtime = this;
    if (unlikely(size > JS_MALLOC_MAX_SIZE))
        return NULL;
    return __js_realloc(&runtime->mallocContext, pointer, size);
}

size_t JSRuntime::UsableSize(const void *pointer)
{
    JSRuntime *runtime = this;
    return __js_malloc_usable_size(&runtime->mallocContext, (const char *)pointer);
}

void *JSRuntime::Mallocz(size_t size)
{
    JSRuntime *runtime = this;
    void *pointer;
    pointer = runtime->Malloc(size);
    if (unlikely(!pointer))
        return NULL;
    return memset(pointer, 0, size);
}

/* Throw out of memory in case of error */
void *JSContext::Malloc(size_t size)
{
    JSContext *context = this;
    void *pointer;
    pointer = context->runtime->Malloc(size);
    if (unlikely(!pointer)) {
        context->ThrowOutOfMemory();
        return NULL;
    }
    return pointer;
}

/* Throw out of memory in case of error */
void *JSContext::Mallocz(size_t size)
{
    JSContext *context = this;
    void *pointer;
    pointer = context->runtime->Mallocz(size);
    if (unlikely(!pointer)) {
        context->ThrowOutOfMemory();
        return NULL;
    }
    return pointer;
}

/* Allocate 'nmemb * elem_size' bytes. Throw out of memory in case of
   error */
void *JSContext::MallocArray(size_t nmemb, size_t elementSize)
{
    JSContext *context = this;
    void *pointer;
    if (elementSize != 0 && nmemb >= ((SIZE_MAX - 4096) / elementSize))
        goto fail;
    pointer = context->runtime->Malloc(nmemb * elementSize);
    if (unlikely(!pointer)) {
    fail:
        context->ThrowOutOfMemory();
        return NULL;
    }
    return pointer;
}

/* Allocate 'nmemb * elem_size' bytes. Throw out of memory in case of
   error */
void *JSContext::MalloczArray(size_t nmemb, size_t elementSize)
{
    JSContext *context = this;
    void *pointer;
    if (elementSize != 0 && nmemb >= ((SIZE_MAX - 4096) / elementSize))
        goto fail;
    pointer = context->runtime->Mallocz(nmemb * elementSize);
    if (unlikely(!pointer)) {
    fail:
        context->ThrowOutOfMemory();
        return NULL;
    }
    return pointer;
}

void JSContext::Free(void *pointer)
{
    JSContext *context = this;
    context->runtime->Free(pointer);
}

/* Throw out of memory in case of error */
void *JSContext::Realloc(void *pointer, size_t size)
{
    JSContext *context = this;
    void *returnValue;
    returnValue = context->runtime->Realloc(pointer, size);
    if (unlikely(!returnValue && size != 0)) {
        context->ThrowOutOfMemory();
        return NULL;
    }
    return returnValue;
}

/* store extra allocated number of elements in *pslack if successful */
void *JSContext::ReallocArray(void *pointer, size_t nmemb, size_t elementSize, size_t *pslack)
{
    JSContext *context = this;
    void *returnValue;
    size_t size;
    if (elementSize != 0 && nmemb >= ((SIZE_MAX - 4096) / elementSize))
        goto fail;
    size = nmemb * elementSize;
    returnValue = context->runtime->Realloc(pointer, size);
    if (unlikely(!returnValue && size != 0)) {
    fail:
        context->ThrowOutOfMemory();
        return NULL;
    }
    if (pslack) {
        size_t new_size = context->runtime->UsableSize(returnValue);
        *pslack = (new_size > size) ? (new_size - size) / elementSize : 0;
    }
    return returnValue;
}

void *JSContext::Realloc2(void *pointer, size_t size, size_t *pslack)
{
    JSContext *context = this;
    return context->ReallocArray(pointer, size, 1, pslack);
}

size_t JSContext::UsableSize(const void *pointer)
{
    JSContext *context = this;
    return context->runtime->UsableSize(pointer);
}

/* Duplicate a bounded string. Reads exactly str.len bytes; the result is nul
   terminated. Throws out of memory in case of error. */
char *JSContext::Strdup(CString str)
{
    JSContext *context = this;
    char *pointer = (char *)context->Malloc(str.length + 1);
    if (pointer) {
        memcpy(pointer, str.p, str.length);
        pointer[str.length] = '\0';
    }
    return pointer;
}

/* public allocation API (src/quickjs.h) */
void *jsReallocateRuntime(JSRuntime *runtime, void *pointer, size_t size) { return runtime->Realloc(pointer, size); }
void *jsMalloc(JSContext *context, size_t size) { return context->Malloc(size); }
void jsFree(JSContext *context, void *pointer) { context->Free(pointer); }
void *jsReallocate(JSContext *context, void *pointer, size_t size) { return context->Realloc(pointer, size); }
size_t jsMallocUsableSize(JSContext *context, const void *pointer) { return context->UsableSize(pointer); }
void *jsRealloc2(JSContext *context, void *pointer, size_t size, size_t *pslack) { return context->Realloc2(pointer, size, pslack); }
void *jsMallocz(JSContext *context, size_t size) { return context->Mallocz(size); }

noInline int __js_expand_array_realloc(JSContext *context, void **parray,
                                               int elementSize, int *psize, int reqSize, int min_size)
{
    uint32_t new_size, size;
    size_t slack;
    void *new_array;
    size = *psize;
    new_size = maximumUint32(maximumUint32(reqSize, min_size),
                          size + (size / 2));
    if (new_size > INT32_MAX) {
        context->ThrowOutOfMemory();
        return -1;
    }
    new_array = context->ReallocArray(*parray, new_size, elementSize, &slack);
    if (!new_array)
        return -1;
    new_size += slack;
    *psize = new_size;
    *parray = new_array;
    return 0;
}

noInline int __js_expand_array_static_realloc(JSContext *context, void **parray,
                                                      int elementSize, int *psize, int reqSize,
                                                      void *staticArray)
{
    uint32_t new_size, size;
    size_t slack;
    void *new_array, *array;
    size = *psize;
    new_size = maximumUint32(reqSize, size + (size / 2));
    if (new_size > INT32_MAX) {
        context->ThrowOutOfMemory();
        return -1;
    }
    array = *parray;
    if (array == staticArray) {
        new_array = context->ReallocArray(NULL, new_size, elementSize, &slack);
        if (!new_array)
            return -1;
        memcpy(new_array, staticArray, size * elementSize);
    } else {
        new_array = context->ReallocArray(array, new_size, elementSize, &slack);
        if (!new_array)
            return -1;
    }
    new_size += slack;
    *psize = new_size;
    *parray = new_array;
    return 0;
}




static inline void jsDynamicBufferInitialize(JSContext *context, DynBuf *s)
{
    dynamicBufferInit2(s, context->runtime, (DynBufReallocFunc *)jsReallocateRuntime);
}

static void *jsReallocateBytecodeRuntime(void *opaque, void *pointer, size_t size)
{
    JSRuntime *runtime = (JSRuntime *)opaque;
    if (size > (INT32_MAX / 2)) {
        /* the bytecode cannot be larger than 2G. Leave some slack to 
           avoid some overflows. */
        return NULL;
    } else {
        return runtime->Realloc(pointer, size);
    }
}

static inline void jsDynamicBufferBytecodeInitialize(JSContext *context, DynBuf *s)
{
    dynamicBufferInit2(s, context->runtime, jsReallocateBytecodeRuntime);
}

static inline int isDigit(int c) {
    return c >= '0' && c <= '9';
}


static JSClassShortDef const jsStdClassDefinition[] = {
    { JS_ATOM_Object, NULL, NULL },                             /* JS_CLASS_OBJECT */
    { JS_ATOM_Array, jsArrayFinalizer, jsArrayMark },       /* JS_CLASS_ARRAY */
    { JS_ATOM_Error, jsObjectDataFinalizer, jsObjectDataMark }, /* JS_CLASS_ERROR */
    { JS_ATOM_Number, jsObjectDataFinalizer, jsObjectDataMark }, /* JS_CLASS_NUMBER */
    { JS_ATOM_String, jsObjectDataFinalizer, jsObjectDataMark }, /* JS_CLASS_STRING */
    { JS_ATOM_Boolean, jsObjectDataFinalizer, jsObjectDataMark }, /* JS_CLASS_BOOLEAN */
    { JS_ATOM_Symbol, jsObjectDataFinalizer, jsObjectDataMark }, /* JS_CLASS_SYMBOL */
    { JS_ATOM_Arguments, jsArrayFinalizer, jsArrayMark },   /* JS_CLASS_ARGUMENTS */
    { JS_ATOM_Arguments, jsMappedArgumentsFinalizer, jsMappedArgumentsMark }, /* JS_CLASS_MAPPED_ARGUMENTS */
    { JS_ATOM_Date, jsObjectDataFinalizer, jsObjectDataMark }, /* JS_CLASS_DATE */
    { JS_ATOM_Object, NULL, NULL },                             /* JS_CLASS_MODULE_NS */
    { JS_ATOM_Function, jsCFunctionFinalizer, jsCFunctionMark }, /* JS_CLASS_C_FUNCTION */
    { JS_ATOM_Function, jsBytecodeFunctionFinalizer, jsBytecodeFunctionMark }, /* JS_CLASS_BYTECODE_FUNCTION */
    { JS_ATOM_Function, jsBoundFunctionFinalizer, jsBoundFunctionMark }, /* JS_CLASS_BOUND_FUNCTION */
    { JS_ATOM_Function, jsCFunctionDataFinalizer, jsCFunctionDataMark }, /* JS_CLASS_C_FUNCTION_DATA */
    { JS_ATOM_GeneratorFunction, jsBytecodeFunctionFinalizer, jsBytecodeFunctionMark },  /* JS_CLASS_GENERATOR_FUNCTION */
    { JS_ATOM_ForInIterator, jsForInIteratorFinalizer, jsForInIteratorMark },      /* JS_CLASS_FOR_IN_ITERATOR */
    { JS_ATOM_RegExp, jsRegexpFinalizer, NULL },                              /* JS_CLASS_REGEXP */
    { JS_ATOM_ArrayBuffer, jsArrayBufferFinalizer, NULL },                   /* JS_CLASS_ARRAY_BUFFER */
    { JS_ATOM_SharedArrayBuffer, jsArrayBufferFinalizer, NULL },             /* JS_CLASS_SHARED_ARRAY_BUFFER */
    { JS_ATOM_Uint8ClampedArray, jsTypedArrayFinalizer, jsTypedArrayMark }, /* JS_CLASS_UINT8C_ARRAY */
    { JS_ATOM_Int8Array, jsTypedArrayFinalizer, jsTypedArrayMark },       /* JS_CLASS_INT8_ARRAY */
    { JS_ATOM_Uint8Array, jsTypedArrayFinalizer, jsTypedArrayMark },      /* JS_CLASS_UINT8_ARRAY */
    { JS_ATOM_Int16Array, jsTypedArrayFinalizer, jsTypedArrayMark },      /* JS_CLASS_INT16_ARRAY */
    { JS_ATOM_Uint16Array, jsTypedArrayFinalizer, jsTypedArrayMark },     /* JS_CLASS_UINT16_ARRAY */
    { JS_ATOM_Int32Array, jsTypedArrayFinalizer, jsTypedArrayMark },      /* JS_CLASS_INT32_ARRAY */
    { JS_ATOM_Uint32Array, jsTypedArrayFinalizer, jsTypedArrayMark },     /* JS_CLASS_UINT32_ARRAY */
    { JS_ATOM_BigInt64Array, jsTypedArrayFinalizer, jsTypedArrayMark },   /* JS_CLASS_BIG_INT64_ARRAY */
    { JS_ATOM_BigUint64Array, jsTypedArrayFinalizer, jsTypedArrayMark },  /* JS_CLASS_BIG_UINT64_ARRAY */
    { JS_ATOM_Float16Array, jsTypedArrayFinalizer, jsTypedArrayMark },    /* JS_CLASS_FLOAT16_ARRAY */
    { JS_ATOM_Float32Array, jsTypedArrayFinalizer, jsTypedArrayMark },    /* JS_CLASS_FLOAT32_ARRAY */
    { JS_ATOM_Float64Array, jsTypedArrayFinalizer, jsTypedArrayMark },    /* JS_CLASS_FLOAT64_ARRAY */
    { JS_ATOM_DataView, jsTypedArrayFinalizer, jsTypedArrayMark },        /* JS_CLASS_DATAVIEW */
    { JS_ATOM_BigInt, jsObjectDataFinalizer, jsObjectDataMark },      /* JS_CLASS_BIG_INT */
    { JS_ATOM_Map, jsMapFinalizer, jsMapMark },             /* JS_CLASS_MAP */
    { JS_ATOM_Set, jsMapFinalizer, jsMapMark },             /* JS_CLASS_SET */
    { JS_ATOM_WeakMap, jsMapFinalizer, jsMapMark },         /* JS_CLASS_WEAKMAP */
    { JS_ATOM_WeakSet, jsMapFinalizer, jsMapMark },         /* JS_CLASS_WEAKSET */
    { JS_ATOM_Iterator, NULL, NULL },                           /* JS_CLASS_ITERATOR */
    { JS_ATOM_IteratorConcat, jsIteratorConcatFinalizer, jsIteratorConcatMark }, /* JS_CLASS_ITERATOR_CONCAT */
    { JS_ATOM_IteratorHelper, jsIteratorHelperFinalizer, jsIteratorHelperMark }, /* JS_CLASS_ITERATOR_HELPER */
    { JS_ATOM_IteratorWrap, jsIteratorWrapFinalizer, jsIteratorWrapMark }, /* JS_CLASS_ITERATOR_WRAP */
    { JS_ATOM_IteratorZip, jsIteratorZipFinalizer, jsIteratorZipMark }, /* JS_CLASS_ITERATOR_ZIP */
    { JS_ATOM_ArrayFromAsync, jsArrayFromAsyncFinalizer, jsArrayFromAsyncMark }, /* JS_CLASS_ARRAY_FROM_ASYNC */
    { JS_ATOM_Map_Iterator, jsMapIteratorFinalizer, jsMapIteratorMark }, /* JS_CLASS_MAP_ITERATOR */
    { JS_ATOM_Set_Iterator, jsMapIteratorFinalizer, jsMapIteratorMark }, /* JS_CLASS_SET_ITERATOR */
    { JS_ATOM_Array_Iterator, jsArrayIteratorFinalizer, jsArrayIteratorMark }, /* JS_CLASS_ARRAY_ITERATOR */
    { JS_ATOM_String_Iterator, jsArrayIteratorFinalizer, jsArrayIteratorMark }, /* JS_CLASS_STRING_ITERATOR */
    { JS_ATOM_RegExp_String_Iterator, jsRegexpStringIteratorFinalizer, jsRegexpStringIteratorMark }, /* JS_CLASS_REGEXP_STRING_ITERATOR */
    { JS_ATOM_Generator, jsGeneratorFinalizer, jsGeneratorMark }, /* JS_CLASS_GENERATOR */
    { JS_ATOM_DisposableStack, jsDisposableStackFinalizer, jsDisposableStackMark }, /* JS_CLASS_DISPOSABLE_STACK */
    { JS_ATOM_Object, jsGlobalObjectFinalizer, jsGlobalObjectMark }, /* JS_CLASS_GLOBAL_OBJECT */
    { JS_ATOM_Object, NULL, NULL }, /* JS_CLASS_RAWJSON */
};

int initializeClassRange(JSRuntime *runtime, JSClassShortDef const *tab,
                            int start, int count)
{
    JSClassDef cmS, *cm = &cmS;
    int i, class_id;

    for(i = 0; i < count; i++) {
        class_id = i + start;
        memset(cm, 0, sizeof(*cm));
        cm->finalizer = tab[i].finalizer;
        cm->gc_mark = tab[i].gc_mark;
        if (runtime->NewClass1(class_id, cm, tab[i].class_name) < 0)
            return -1;
    }
    return 0;
}

/* fixed native stack cost of one more nested JS call: call-frame data
   (args, locals, operand stack) now comes from call_stack_buf, not
   the native stack, so js_check_stack_overflow() no longer needs a
   size tied to that data; this bounds call depth instead. */
#define JS_CALL_STACK_OVERHEAD sizeof(JSStackFrame)

/* Take 'size' bytes from the runtime's call stack buffer (see
   JS_SetRuntimeStack()). Returns NULL if not enough room is left.
   The caller must give the memory back in LIFO order, by setting
   rt->call_stack_top back to the returned pointer. */
void *JSRuntime::CallStackAlloc(size_t size)
{
    JSRuntime *runtime = this;
    uint8_t *p = runtime->callStackTop;
    if (unlikely(size > (size_t)(runtime->callStackBufferEnd - p)))
        return NULL;
    runtime->callStackTop = p + size;
    return p;
}

JSRuntime *JS_NewRuntime2(const JSMallocFunctions *mf, void *opaque, JSPal *pal)
{
    JSRuntime *runtime;
    JSMallocState ms;

    memset(&ms, 0, sizeof(ms));
    ms.pal = pal;
    ms.opaque = opaque;
    ms.mallocLimit = -1;

    /* rt not created yet; use resolved_pal here, not &rt->pal. */
    runtime = (JSRuntime *)mf->jsMalloc(&ms, sizeof(JSRuntime));
    if (!runtime)
        return NULL;
    memset(runtime, 0, sizeof(*runtime));
    runtime->vmOpt = 1;  /* the register VM runs every function it can convert */
    jsMallocInitialize(&runtime->mallocContext);
    runtime->mallocContext.mf = *mf;
    runtime->mallocContext.mallocState = ms;
    runtime->pal = pal;
    runtime->mallocGcThreshold = 256 * 1024;

    initializeListHead(&runtime->contextList);
    initializeListHead(&runtime->gcObjectList);
    initializeListHead(&runtime->gcZeroReferenceCountList);
    runtime->gcPhase = JSGCPhaseEnum::JS_GC_PHASE_NONE;
    initializeListHead(&runtime->weakrefList);

#ifdef DUMP_LEAKS
    initializeListHead(&runtime->stringList);
#endif
    initializeListHead(&runtime->jobList);

    if (runtime->InitAtoms())
        goto fail;

    /* create the object, array and function classes */
    if (initializeClassRange(runtime, jsStdClassDefinition, JS_CLASS_OBJECT,
                         countof(jsStdClassDefinition)) < 0)
        goto fail;
    runtime->classArray[JS_CLASS_ARGUMENTS].exotic = &jsArgumentsExoticMethods;
    runtime->classArray[JS_CLASS_MAPPED_ARGUMENTS].exotic = &jsArgumentsExoticMethods;
    runtime->classArray[JS_CLASS_STRING].exotic = &jsStringExoticMethods;
    runtime->classArray[JS_CLASS_MODULE_NS].exotic = &jsModuleNanosecondsExoticMethods;

    runtime->classArray[JS_CLASS_C_FUNCTION].call = jsCallCFunction;
    runtime->classArray[JS_CLASS_C_FUNCTION_DATA].call = jsCFunctionDataCall;
    runtime->classArray[JS_CLASS_BOUND_FUNCTION].call = jsCallBoundFunction;
    runtime->classArray[JS_CLASS_GENERATOR_FUNCTION].call = jsGeneratorFunctionCall;
    if (initializeShapeHash(runtime))
        goto fail;

    runtime->stackSize = JS_DEFAULT_STACK_SIZE;
    runtime->UpdateStackTop();

    /* set up the default call stack buffer; can be changed later
       with JS_SetRuntimeStack() */
    runtime->SetRuntimeStack(NULL, 0);
    if (!runtime->callStackBuffer)
        goto fail;

    runtime->current_exception = JS_UNINITIALIZED;

    return runtime;
 fail:
    runtime->FreeRuntime();
    return NULL;
}

JSPal *JSRuntime::GetRuntimePal()
{
    JSRuntime *runtime = this;
    return runtime->pal;
}

void *JSRuntime::GetRuntimeOpaque()
{
    JSRuntime *runtime = this;
    return runtime->userOpaque;
}

void JSRuntime::SetRuntimeOpaque(void *opaque)
{
    JSRuntime *runtime = this;
    runtime->userOpaque = opaque;
}

/* default memory allocation functions with memory limitation */
static size_t jsDefinitionMallocUsableSize(JSMallocState *s, const void *pointer)
{
    return jspal_malloc_usable_size((JSPal *)s->opaque, pointer);
}

/* JSValue stores heap pointers in JS_NAN_BOX_TAG_SHIFT bits */
static inline BOOL jsPointerFitsJsvalue(const void *pointer)
{
#ifdef JS_PTR64
    return ((uintptr_t)pointer >> JS_NAN_BOX_TAG_SHIFT) == 0;
#else
    return TRUE;
#endif
}

static void *jsDefinitionMalloc(JSMallocState *s, size_t size)
{
    void *pointer;

    /* Do not allocate zero bytes: behavior is platform dependent */
    assert(size != 0);

    if (unlikely(size > s->mallocLimit || s->mallocSize > s->mallocLimit - size))
        return NULL;

    pointer = jspal_malloc((JSPal *)s->opaque, size);
    if (!pointer)
        return NULL;
    if (unlikely(!jsPointerFitsJsvalue(pointer))) {
        jspal_free((JSPal *)s->opaque, pointer);
        return NULL;
    }

    s->mallocCount++;
    s->mallocSize += jsDefinitionMallocUsableSize(s, pointer) + MALLOC_OVERHEAD;
    return pointer;
}

static void jsDefinitionFree(JSMallocState *s, void *pointer)
{
    if (!pointer)
        return;

    s->mallocCount--;
    s->mallocSize -= jsDefinitionMallocUsableSize(s, pointer) + MALLOC_OVERHEAD;
    jspal_free((JSPal *)s->opaque, pointer);
}

static void *jsDefinitionReallocate(JSMallocState *s, void *pointer, size_t size)
{
    size_t old_size;

    if (!pointer) {
        if (size == 0)
            return NULL;
        return jsDefinitionMalloc(s, size);
    }
    old_size = jsDefinitionMallocUsableSize(s, pointer);
    if (size == 0) {
        s->mallocCount--;
        s->mallocSize -= old_size + MALLOC_OVERHEAD;
        jspal_free((JSPal *)s->opaque, pointer);
        return NULL;
    }
    if (size > old_size && (size - old_size > s->mallocLimit ||
                            s->mallocSize > s->mallocLimit - (size - old_size)))
        return NULL;

    pointer = jspal_realloc((JSPal *)s->opaque, pointer, size);
    if (!pointer)
        return NULL;
    if (unlikely(!jsPointerFitsJsvalue(pointer))) {
        /* the block moved out of the pointer range of JSValue: move
           it again (the old block is already released) */
        void *ptr1 = jspal_malloc((JSPal *)s->opaque, size);
        assert(ptr1 && jsPointerFitsJsvalue(ptr1));
        memcpy(ptr1, pointer, size < old_size ? size : old_size);
        jspal_free((JSPal *)s->opaque, pointer);
        pointer = ptr1;
    }

    s->mallocSize += jsDefinitionMallocUsableSize(s, pointer) - old_size;
    return pointer;
}

static const JSMallocFunctions definitionMallocFunctions = {
    jsDefinitionMalloc,
    jsDefinitionFree,
    jsDefinitionReallocate,
    jsDefinitionMallocUsableSize,
};

JSRuntime *JS_NewRuntime(void)
{
    return JS_NewRuntime2(&definitionMallocFunctions, NULL, NULL);
}

void JSRuntime::SetMemoryLimit(size_t limit)
{
    JSRuntime *runtime = this;
    runtime->mallocContext.mallocState.mallocLimit = limit;
}

/* use -1 to disable automatic GC */
void JSRuntime::SetGCThreshold(size_t gcThreshold)
{
    JSRuntime *runtime = this;
    runtime->mallocGcThreshold = gcThreshold;
}

void JSRuntime::SetInterruptHandler(JSInterruptHandler *cb, void *opaque)
{
    JSRuntime *runtime = this;
    runtime->interruptHandler = cb;
    runtime->interruptOpaque = opaque;
}

void JSContext::SetLocaleCallbacks(const JSLocaleCallbacks *callbacks)
{
    JSContext *context = this;
    context->localeCallbacks = callbacks;
}

void JSContext::SetContextValue(int index, JSValue value)
{
    JSContext *context = this;
    if (index >= 0 && index < JS_CONTEXT_VALUE_COUNT) {
        context->FreeValue(context->userValues[index]);
        context->userValues[index] = value;
    } else {
        context->FreeValue(value);
    }
}

JSValue JSContext::GetContextValue(int index)
{
    JSContext *context = this;
    if (index >= 0 && index < JS_CONTEXT_VALUE_COUNT)
        return context->DupValue(context->userValues[index]);
    return JS_UNDEFINED;
}

void JSRuntime::SetCanBlock(BOOL canBlock)
{
    JSRuntime *runtime = this;
    runtime->canBlock = canBlock;
}

void JSRuntime::SetSharedArrayBufferFunctions(const JSSharedArrayBufferFunctions *frame)
{
    JSRuntime *runtime = this;
    runtime->sharedArrayBufferFunctions = *frame;
}

void JSRuntime::SetStripInfo(int flags)
{
    JSRuntime *runtime = this;
    runtime->stripFlags = flags;
}

int JSRuntime::GetStripInfo()
{
    JSRuntime *runtime = this;
    return runtime->stripFlags;
}

int JS_EnqueueJob2(JSContext *context, JSJobFunc *jobFunction,
                          int argumentCount, JSValueConst *argumentValues, BOOL noException)
{
    JSRuntime *runtime = context->runtime;
    JSJobEntry *e;
    int i;

    if (noException)
        e = (JSJobEntry *)context->runtime->Malloc(sizeof(*e) + argumentCount * sizeof(JSValue));
    else
        e = (JSJobEntry *)context->Malloc(sizeof(*e) + argumentCount * sizeof(JSValue));
    if (!e)
        return -1;
    e->realm = context->DupContext();
    e->jobFunction = jobFunction;
    e->argumentCount = argumentCount;
    for(i = 0; i < argumentCount; i++) {
        e->argumentValues[i] = context->DupValue(argumentValues[i]);
    }
    listAddTail(&e->link, &runtime->jobList);
    return 0;
}

/* return 0 if OK, < 0 if exception */
int JS_EnqueueJob(JSContext *context, JSJobFunc *jobFunction,
                  int argumentCount, JSValueConst *argumentValues)
{
    return JS_EnqueueJob2(context, jobFunction, argumentCount, argumentValues, FALSE);
}

BOOL JSRuntime::IsJobPending()
{
    JSRuntime *runtime = this;
    return !listEmpty(&runtime->jobList);
}

/* return < 0 if exception, 0 if no job pending, 1 if a job was
   executed successfully. The context of the job is stored in '*pctx'
   if pctx != NULL. It may be NULL if the context was already
   destroyed or if no job was pending. The 'pctx' parameter is now
   absolete. */
int JSRuntime::ExecutePendingJob(JSContext **pctx)
{
    JSRuntime *runtime = this;
    JSContext *context;
    JSJobEntry *e;
    JSValue result;
    int i, returnValue;

    if (listEmpty(&runtime->jobList)) {
        if (pctx)
            *pctx = NULL;
        return 0;
    }

    /* get the first pending job and execute it */
    e = listEntry(runtime->jobList.next, JSJobEntry, link);
    listDel(&e->link);
    context = e->realm;
    result = e->jobFunction(context, e->argumentCount, (JSValueConst *)e->argumentValues);
    for(i = 0; i < e->argumentCount; i++)
        context->FreeValue(e->argumentValues[i]);
    if (JS_IsException(result))
        returnValue = -1;
    else
        returnValue = 1;
    context->FreeValue(result);
    context->Free(e);
    if (pctx) {
        if (jsRegisterCode(context)->ref_count > 1)
            *pctx = context;
        else
            *pctx = NULL;
    }
    JS_FreeContext(context);
    return returnValue;
}

static inline uint32_t atomGetFree(const JSAtomStruct *p)
{
    return (uintptr_t)p >> 1;
}


static inline JSAtomStruct *atomSetFree(uint32_t v)
{
    return (JSAtomStruct *)(((uintptr_t)v << 1) | 1);
}

/* Note: the string contents are uninitialized */
JSString *JSRuntime::AllocString(int max_len, int isWideChar)
{
    JSRuntime *runtime = this;
    JSString *str;
    str = (JSString *)runtime->Malloc(jsFlexSize(sizeof(JSString) + 1 - isWideChar, max_len, isWideChar ? 2 : 1));
    if (unlikely(!str))
        return NULL;
    jsRegisterCode(str)->ref_count = 1;
    str->isWideChar = isWideChar;
    str->length = max_len;
    str->atomType = 0;
    str->hash = 0;          /* optional but costless */
    str->hashNext = 0;     /* optional */
#ifdef DUMP_LEAKS
    listAddTail(&str->link, &runtime->stringList);
#endif
    return str;
}

JSString *jsAllocateString(JSContext *context, int max_len, int isWideChar)
{
    JSString *p;
    p = context->runtime->AllocString(max_len, isWideChar);
    if (unlikely(!p)) {
        context->ThrowOutOfMemory();
        return NULL;
    }
    return p;
}

/* same as JS_FreeValueRT() but faster */
inline void JSRuntime::FreeString(JSString *str)
{
    JSRuntime *runtime = this;
    if (--jsRegisterCode(str)->ref_count <= 0) {
        if (str->atomType) {
            runtime->FreeAtomStruct(str);
        } else {
#ifdef DUMP_LEAKS
            listDel(&str->link);
#endif
            runtime->Free(str);
        }
    }
}

void JSRuntime::SetRuntimeInfo(const char *s)
{
    JSRuntime *runtime = this;
    if (runtime)
        runtime->runtimeInfo = s;
}

void JSRuntime::FreeRuntime()
{
    JSRuntime *runtime = this;
    struct listHead *el, *el1;
    int i;

    runtime->FreeValue(runtime->current_exception);

    listForEachSafe(el, el1, &runtime->jobList) {
        JSJobEntry *e = listEntry(el, JSJobEntry, link);
        for(i = 0; i < e->argumentCount; i++)
            runtime->FreeValue(e->argumentValues[i]);
        JS_FreeContext(e->realm);
        runtime->Free(e);
    }
    initializeListHead(&runtime->jobList);
    runtime->AtomicsFreeWaiters();

    /* don't remove the weak objects to avoid create new jobs with
       FinalizationRegistry */
    runtime->RunGCInternal(FALSE);

#ifdef DUMP_LEAKS
    /* leaking objects */
    {
        BOOL headerDone;
        JSGCObjectHeader *p;
        int count;

        /* remove the internal refcounts to display only the object
           referenced externally */
        listForEach(el, &runtime->gcObjectList) {
            p = listEntry(el, JSGCObjectHeader, link);
            jsRegisterCode(p)->mark = 0;
        }
        gcDecref(runtime);

        headerDone = FALSE;
        listForEach(el, &runtime->gcObjectList) {
            p = listEntry(el, JSGCObjectHeader, link);
            if (jsRegisterCode(p)->ref_count != 0) {
                if (!headerDone) {
                    printf("Object leaks:\n");
                    runtime->DumpObjectHeader();
                    headerDone = TRUE;
                }
                runtime->DumpGCObject(p);
            }
        }

        count = 0;
        listForEach(el, &runtime->gcObjectList) {
            p = listEntry(el, JSGCObjectHeader, link);
            if (jsRegisterCode(p)->ref_count == 0) {
                count++;
            }
        }
        if (count != 0)
            printf("Secondary object leaks: %d\n", count);
    }
#endif
    assert(listEmpty(&runtime->gcObjectList));
    assert(listEmpty(&runtime->weakrefList));

    /* free the classes */
    for(i = 0; i < runtime->class_count; i++) {
        JSClass *cl = &runtime->classArray[i];
        if (cl->class_id != 0) {
            runtime->FreeAtom(cl->class_name);
        }
    }
    runtime->Free(runtime->classArray);

#ifdef DUMP_LEAKS
    /* only the atoms defined in JS_InitAtoms() should be left */
    {
        BOOL headerDone = FALSE;

        for(i = 0; i < runtime->atomSize; i++) {
            JSAtomStruct *p = runtime->atomArray[i];
            if (!atomIsFree(p) /* && p->str*/) {
                if (i >= JS_ATOM_END || jsRegisterCode(p)->ref_count != 1) {
                    if (!headerDone) {
                        headerDone = TRUE;
                        if (runtime->runtimeInfo) {
                            printf("%s:1: atom leakage:", runtime->runtimeInfo);
                        } else {
                            printf("Atom leaks:\n"
                                   "    %6s %6s %s\n",
                                   "ID", "REFCNT", "NAME");
                        }
                    }
                    if (runtime->runtimeInfo) {
                        printf(" ");
                    } else {
                        printf("    %6u %6u ", i, jsRegisterCode(p)->ref_count);
                    }
                    switch (p->atomType) {
                    case JS_ATOM_TYPE_STRING:
                        runtime->DumpString(p);
                        break;
                    case JS_ATOM_TYPE_GLOBAL_SYMBOL:
                        printf("Symbol.for(");
                        runtime->DumpString(p);
                        printf(")");
                        break;
                    case JS_ATOM_TYPE_SYMBOL:
                        if (p->hash != JS_ATOM_HASH_PRIVATE) {
                            printf("Symbol(");
                            runtime->DumpString(p);
                            printf(")");
                        } else {
                            printf("Private(");
                            runtime->DumpString(p);
                            printf(")");
                        }
                        break;
                    }
                    if (runtime->runtimeInfo) {
                        printf(":%u", jsRegisterCode(p)->ref_count);
                    } else {
                        printf("\n");
                    }
                }
            }
        }
        if (runtime->runtimeInfo && headerDone)
            printf("\n");
    }
#endif

    /* free the atoms */
    for(i = 0; i < runtime->atomSize; i++) {
        JSAtomStruct *p = runtime->atomArray[i];
        if (!atomIsFree(p)) {
#ifdef DUMP_LEAKS
            listDel(&p->link);
#endif
            runtime->Free(p);
        }
    }
    runtime->Free(runtime->atomArray);
    runtime->Free(runtime->atomHash);
    runtime->Free(runtime->shapeHash);
    if (runtime->callStackBufferOwned)
        runtime->Free(runtime->callStackBuffer);
#ifdef DUMP_LEAKS
    if (!listEmpty(&runtime->stringList)) {
        if (runtime->runtimeInfo) {
            printf("%s:1: string leakage:", runtime->runtimeInfo);
        } else {
            printf("String leaks:\n"
                   "    %6s %s\n",
                   "REFCNT", "VALUE");
        }
        listForEachSafe(el, el1, &runtime->stringList) {
            JSString *str = listEntry(el, JSString, link);
            if (runtime->runtimeInfo) {
                printf(" ");
            } else {
                printf("    %6u ", jsRegisterCode(str)->ref_count);
            }
            runtime->DumpString(str);
            if (runtime->runtimeInfo) {
                printf(":%u", jsRegisterCode(str)->ref_count);
            } else {
                printf("\n");
            }
            listDel(&str->link);
            runtime->Free(str);
        }
        if (runtime->runtimeInfo)
            printf("\n");
    }
    {
        JSMallocState *s = &runtime->mallocContext.mallocState;
        if (s->mallocCount > 1) {
            if (runtime->runtimeInfo)
                printf("%s:1: ", runtime->runtimeInfo);
            printf("Memory leak: %" PRIu64 " bytes lost in %" PRIu64 " block%s\n",
                   (uint64_t)(s->mallocSize - sizeof(JSRuntime)),
                   (uint64_t)(s->mallocCount - 1), &"s"[s->mallocCount == 2]);
        }
    }
#endif

    {
        JSMallocState ms = runtime->mallocContext.mallocState;
        runtime->mallocContext.mf.jsFree(&ms, runtime);
    }
}

JSContext *JSRuntime::NewContextRaw()
{
    JSRuntime *runtime = this;
    JSContext *context;
    int i;

    context = (JSContext *)runtime->Mallocz(sizeof(JSContext));
    if (!context)
        return NULL;
    jsRegisterCode(context)->ref_count = 1;
    addGcObject(runtime, &context->header, JS_GC_OBJ_TYPE_JS_CONTEXT);

    context->classPrototype = (JSValue *)runtime->Malloc(jsArraySize(runtime->class_count, sizeof(context->classPrototype[0])));
    if (!context->classPrototype) {
        runtime->Free(context);
        return NULL;
    }
    context->runtime = runtime;
    listAddTail(&context->link, &runtime->contextList);
    for(i = 0; i < runtime->class_count; i++)
        context->classPrototype[i] = JS_NULL;
    context->arrayConstructor = JS_NULL;
    context->iteratorConstructor = JS_NULL;
    context->regexpConstructor = JS_NULL;
    context->promiseConstructor = JS_NULL;
    for(i = 0; i < JS_CONTEXT_VALUE_COUNT; i++)
        context->userValues[i] = JS_NULL;
    initializeListHead(&context->loadedModules);

    if (JS_AddIntrinsicBasicObjects(context)) {
        JS_FreeContext(context);
        return NULL;
    }
    return context;
}

JSContext *JSRuntime::NewContext()
{
    JSRuntime *runtime = this;
    JSContext *context;

    context = runtime->NewContextRaw();
    if (!context)
        return NULL;

    if (context->AddIntrinsicBaseObjects() ||
        context->AddIntrinsicDate() ||
        context->AddIntrinsicEval() ||
        context->AddIntrinsicStringNormalize() ||
        context->AddIntrinsicRegExp() ||
        context->AddIntrinsicJSON() ||
        context->AddIntrinsicProxy() ||
        context->AddIntrinsicMapSet() ||
        context->AddIntrinsicTypedArrays() ||
        context->AddIntrinsicPromise() ||
        context->AddIntrinsicWeakRef()) {
        JS_FreeContext(context);
        return NULL;
    }
    return context;
}

void *JSContext::GetContextOpaque()
{
    JSContext *context = this;
    return context->userOpaque;
}

void JSContext::SetContextOpaque(void *opaque)
{
    JSContext *context = this;
    context->userOpaque = opaque;
}


void JSContext::SetClassProto(JSClassID class_id, JSValue object)
{
    JSContext *context = this;
    JSRuntime *runtime = context->runtime;
    assert(class_id < runtime->class_count);
    set_value(context, &context->classPrototype[class_id], object);
}

JSValue JSContext::GetClassProto(JSClassID class_id)
{
    JSContext *context = this;
    JSRuntime *runtime = context->runtime;
    assert(class_id < runtime->class_count);
    return context->DupValue(context->classPrototype[class_id]);
}

enum class JSFreeModuleEnum {
    JS_FREE_MODULE_ALL,
    JS_FREE_MODULE_NOT_RESOLVED,
};

/* XXX: would be more efficient with separate module lists */
static void jsFreeModules(JSContext *context, JSFreeModuleEnum flag)
{
    struct listHead *el, *el1;
    listForEachSafe(el, el1, &context->loadedModules) {
        JSModuleDef *m = listEntry(el, JSModuleDef, link);
        if (flag == JSFreeModuleEnum::JS_FREE_MODULE_ALL ||
            (flag == JSFreeModuleEnum::JS_FREE_MODULE_NOT_RESOLVED && !m->resolved)) {
            /* warning: the module may be referenced elsewhere. It
               could be simpler to use an array instead of a list for
               'ctx->loaded_modules' */
            listDel(&m->link);
            m->link.prev = NULL;
            m->link.next = NULL;
            context->FreeValue(JS_MKPTR(JS_TAG_MODULE, m));
        }
    }
}

JSContext *JSContext::DupContext()
{
    JSContext *context = this;
    jsRegisterCode(context)->ref_count++;
    return context;
}

/* used by the GC */
void JSRuntime::MarkContext(JSContext *context, JS_MarkFunc *markFunction)
{
    JSRuntime *runtime = this;
    int i;
    struct listHead *el;

    listForEach(el, &context->loadedModules) {
        JSModuleDef *m = listEntry(el, JSModuleDef, link);
        runtime->MarkValue(JS_MKPTR(JS_TAG_MODULE, m), markFunction);
    }

    runtime->MarkValue(context->globalObject, markFunction);
    runtime->MarkValue(context->globalVariableObject, markFunction);

    runtime->MarkValue(context->throwTypeError, markFunction);
    runtime->MarkValue(context->evalObject, markFunction);

    runtime->MarkValue(context->arrayPrototypeValues, markFunction);
    for(i = 0; i < JS_CONTEXT_VALUE_COUNT; i++) {
        runtime->MarkValue(context->userValues[i], markFunction);
    }
    for(i = 0; i < JS_NATIVE_ERROR_COUNT; i++) {
        runtime->MarkValue(context->nativeErrorPrototype[i], markFunction);
    }
    for(i = 0; i < runtime->class_count; i++) {
        runtime->MarkValue(context->classPrototype[i], markFunction);
    }
    runtime->MarkValue(context->iteratorConstructor, markFunction);
    runtime->MarkValue(context->asyncIteratorPrototype, markFunction);
    runtime->MarkValue(context->promiseConstructor, markFunction);
    runtime->MarkValue(context->arrayConstructor, markFunction);
    runtime->MarkValue(context->regexpConstructor, markFunction);
    runtime->MarkValue(context->functionConstructor, markFunction);
    runtime->MarkValue(context->functionPrototype, markFunction);

    if (context->arrayShape)
        markFunction(runtime, &context->arrayShape->header);

    if (context->argumentsShape)
        markFunction(runtime, &context->argumentsShape->header);

    if (context->mappedArgumentsShape)
        markFunction(runtime, &context->mappedArgumentsShape->header);

    if (context->regexpShape)
        markFunction(runtime, &context->regexpShape->header);

    if (context->regexpResultShape)
        markFunction(runtime, &context->regexpResultShape->header);
}

void JS_FreeContext(JSContext *context)
{
    JSRuntime *runtime = context->runtime;
    int i;

    if (--jsRegisterCode(context)->ref_count > 0)
        return;
    assert(jsRegisterCode(context)->ref_count == 0);

#ifdef DUMP_ATOMS
    context->runtime->DumpAtoms();
#endif
#ifdef DUMP_SHAPES
    context->runtime->DumpShapes();
#endif
#ifdef DUMP_OBJECTS
    {
        struct listHead *el;
        JSGCObjectHeader *p;
        printf("JSObjects: {\n");
        context->runtime->DumpObjectHeader();
        listForEach(el, &runtime->gcObjectList) {
            p = listEntry(el, JSGCObjectHeader, link);
            runtime->DumpGCObject(p);
        }
        printf("}\n");
    }
#endif
#ifdef DUMP_MEM
    {
        JSMemoryUsage stats;
        runtime->ComputeMemoryUsage(&stats);
        JS_DumpMemoryUsage(&runtime->pal, &stats, runtime);
    }
#endif

    jsFreeModules(context, JSFreeModuleEnum::JS_FREE_MODULE_ALL);

    context->FreeValue(context->globalObject);
    context->FreeValue(context->globalVariableObject);

    context->FreeValue(context->throwTypeError);
    context->FreeValue(context->evalObject);

    context->FreeValue(context->arrayPrototypeValues);
    for(i = 0; i < JS_CONTEXT_VALUE_COUNT; i++) {
        context->FreeValue(context->userValues[i]);
    }
    for(i = 0; i < JS_NATIVE_ERROR_COUNT; i++) {
        context->FreeValue(context->nativeErrorPrototype[i]);
    }
    for(i = 0; i < runtime->class_count; i++) {
        context->FreeValue(context->classPrototype[i]);
    }
    runtime->Free(context->classPrototype);
    context->FreeValue(context->iteratorConstructor);
    context->FreeValue(context->asyncIteratorPrototype);
    context->FreeValue(context->promiseConstructor);
    context->FreeValue(context->arrayConstructor);
    context->FreeValue(context->regexpConstructor);
    context->FreeValue(context->functionConstructor);
    context->FreeValue(context->functionPrototype);

    context->runtime->FreeShapeNull(context->arrayShape);
    context->runtime->FreeShapeNull(context->argumentsShape);
    context->runtime->FreeShapeNull(context->mappedArgumentsShape);
    context->runtime->FreeShapeNull(context->regexpShape);
    context->runtime->FreeShapeNull(context->regexpResultShape);

    listDel(&context->link);
    removeGcObject(&context->header);
    context->runtime->Free(context);
}

JSRuntime *JSContext::GetRuntime()
{
    JSContext *context = this;
    return context->runtime;
}

static void updateStackLimit(JSRuntime *runtime)
{
    if (runtime->stackSize == 0) {
        runtime->stackLimit = 0; /* no limit */
    } else {
        runtime->stackLimit = runtime->stack_top - runtime->stackSize;
    }
}

void JSRuntime::SetMaxStackSize(size_t stackSize)
{
    JSRuntime *runtime = this;
    runtime->stackSize = stackSize;
    updateStackLimit(runtime);
}

void JSRuntime::UpdateStackTop()
{
    JSRuntime *runtime = this;
    runtime->stack_top = jsGetStackPointer();
    updateStackLimit(runtime);
}

void JSRuntime::SetRuntimeStack(void *buffer, size_t size)
{
    JSRuntime *runtime = this;
    if (runtime->callStackBufferOwned)
        runtime->Free(runtime->callStackBuffer);
    if (!buffer) {
        if (size == 0)
            size = JS_DEFAULT_VM_STACK_SIZE;
        buffer = runtime->Malloc(size);
        if (!buffer) {
            runtime->callStackBuffer = NULL;
            runtime->callStackTop = NULL;
            runtime->callStackBufferEnd = NULL;
            runtime->callStackBufferOwned = FALSE;
            return;
        }
        runtime->callStackBufferOwned = TRUE;
    } else {
        runtime->callStackBufferOwned = FALSE;
    }
    runtime->callStackBuffer = (uint8_t *)buffer;
    /* frames are 16-byte multiples: keep the whole region 16-byte aligned */
    runtime->callStackTop = (uint8_t *)(((uintptr_t)buffer + 15) & ~(uintptr_t)15);
    runtime->callStackBufferEnd = (uint8_t *)(((uintptr_t)buffer + size) & ~(uintptr_t)15);
    if (runtime->callStackTop > runtime->callStackBufferEnd)
        runtime->callStackTop = runtime->callStackBufferEnd;
}

