/*
 * QuickJS Javascript Engine
 *
 * runtime creation and management
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

static void js_trigger_gc(JSRuntime *rt, size_t size)
{
    BOOL force_gc;
#ifdef FORCE_GC_AT_MALLOC
    force_gc = TRUE;
#else
    force_gc = ((rt->malloc_ctx.malloc_state.malloc_size + size) >
                rt->malloc_gc_threshold);
#endif
    if (force_gc) {
#ifdef DUMP_GC
        printf("GC: size=%" PRIu64 "\n",
               (uint64_t)rt->malloc_ctx.malloc_state.malloc_size);
#endif
        rt->RunGC();
        rt->malloc_gc_threshold = rt->malloc_ctx.malloc_state.malloc_size +
            (rt->malloc_ctx.malloc_state.malloc_size >> 1);
    }
}

void *JSRuntime::Malloc(size_t size)
{
    JSRuntime *rt = this;
    if (unlikely(size > JS_MALLOC_MAX_SIZE))
        return NULL;
    return __js_malloc(&rt->malloc_ctx, size);
}

void JSRuntime::Free(void *ptr)
{
    JSRuntime *rt = this;
    __js_free(&rt->malloc_ctx, ptr);
}

void *JSRuntime::Realloc(void *ptr, size_t size)
{
    JSRuntime *rt = this;
    if (unlikely(size > JS_MALLOC_MAX_SIZE))
        return NULL;
    return __js_realloc(&rt->malloc_ctx, ptr, size);
}

size_t JSRuntime::UsableSize(const void *ptr)
{
    JSRuntime *rt = this;
    return __js_malloc_usable_size(&rt->malloc_ctx, (const char *)ptr);
}

void *JSRuntime::Mallocz(size_t size)
{
    JSRuntime *rt = this;
    void *ptr;
    ptr = rt->Malloc(size);
    if (unlikely(!ptr))
        return NULL;
    return memset(ptr, 0, size);
}

/* Throw out of memory in case of error */
void *JSContext::Malloc(size_t size)
{
    JSContext *ctx = this;
    void *ptr;
    ptr = ctx->rt->Malloc(size);
    if (unlikely(!ptr)) {
        ctx->ThrowOutOfMemory();
        return NULL;
    }
    return ptr;
}

/* Throw out of memory in case of error */
void *JSContext::Mallocz(size_t size)
{
    JSContext *ctx = this;
    void *ptr;
    ptr = ctx->rt->Mallocz(size);
    if (unlikely(!ptr)) {
        ctx->ThrowOutOfMemory();
        return NULL;
    }
    return ptr;
}

/* Allocate 'nmemb * elem_size' bytes. Throw out of memory in case of
   error */
void *JSContext::MallocArray(size_t nmemb, size_t elem_size)
{
    JSContext *ctx = this;
    void *ptr;
    if (elem_size != 0 && nmemb >= ((SIZE_MAX - 4096) / elem_size))
        goto fail;
    ptr = ctx->rt->Malloc(nmemb * elem_size);
    if (unlikely(!ptr)) {
    fail:
        ctx->ThrowOutOfMemory();
        return NULL;
    }
    return ptr;
}

/* Allocate 'nmemb * elem_size' bytes. Throw out of memory in case of
   error */
void *JSContext::MalloczArray(size_t nmemb, size_t elem_size)
{
    JSContext *ctx = this;
    void *ptr;
    if (elem_size != 0 && nmemb >= ((SIZE_MAX - 4096) / elem_size))
        goto fail;
    ptr = ctx->rt->Mallocz(nmemb * elem_size);
    if (unlikely(!ptr)) {
    fail:
        ctx->ThrowOutOfMemory();
        return NULL;
    }
    return ptr;
}

void JSContext::Free(void *ptr)
{
    JSContext *ctx = this;
    ctx->rt->Free(ptr);
}

/* Throw out of memory in case of error */
void *JSContext::Realloc(void *ptr, size_t size)
{
    JSContext *ctx = this;
    void *ret;
    ret = ctx->rt->Realloc(ptr, size);
    if (unlikely(!ret && size != 0)) {
        ctx->ThrowOutOfMemory();
        return NULL;
    }
    return ret;
}

/* store extra allocated number of elements in *pslack if successful */
void *JSContext::ReallocArray(void *ptr, size_t nmemb, size_t elem_size, size_t *pslack)
{
    JSContext *ctx = this;
    void *ret;
    size_t size;
    if (elem_size != 0 && nmemb >= ((SIZE_MAX - 4096) / elem_size))
        goto fail;
    size = nmemb * elem_size;
    ret = ctx->rt->Realloc(ptr, size);
    if (unlikely(!ret && size != 0)) {
    fail:
        ctx->ThrowOutOfMemory();
        return NULL;
    }
    if (pslack) {
        size_t new_size = ctx->rt->UsableSize(ret);
        *pslack = (new_size > size) ? (new_size - size) / elem_size : 0;
    }
    return ret;
}

void *JSContext::Realloc2(void *ptr, size_t size, size_t *pslack)
{
    JSContext *ctx = this;
    return ctx->ReallocArray(ptr, size, 1, pslack);
}

size_t JSContext::UsableSize(const void *ptr)
{
    JSContext *ctx = this;
    return ctx->rt->UsableSize(ptr);
}

/* Throw out of memory exception in case of error */
char *JSContext::Strndup(const char *s, size_t n)
{
    JSContext *ctx = this;
    char *ptr;
    ptr = (char *)ctx->Malloc(n + 1);
    if (ptr) {
        memcpy(ptr, s, n);
        ptr[n] = '\0';
    }
    return ptr;
}

char *JSContext::Strdup(const char *str)
{
    JSContext *ctx = this;
    return ctx->Strndup(str, strlen(str));
}

/* public allocation API (src/quickjs.h) */
void *js_malloc_rt(JSRuntime *rt, size_t size) { return rt->Malloc(size); }
void js_free_rt(JSRuntime *rt, void *ptr) { rt->Free(ptr); }
void *js_realloc_rt(JSRuntime *rt, void *ptr, size_t size) { return rt->Realloc(ptr, size); }
size_t js_malloc_usable_size_rt(JSRuntime *rt, const void *ptr) { return rt->UsableSize(ptr); }
void *js_mallocz_rt(JSRuntime *rt, size_t size) { return rt->Mallocz(size); }
void *js_malloc(JSContext *ctx, size_t size) { return ctx->Malloc(size); }
void js_free(JSContext *ctx, void *ptr) { ctx->Free(ptr); }
void *js_realloc(JSContext *ctx, void *ptr, size_t size) { return ctx->Realloc(ptr, size); }
size_t js_malloc_usable_size(JSContext *ctx, const void *ptr) { return ctx->UsableSize(ptr); }
void *js_realloc2(JSContext *ctx, void *ptr, size_t size, size_t *pslack) { return ctx->Realloc2(ptr, size, pslack); }
void *js_mallocz(JSContext *ctx, size_t size) { return ctx->Mallocz(size); }
char *js_strdup(JSContext *ctx, const char *str) { return ctx->Strdup(str); }
char *js_strndup(JSContext *ctx, const char *s, size_t n) { return ctx->Strndup(s, n); }

no_inline int __js_expand_array_realloc(JSContext *ctx, void **parray,
                                               int elem_size, int *psize, int req_size, int min_size)
{
    uint32_t new_size, size;
    size_t slack;
    void *new_array;
    size = *psize;
    new_size = max_uint32(max_uint32(req_size, min_size),
                          size + (size / 2));
    if (new_size > INT32_MAX) {
        ctx->ThrowOutOfMemory();
        return -1;
    }
    new_array = ctx->ReallocArray(*parray, new_size, elem_size, &slack);
    if (!new_array)
        return -1;
    new_size += slack;
    *psize = new_size;
    *parray = new_array;
    return 0;
}

no_inline int __js_expand_array_static_realloc(JSContext *ctx, void **parray,
                                                      int elem_size, int *psize, int req_size,
                                                      void *static_array)
{
    uint32_t new_size, size;
    size_t slack;
    void *new_array, *array;
    size = *psize;
    new_size = max_uint32(req_size, size + (size / 2));
    if (new_size > INT32_MAX) {
        ctx->ThrowOutOfMemory();
        return -1;
    }
    array = *parray;
    if (array == static_array) {
        new_array = ctx->ReallocArray(NULL, new_size, elem_size, &slack);
        if (!new_array)
            return -1;
        memcpy(new_array, static_array, size * elem_size);
    } else {
        new_array = ctx->ReallocArray(array, new_size, elem_size, &slack);
        if (!new_array)
            return -1;
    }
    new_size += slack;
    *psize = new_size;
    *parray = new_array;
    return 0;
}




static inline void js_dbuf_init(JSContext *ctx, DynBuf *s)
{
    dbuf_init2(s, ctx->rt, (DynBufReallocFunc *)js_realloc_rt);
}

static void *js_realloc_bytecode_rt(void *opaque, void *ptr, size_t size)
{
    JSRuntime *rt = (JSRuntime *)opaque;
    if (size > (INT32_MAX / 2)) {
        /* the bytecode cannot be larger than 2G. Leave some slack to 
           avoid some overflows. */
        return NULL;
    } else {
        return rt->Realloc(ptr, size);
    }
}

static inline void js_dbuf_bytecode_init(JSContext *ctx, DynBuf *s)
{
    dbuf_init2(s, ctx->rt, js_realloc_bytecode_rt);
}

static inline int is_digit(int c) {
    return c >= '0' && c <= '9';
}


static JSClassShortDef const js_std_class_def[] = {
    { JS_ATOM_Object, NULL, NULL },                             /* JS_CLASS_OBJECT */
    { JS_ATOM_Array, js_array_finalizer, js_array_mark },       /* JS_CLASS_ARRAY */
    { JS_ATOM_Error, js_object_data_finalizer, js_object_data_mark }, /* JS_CLASS_ERROR */
    { JS_ATOM_Number, js_object_data_finalizer, js_object_data_mark }, /* JS_CLASS_NUMBER */
    { JS_ATOM_String, js_object_data_finalizer, js_object_data_mark }, /* JS_CLASS_STRING */
    { JS_ATOM_Boolean, js_object_data_finalizer, js_object_data_mark }, /* JS_CLASS_BOOLEAN */
    { JS_ATOM_Symbol, js_object_data_finalizer, js_object_data_mark }, /* JS_CLASS_SYMBOL */
    { JS_ATOM_Arguments, js_array_finalizer, js_array_mark },   /* JS_CLASS_ARGUMENTS */
    { JS_ATOM_Arguments, js_mapped_arguments_finalizer, js_mapped_arguments_mark }, /* JS_CLASS_MAPPED_ARGUMENTS */
    { JS_ATOM_Date, js_object_data_finalizer, js_object_data_mark }, /* JS_CLASS_DATE */
    { JS_ATOM_Object, NULL, NULL },                             /* JS_CLASS_MODULE_NS */
    { JS_ATOM_Function, js_c_function_finalizer, js_c_function_mark }, /* JS_CLASS_C_FUNCTION */
    { JS_ATOM_Function, js_bytecode_function_finalizer, js_bytecode_function_mark }, /* JS_CLASS_BYTECODE_FUNCTION */
    { JS_ATOM_Function, js_bound_function_finalizer, js_bound_function_mark }, /* JS_CLASS_BOUND_FUNCTION */
    { JS_ATOM_Function, js_c_function_data_finalizer, js_c_function_data_mark }, /* JS_CLASS_C_FUNCTION_DATA */
    { JS_ATOM_GeneratorFunction, js_bytecode_function_finalizer, js_bytecode_function_mark },  /* JS_CLASS_GENERATOR_FUNCTION */
    { JS_ATOM_ForInIterator, js_for_in_iterator_finalizer, js_for_in_iterator_mark },      /* JS_CLASS_FOR_IN_ITERATOR */
    { JS_ATOM_RegExp, js_regexp_finalizer, NULL },                              /* JS_CLASS_REGEXP */
    { JS_ATOM_ArrayBuffer, js_array_buffer_finalizer, NULL },                   /* JS_CLASS_ARRAY_BUFFER */
    { JS_ATOM_SharedArrayBuffer, js_array_buffer_finalizer, NULL },             /* JS_CLASS_SHARED_ARRAY_BUFFER */
    { JS_ATOM_Uint8ClampedArray, js_typed_array_finalizer, js_typed_array_mark }, /* JS_CLASS_UINT8C_ARRAY */
    { JS_ATOM_Int8Array, js_typed_array_finalizer, js_typed_array_mark },       /* JS_CLASS_INT8_ARRAY */
    { JS_ATOM_Uint8Array, js_typed_array_finalizer, js_typed_array_mark },      /* JS_CLASS_UINT8_ARRAY */
    { JS_ATOM_Int16Array, js_typed_array_finalizer, js_typed_array_mark },      /* JS_CLASS_INT16_ARRAY */
    { JS_ATOM_Uint16Array, js_typed_array_finalizer, js_typed_array_mark },     /* JS_CLASS_UINT16_ARRAY */
    { JS_ATOM_Int32Array, js_typed_array_finalizer, js_typed_array_mark },      /* JS_CLASS_INT32_ARRAY */
    { JS_ATOM_Uint32Array, js_typed_array_finalizer, js_typed_array_mark },     /* JS_CLASS_UINT32_ARRAY */
    { JS_ATOM_BigInt64Array, js_typed_array_finalizer, js_typed_array_mark },   /* JS_CLASS_BIG_INT64_ARRAY */
    { JS_ATOM_BigUint64Array, js_typed_array_finalizer, js_typed_array_mark },  /* JS_CLASS_BIG_UINT64_ARRAY */
    { JS_ATOM_Float16Array, js_typed_array_finalizer, js_typed_array_mark },    /* JS_CLASS_FLOAT16_ARRAY */
    { JS_ATOM_Float32Array, js_typed_array_finalizer, js_typed_array_mark },    /* JS_CLASS_FLOAT32_ARRAY */
    { JS_ATOM_Float64Array, js_typed_array_finalizer, js_typed_array_mark },    /* JS_CLASS_FLOAT64_ARRAY */
    { JS_ATOM_DataView, js_typed_array_finalizer, js_typed_array_mark },        /* JS_CLASS_DATAVIEW */
    { JS_ATOM_BigInt, js_object_data_finalizer, js_object_data_mark },      /* JS_CLASS_BIG_INT */
    { JS_ATOM_Map, js_map_finalizer, js_map_mark },             /* JS_CLASS_MAP */
    { JS_ATOM_Set, js_map_finalizer, js_map_mark },             /* JS_CLASS_SET */
    { JS_ATOM_WeakMap, js_map_finalizer, js_map_mark },         /* JS_CLASS_WEAKMAP */
    { JS_ATOM_WeakSet, js_map_finalizer, js_map_mark },         /* JS_CLASS_WEAKSET */
    { JS_ATOM_Iterator, NULL, NULL },                           /* JS_CLASS_ITERATOR */
    { JS_ATOM_IteratorConcat, js_iterator_concat_finalizer, js_iterator_concat_mark }, /* JS_CLASS_ITERATOR_CONCAT */
    { JS_ATOM_IteratorHelper, js_iterator_helper_finalizer, js_iterator_helper_mark }, /* JS_CLASS_ITERATOR_HELPER */
    { JS_ATOM_IteratorWrap, js_iterator_wrap_finalizer, js_iterator_wrap_mark }, /* JS_CLASS_ITERATOR_WRAP */
    { JS_ATOM_IteratorZip, js_iterator_zip_finalizer, js_iterator_zip_mark }, /* JS_CLASS_ITERATOR_ZIP */
    { JS_ATOM_ArrayFromAsync, js_array_from_async_finalizer, js_array_from_async_mark }, /* JS_CLASS_ARRAY_FROM_ASYNC */
    { JS_ATOM_Map_Iterator, js_map_iterator_finalizer, js_map_iterator_mark }, /* JS_CLASS_MAP_ITERATOR */
    { JS_ATOM_Set_Iterator, js_map_iterator_finalizer, js_map_iterator_mark }, /* JS_CLASS_SET_ITERATOR */
    { JS_ATOM_Array_Iterator, js_array_iterator_finalizer, js_array_iterator_mark }, /* JS_CLASS_ARRAY_ITERATOR */
    { JS_ATOM_String_Iterator, js_array_iterator_finalizer, js_array_iterator_mark }, /* JS_CLASS_STRING_ITERATOR */
    { JS_ATOM_RegExp_String_Iterator, js_regexp_string_iterator_finalizer, js_regexp_string_iterator_mark }, /* JS_CLASS_REGEXP_STRING_ITERATOR */
    { JS_ATOM_Generator, js_generator_finalizer, js_generator_mark }, /* JS_CLASS_GENERATOR */
    { JS_ATOM_DisposableStack, js_disposable_stack_finalizer, js_disposable_stack_mark }, /* JS_CLASS_DISPOSABLE_STACK */
    { JS_ATOM_Object, js_global_object_finalizer, js_global_object_mark }, /* JS_CLASS_GLOBAL_OBJECT */
    { JS_ATOM_Object, NULL, NULL }, /* JS_CLASS_RAWJSON */
};

int init_class_range(JSRuntime *rt, JSClassShortDef const *tab,
                            int start, int count)
{
    JSClassDef cm_s, *cm = &cm_s;
    int i, class_id;

    for(i = 0; i < count; i++) {
        class_id = i + start;
        memset(cm, 0, sizeof(*cm));
        cm->finalizer = tab[i].finalizer;
        cm->gc_mark = tab[i].gc_mark;
        if (rt->NewClass1(class_id, cm, tab[i].class_name) < 0)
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
static void *js_call_stack_alloc(JSRuntime *rt, size_t size)
{
    uint8_t *p = rt->call_stack_top;
    if (unlikely(size > (size_t)(rt->call_stack_buf_end - p)))
        return NULL;
    rt->call_stack_top = p + size;
    return p;
}

JSRuntime *JS_NewRuntime2(const JSMallocFunctions *mf, void *opaque, JSPal *pal)
{
    JSRuntime *rt;
    JSMallocState ms;

    memset(&ms, 0, sizeof(ms));
    ms.pal = pal;
    ms.opaque = opaque;
    ms.malloc_limit = -1;

    /* rt not created yet; use resolved_pal here, not &rt->pal. */
    rt = (JSRuntime *)mf->js_malloc(&ms, sizeof(JSRuntime));
    if (!rt)
        return NULL;
    memset(rt, 0, sizeof(*rt));
    js_malloc_init(&rt->malloc_ctx);
    rt->malloc_ctx.mf = *mf;
    rt->malloc_ctx.malloc_state = ms;
    rt->pal = pal;
    rt->malloc_gc_threshold = 256 * 1024;

    init_list_head(&rt->context_list);
    init_list_head(&rt->gc_obj_list);
    init_list_head(&rt->gc_zero_ref_count_list);
    rt->gc_phase = JSGCPhaseEnum::JS_GC_PHASE_NONE;
    init_list_head(&rt->weakref_list);

#ifdef DUMP_LEAKS
    init_list_head(&rt->string_list);
#endif
    init_list_head(&rt->job_list);

    if (rt->InitAtoms())
        goto fail;

    /* create the object, array and function classes */
    if (init_class_range(rt, js_std_class_def, JS_CLASS_OBJECT,
                         countof(js_std_class_def)) < 0)
        goto fail;
    rt->class_array[JS_CLASS_ARGUMENTS].exotic = &js_arguments_exotic_methods;
    rt->class_array[JS_CLASS_MAPPED_ARGUMENTS].exotic = &js_arguments_exotic_methods;
    rt->class_array[JS_CLASS_STRING].exotic = &js_string_exotic_methods;
    rt->class_array[JS_CLASS_MODULE_NS].exotic = &js_module_ns_exotic_methods;

    rt->class_array[JS_CLASS_C_FUNCTION].call = js_call_c_function;
    rt->class_array[JS_CLASS_C_FUNCTION_DATA].call = js_c_function_data_call;
    rt->class_array[JS_CLASS_BOUND_FUNCTION].call = js_call_bound_function;
    rt->class_array[JS_CLASS_GENERATOR_FUNCTION].call = js_generator_function_call;
    if (init_shape_hash(rt))
        goto fail;

    rt->stack_size = JS_DEFAULT_STACK_SIZE;
    rt->UpdateStackTop();

    /* set up the default call stack buffer; can be changed later
       with JS_SetRuntimeStack() */
    rt->SetRuntimeStack(NULL, 0);
    if (!rt->call_stack_buf)
        goto fail;

    rt->current_exception = JS_UNINITIALIZED;

    return rt;
 fail:
    rt->FreeRuntime();
    return NULL;
}

JSPal *JSRuntime::GetRuntimePal()
{
    JSRuntime *rt = this;
    return rt->pal;
}

void *JSRuntime::GetRuntimeOpaque()
{
    JSRuntime *rt = this;
    return rt->user_opaque;
}

void JSRuntime::SetRuntimeOpaque(void *opaque)
{
    JSRuntime *rt = this;
    rt->user_opaque = opaque;
}

/* default memory allocation functions with memory limitation */
static size_t js_def_malloc_usable_size(JSMallocState *s, const void *ptr)
{
    return jspal_malloc_usable_size((JSPal *)s->opaque, ptr);
}

/* JSValue stores heap pointers in JS_NAN_BOX_TAG_SHIFT bits */
static inline BOOL js_ptr_fits_jsvalue(const void *ptr)
{
#ifdef JS_PTR64
    return ((uintptr_t)ptr >> JS_NAN_BOX_TAG_SHIFT) == 0;
#else
    return TRUE;
#endif
}

static void *js_def_malloc(JSMallocState *s, size_t size)
{
    void *ptr;

    /* Do not allocate zero bytes: behavior is platform dependent */
    assert(size != 0);

    if (unlikely(size > s->malloc_limit || s->malloc_size > s->malloc_limit - size))
        return NULL;

    ptr = jspal_malloc((JSPal *)s->opaque, size);
    if (!ptr)
        return NULL;
    if (unlikely(!js_ptr_fits_jsvalue(ptr))) {
        jspal_free((JSPal *)s->opaque, ptr);
        return NULL;
    }

    s->malloc_count++;
    s->malloc_size += js_def_malloc_usable_size(s, ptr) + MALLOC_OVERHEAD;
    return ptr;
}

static void js_def_free(JSMallocState *s, void *ptr)
{
    if (!ptr)
        return;

    s->malloc_count--;
    s->malloc_size -= js_def_malloc_usable_size(s, ptr) + MALLOC_OVERHEAD;
    jspal_free((JSPal *)s->opaque, ptr);
}

static void *js_def_realloc(JSMallocState *s, void *ptr, size_t size)
{
    size_t old_size;

    if (!ptr) {
        if (size == 0)
            return NULL;
        return js_def_malloc(s, size);
    }
    old_size = js_def_malloc_usable_size(s, ptr);
    if (size == 0) {
        s->malloc_count--;
        s->malloc_size -= old_size + MALLOC_OVERHEAD;
        jspal_free((JSPal *)s->opaque, ptr);
        return NULL;
    }
    if (size > old_size && (size - old_size > s->malloc_limit ||
                            s->malloc_size > s->malloc_limit - (size - old_size)))
        return NULL;

    ptr = jspal_realloc((JSPal *)s->opaque, ptr, size);
    if (!ptr)
        return NULL;
    if (unlikely(!js_ptr_fits_jsvalue(ptr))) {
        /* the block moved out of the pointer range of JSValue: move
           it again (the old block is already released) */
        void *ptr1 = jspal_malloc((JSPal *)s->opaque, size);
        assert(ptr1 && js_ptr_fits_jsvalue(ptr1));
        memcpy(ptr1, ptr, size < old_size ? size : old_size);
        jspal_free((JSPal *)s->opaque, ptr);
        ptr = ptr1;
    }

    s->malloc_size += js_def_malloc_usable_size(s, ptr) - old_size;
    return ptr;
}

static const JSMallocFunctions def_malloc_funcs = {
    js_def_malloc,
    js_def_free,
    js_def_realloc,
    js_def_malloc_usable_size,
};

JSRuntime *JS_NewRuntime(void)
{
    return JS_NewRuntime2(&def_malloc_funcs, NULL, NULL);
}

void JSRuntime::SetMemoryLimit(size_t limit)
{
    JSRuntime *rt = this;
    rt->malloc_ctx.malloc_state.malloc_limit = limit;
}

/* use -1 to disable automatic GC */
void JSRuntime::SetGCThreshold(size_t gc_threshold)
{
    JSRuntime *rt = this;
    rt->malloc_gc_threshold = gc_threshold;
}

void JSRuntime::SetInterruptHandler(JSInterruptHandler *cb, void *opaque)
{
    JSRuntime *rt = this;
    rt->interrupt_handler = cb;
    rt->interrupt_opaque = opaque;
}

void JSContext::SetLocaleCallbacks(const JSLocaleCallbacks *callbacks)
{
    JSContext *ctx = this;
    ctx->locale_callbacks = callbacks;
}

void JSContext::SetContextValue(int idx, JSValue val)
{
    JSContext *ctx = this;
    if (idx >= 0 && idx < JS_CONTEXT_VALUE_COUNT) {
        ctx->FreeValue(ctx->user_values[idx]);
        ctx->user_values[idx] = val;
    } else {
        ctx->FreeValue(val);
    }
}

JSValue JSContext::GetContextValue(int idx)
{
    JSContext *ctx = this;
    if (idx >= 0 && idx < JS_CONTEXT_VALUE_COUNT)
        return ctx->DupValue(ctx->user_values[idx]);
    return JS_UNDEFINED;
}

void JSRuntime::SetCanBlock(BOOL can_block)
{
    JSRuntime *rt = this;
    rt->can_block = can_block;
}

void JSRuntime::SetSharedArrayBufferFunctions(const JSSharedArrayBufferFunctions *sf)
{
    JSRuntime *rt = this;
    rt->sab_funcs = *sf;
}

void JSRuntime::SetStripInfo(int flags)
{
    JSRuntime *rt = this;
    rt->strip_flags = flags;
}

int JSRuntime::GetStripInfo()
{
    JSRuntime *rt = this;
    return rt->strip_flags;
}

int JS_EnqueueJob2(JSContext *ctx, JSJobFunc *job_func,
                          int argc, JSValueConst *argv, BOOL no_exception)
{
    JSRuntime *rt = ctx->rt;
    JSJobEntry *e;
    int i;

    if (no_exception)
        e = (JSJobEntry *)ctx->rt->Malloc(sizeof(*e) + argc * sizeof(JSValue));
    else
        e = (JSJobEntry *)ctx->Malloc(sizeof(*e) + argc * sizeof(JSValue));
    if (!e)
        return -1;
    e->realm = ctx->DupContext();
    e->job_func = job_func;
    e->argc = argc;
    for(i = 0; i < argc; i++) {
        e->argv[i] = ctx->DupValue(argv[i]);
    }
    list_add_tail(&e->link, &rt->job_list);
    return 0;
}

/* return 0 if OK, < 0 if exception */
int JS_EnqueueJob(JSContext *ctx, JSJobFunc *job_func,
                  int argc, JSValueConst *argv)
{
    return JS_EnqueueJob2(ctx, job_func, argc, argv, FALSE);
}

BOOL JSRuntime::IsJobPending()
{
    JSRuntime *rt = this;
    return !list_empty(&rt->job_list);
}

/* return < 0 if exception, 0 if no job pending, 1 if a job was
   executed successfully. The context of the job is stored in '*pctx'
   if pctx != NULL. It may be NULL if the context was already
   destroyed or if no job was pending. The 'pctx' parameter is now
   absolete. */
int JSRuntime::ExecutePendingJob(JSContext **pctx)
{
    JSRuntime *rt = this;
    JSContext *ctx;
    JSJobEntry *e;
    JSValue res;
    int i, ret;

    if (list_empty(&rt->job_list)) {
        if (pctx)
            *pctx = NULL;
        return 0;
    }

    /* get the first pending job and execute it */
    e = list_entry(rt->job_list.next, JSJobEntry, link);
    list_del(&e->link);
    ctx = e->realm;
    res = e->job_func(ctx, e->argc, (JSValueConst *)e->argv);
    for(i = 0; i < e->argc; i++)
        ctx->FreeValue(e->argv[i]);
    if (JS_IsException(res))
        ret = -1;
    else
        ret = 1;
    ctx->FreeValue(res);
    ctx->Free(e);
    if (pctx) {
        if (js_rc(ctx)->ref_count > 1)
            *pctx = ctx;
        else
            *pctx = NULL;
    }
    JS_FreeContext(ctx);
    return ret;
}

static inline uint32_t atom_get_free(const JSAtomStruct *p)
{
    return (uintptr_t)p >> 1;
}


static inline JSAtomStruct *atom_set_free(uint32_t v)
{
    return (JSAtomStruct *)(((uintptr_t)v << 1) | 1);
}

/* Note: the string contents are uninitialized */
static JSString *js_alloc_string_rt(JSRuntime *rt, int max_len, int is_wide_char)
{
    JSString *str;
    str = (JSString *)rt->Malloc(js_flex_size(sizeof(JSString) + 1 - is_wide_char, max_len, is_wide_char ? 2 : 1));
    if (unlikely(!str))
        return NULL;
    js_rc(str)->ref_count = 1;
    str->is_wide_char = is_wide_char;
    str->len = max_len;
    str->atom_type = 0;
    str->hash = 0;          /* optional but costless */
    str->hash_next = 0;     /* optional */
#ifdef DUMP_LEAKS
    list_add_tail(&str->link, &rt->string_list);
#endif
    return str;
}

JSString *js_alloc_string(JSContext *ctx, int max_len, int is_wide_char)
{
    JSString *p;
    p = js_alloc_string_rt(ctx->rt, max_len, is_wide_char);
    if (unlikely(!p)) {
        ctx->ThrowOutOfMemory();
        return NULL;
    }
    return p;
}

/* same as JS_FreeValueRT() but faster */
static inline void js_free_string(JSRuntime *rt, JSString *str)
{
    if (--js_rc(str)->ref_count <= 0) {
        if (str->atom_type) {
            rt->FreeAtomStruct(str);
        } else {
#ifdef DUMP_LEAKS
            list_del(&str->link);
#endif
            rt->Free(str);
        }
    }
}

void JSRuntime::SetRuntimeInfo(const char *s)
{
    JSRuntime *rt = this;
    if (rt)
        rt->rt_info = s;
}

void JSRuntime::FreeRuntime()
{
    JSRuntime *rt = this;
    struct list_head *el, *el1;
    int i;

    rt->FreeValue(rt->current_exception);

    list_for_each_safe(el, el1, &rt->job_list) {
        JSJobEntry *e = list_entry(el, JSJobEntry, link);
        for(i = 0; i < e->argc; i++)
            rt->FreeValue(e->argv[i]);
        JS_FreeContext(e->realm);
        rt->Free(e);
    }
    init_list_head(&rt->job_list);
    js_atomics_free_waiters(rt);

    /* don't remove the weak objects to avoid create new jobs with
       FinalizationRegistry */
    rt->RunGCInternal(FALSE);

#ifdef DUMP_LEAKS
    /* leaking objects */
    {
        BOOL header_done;
        JSGCObjectHeader *p;
        int count;

        /* remove the internal refcounts to display only the object
           referenced externally */
        list_for_each(el, &rt->gc_obj_list) {
            p = list_entry(el, JSGCObjectHeader, link);
            js_rc(p)->mark = 0;
        }
        gc_decref(rt);

        header_done = FALSE;
        list_for_each(el, &rt->gc_obj_list) {
            p = list_entry(el, JSGCObjectHeader, link);
            if (js_rc(p)->ref_count != 0) {
                if (!header_done) {
                    printf("Object leaks:\n");
                    rt->DumpObjectHeader();
                    header_done = TRUE;
                }
                rt->DumpGCObject(p);
            }
        }

        count = 0;
        list_for_each(el, &rt->gc_obj_list) {
            p = list_entry(el, JSGCObjectHeader, link);
            if (js_rc(p)->ref_count == 0) {
                count++;
            }
        }
        if (count != 0)
            printf("Secondary object leaks: %d\n", count);
    }
#endif
    assert(list_empty(&rt->gc_obj_list));
    assert(list_empty(&rt->weakref_list));

    /* free the classes */
    for(i = 0; i < rt->class_count; i++) {
        JSClass *cl = &rt->class_array[i];
        if (cl->class_id != 0) {
            rt->FreeAtom(cl->class_name);
        }
    }
    rt->Free(rt->class_array);

#ifdef DUMP_LEAKS
    /* only the atoms defined in JS_InitAtoms() should be left */
    {
        BOOL header_done = FALSE;

        for(i = 0; i < rt->atom_size; i++) {
            JSAtomStruct *p = rt->atom_array[i];
            if (!atom_is_free(p) /* && p->str*/) {
                if (i >= JS_ATOM_END || js_rc(p)->ref_count != 1) {
                    if (!header_done) {
                        header_done = TRUE;
                        if (rt->rt_info) {
                            printf("%s:1: atom leakage:", rt->rt_info);
                        } else {
                            printf("Atom leaks:\n"
                                   "    %6s %6s %s\n",
                                   "ID", "REFCNT", "NAME");
                        }
                    }
                    if (rt->rt_info) {
                        printf(" ");
                    } else {
                        printf("    %6u %6u ", i, js_rc(p)->ref_count);
                    }
                    switch (p->atom_type) {
                    case JS_ATOM_TYPE_STRING:
                        rt->DumpString(p);
                        break;
                    case JS_ATOM_TYPE_GLOBAL_SYMBOL:
                        printf("Symbol.for(");
                        rt->DumpString(p);
                        printf(")");
                        break;
                    case JS_ATOM_TYPE_SYMBOL:
                        if (p->hash != JS_ATOM_HASH_PRIVATE) {
                            printf("Symbol(");
                            rt->DumpString(p);
                            printf(")");
                        } else {
                            printf("Private(");
                            rt->DumpString(p);
                            printf(")");
                        }
                        break;
                    }
                    if (rt->rt_info) {
                        printf(":%u", js_rc(p)->ref_count);
                    } else {
                        printf("\n");
                    }
                }
            }
        }
        if (rt->rt_info && header_done)
            printf("\n");
    }
#endif

    /* free the atoms */
    for(i = 0; i < rt->atom_size; i++) {
        JSAtomStruct *p = rt->atom_array[i];
        if (!atom_is_free(p)) {
#ifdef DUMP_LEAKS
            list_del(&p->link);
#endif
            rt->Free(p);
        }
    }
    rt->Free(rt->atom_array);
    rt->Free(rt->atom_hash);
    rt->Free(rt->shape_hash);
    if (rt->call_stack_buf_owned)
        rt->Free(rt->call_stack_buf);
#ifdef DUMP_LEAKS
    if (!list_empty(&rt->string_list)) {
        if (rt->rt_info) {
            printf("%s:1: string leakage:", rt->rt_info);
        } else {
            printf("String leaks:\n"
                   "    %6s %s\n",
                   "REFCNT", "VALUE");
        }
        list_for_each_safe(el, el1, &rt->string_list) {
            JSString *str = list_entry(el, JSString, link);
            if (rt->rt_info) {
                printf(" ");
            } else {
                printf("    %6u ", js_rc(str)->ref_count);
            }
            rt->DumpString(str);
            if (rt->rt_info) {
                printf(":%u", js_rc(str)->ref_count);
            } else {
                printf("\n");
            }
            list_del(&str->link);
            rt->Free(str);
        }
        if (rt->rt_info)
            printf("\n");
    }
    {
        JSMallocState *s = &rt->malloc_ctx.malloc_state;
        if (s->malloc_count > 1) {
            if (rt->rt_info)
                printf("%s:1: ", rt->rt_info);
            printf("Memory leak: %" PRIu64 " bytes lost in %" PRIu64 " block%s\n",
                   (uint64_t)(s->malloc_size - sizeof(JSRuntime)),
                   (uint64_t)(s->malloc_count - 1), &"s"[s->malloc_count == 2]);
        }
    }
#endif

    {
        JSMallocState ms = rt->malloc_ctx.malloc_state;
        rt->malloc_ctx.mf.js_free(&ms, rt);
    }
}

JSContext *JSRuntime::NewContextRaw()
{
    JSRuntime *rt = this;
    JSContext *ctx;
    int i;

    ctx = (JSContext *)rt->Mallocz(sizeof(JSContext));
    if (!ctx)
        return NULL;
    js_rc(ctx)->ref_count = 1;
    add_gc_object(rt, &ctx->header, JS_GC_OBJ_TYPE_JS_CONTEXT);

    ctx->class_proto = (JSValue *)rt->Malloc(js_array_size(rt->class_count, sizeof(ctx->class_proto[0])));
    if (!ctx->class_proto) {
        rt->Free(ctx);
        return NULL;
    }
    ctx->rt = rt;
    list_add_tail(&ctx->link, &rt->context_list);
    for(i = 0; i < rt->class_count; i++)
        ctx->class_proto[i] = JS_NULL;
    ctx->array_ctor = JS_NULL;
    ctx->iterator_ctor = JS_NULL;
    ctx->regexp_ctor = JS_NULL;
    ctx->promise_ctor = JS_NULL;
    for(i = 0; i < JS_CONTEXT_VALUE_COUNT; i++)
        ctx->user_values[i] = JS_NULL;
    init_list_head(&ctx->loaded_modules);

    if (JS_AddIntrinsicBasicObjects(ctx)) {
        JS_FreeContext(ctx);
        return NULL;
    }
    return ctx;
}

JSContext *JSRuntime::NewContext()
{
    JSRuntime *rt = this;
    JSContext *ctx;

    ctx = rt->NewContextRaw();
    if (!ctx)
        return NULL;

    if (ctx->AddIntrinsicBaseObjects() ||
        ctx->AddIntrinsicDate() ||
        ctx->AddIntrinsicEval() ||
        ctx->AddIntrinsicStringNormalize() ||
        ctx->AddIntrinsicRegExp() ||
        ctx->AddIntrinsicJSON() ||
        ctx->AddIntrinsicProxy() ||
        ctx->AddIntrinsicMapSet() ||
        ctx->AddIntrinsicTypedArrays() ||
        ctx->AddIntrinsicPromise() ||
        ctx->AddIntrinsicWeakRef()) {
        JS_FreeContext(ctx);
        return NULL;
    }
    return ctx;
}

void *JSContext::GetContextOpaque()
{
    JSContext *ctx = this;
    return ctx->user_opaque;
}

void JSContext::SetContextOpaque(void *opaque)
{
    JSContext *ctx = this;
    ctx->user_opaque = opaque;
}


void JSContext::SetClassProto(JSClassID class_id, JSValue obj)
{
    JSContext *ctx = this;
    JSRuntime *rt = ctx->rt;
    assert(class_id < rt->class_count);
    set_value(ctx, &ctx->class_proto[class_id], obj);
}

JSValue JSContext::GetClassProto(JSClassID class_id)
{
    JSContext *ctx = this;
    JSRuntime *rt = ctx->rt;
    assert(class_id < rt->class_count);
    return ctx->DupValue(ctx->class_proto[class_id]);
}

enum class JSFreeModuleEnum {
    JS_FREE_MODULE_ALL,
    JS_FREE_MODULE_NOT_RESOLVED,
};

/* XXX: would be more efficient with separate module lists */
static void js_free_modules(JSContext *ctx, JSFreeModuleEnum flag)
{
    struct list_head *el, *el1;
    list_for_each_safe(el, el1, &ctx->loaded_modules) {
        JSModuleDef *m = list_entry(el, JSModuleDef, link);
        if (flag == JSFreeModuleEnum::JS_FREE_MODULE_ALL ||
            (flag == JSFreeModuleEnum::JS_FREE_MODULE_NOT_RESOLVED && !m->resolved)) {
            /* warning: the module may be referenced elsewhere. It
               could be simpler to use an array instead of a list for
               'ctx->loaded_modules' */
            list_del(&m->link);
            m->link.prev = NULL;
            m->link.next = NULL;
            ctx->FreeValue(JS_MKPTR(JS_TAG_MODULE, m));
        }
    }
}

JSContext *JSContext::DupContext()
{
    JSContext *ctx = this;
    js_rc(ctx)->ref_count++;
    return ctx;
}

/* used by the GC */
void JSRuntime::MarkContext(JSContext *ctx, JS_MarkFunc *mark_func)
{
    JSRuntime *rt = this;
    int i;
    struct list_head *el;

    list_for_each(el, &ctx->loaded_modules) {
        JSModuleDef *m = list_entry(el, JSModuleDef, link);
        rt->MarkValue(JS_MKPTR(JS_TAG_MODULE, m), mark_func);
    }

    rt->MarkValue(ctx->global_obj, mark_func);
    rt->MarkValue(ctx->global_var_obj, mark_func);

    rt->MarkValue(ctx->throw_type_error, mark_func);
    rt->MarkValue(ctx->eval_obj, mark_func);

    rt->MarkValue(ctx->array_proto_values, mark_func);
    for(i = 0; i < JS_CONTEXT_VALUE_COUNT; i++) {
        rt->MarkValue(ctx->user_values[i], mark_func);
    }
    for(i = 0; i < JS_NATIVE_ERROR_COUNT; i++) {
        rt->MarkValue(ctx->native_error_proto[i], mark_func);
    }
    for(i = 0; i < rt->class_count; i++) {
        rt->MarkValue(ctx->class_proto[i], mark_func);
    }
    rt->MarkValue(ctx->iterator_ctor, mark_func);
    rt->MarkValue(ctx->async_iterator_proto, mark_func);
    rt->MarkValue(ctx->promise_ctor, mark_func);
    rt->MarkValue(ctx->array_ctor, mark_func);
    rt->MarkValue(ctx->regexp_ctor, mark_func);
    rt->MarkValue(ctx->function_ctor, mark_func);
    rt->MarkValue(ctx->function_proto, mark_func);

    if (ctx->array_shape)
        mark_func(rt, &ctx->array_shape->header);

    if (ctx->arguments_shape)
        mark_func(rt, &ctx->arguments_shape->header);

    if (ctx->mapped_arguments_shape)
        mark_func(rt, &ctx->mapped_arguments_shape->header);

    if (ctx->regexp_shape)
        mark_func(rt, &ctx->regexp_shape->header);

    if (ctx->regexp_result_shape)
        mark_func(rt, &ctx->regexp_result_shape->header);
}

void JS_FreeContext(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
    int i;

    if (--js_rc(ctx)->ref_count > 0)
        return;
    assert(js_rc(ctx)->ref_count == 0);

#ifdef DUMP_ATOMS
    ctx->rt->DumpAtoms();
#endif
#ifdef DUMP_SHAPES
    ctx->rt->DumpShapes();
#endif
#ifdef DUMP_OBJECTS
    {
        struct list_head *el;
        JSGCObjectHeader *p;
        printf("JSObjects: {\n");
        ctx->rt->DumpObjectHeader();
        list_for_each(el, &rt->gc_obj_list) {
            p = list_entry(el, JSGCObjectHeader, link);
            rt->DumpGCObject(p);
        }
        printf("}\n");
    }
#endif
#ifdef DUMP_MEM
    {
        JSMemoryUsage stats;
        rt->ComputeMemoryUsage(&stats);
        JS_DumpMemoryUsage(&rt->pal, &stats, rt);
    }
#endif

    js_free_modules(ctx, JSFreeModuleEnum::JS_FREE_MODULE_ALL);

    ctx->FreeValue(ctx->global_obj);
    ctx->FreeValue(ctx->global_var_obj);

    ctx->FreeValue(ctx->throw_type_error);
    ctx->FreeValue(ctx->eval_obj);

    ctx->FreeValue(ctx->array_proto_values);
    for(i = 0; i < JS_CONTEXT_VALUE_COUNT; i++) {
        ctx->FreeValue(ctx->user_values[i]);
    }
    for(i = 0; i < JS_NATIVE_ERROR_COUNT; i++) {
        ctx->FreeValue(ctx->native_error_proto[i]);
    }
    for(i = 0; i < rt->class_count; i++) {
        ctx->FreeValue(ctx->class_proto[i]);
    }
    rt->Free(ctx->class_proto);
    ctx->FreeValue(ctx->iterator_ctor);
    ctx->FreeValue(ctx->async_iterator_proto);
    ctx->FreeValue(ctx->promise_ctor);
    ctx->FreeValue(ctx->array_ctor);
    ctx->FreeValue(ctx->regexp_ctor);
    ctx->FreeValue(ctx->function_ctor);
    ctx->FreeValue(ctx->function_proto);

    js_free_shape_null(ctx->rt, ctx->array_shape);
    js_free_shape_null(ctx->rt, ctx->arguments_shape);
    js_free_shape_null(ctx->rt, ctx->mapped_arguments_shape);
    js_free_shape_null(ctx->rt, ctx->regexp_shape);
    js_free_shape_null(ctx->rt, ctx->regexp_result_shape);

    list_del(&ctx->link);
    remove_gc_object(&ctx->header);
    ctx->rt->Free(ctx);
}

JSRuntime *JSContext::GetRuntime()
{
    JSContext *ctx = this;
    return ctx->rt;
}

static void update_stack_limit(JSRuntime *rt)
{
    if (rt->stack_size == 0) {
        rt->stack_limit = 0; /* no limit */
    } else {
        rt->stack_limit = rt->stack_top - rt->stack_size;
    }
}

void JSRuntime::SetMaxStackSize(size_t stack_size)
{
    JSRuntime *rt = this;
    rt->stack_size = stack_size;
    update_stack_limit(rt);
}

void JSRuntime::UpdateStackTop()
{
    JSRuntime *rt = this;
    rt->stack_top = js_get_stack_pointer();
    update_stack_limit(rt);
}

void JSRuntime::SetRuntimeStack(void *buf, size_t size)
{
    JSRuntime *rt = this;
    if (rt->call_stack_buf_owned)
        rt->Free(rt->call_stack_buf);
    if (!buf) {
        if (size == 0)
            size = JS_DEFAULT_VM_STACK_SIZE;
        buf = rt->Malloc(size);
        if (!buf) {
            rt->call_stack_buf = NULL;
            rt->call_stack_top = NULL;
            rt->call_stack_buf_end = NULL;
            rt->call_stack_buf_owned = FALSE;
            return;
        }
        rt->call_stack_buf_owned = TRUE;
    } else {
        rt->call_stack_buf_owned = FALSE;
    }
    rt->call_stack_buf = (uint8_t *)buf;
    rt->call_stack_top = (uint8_t *)buf;
    rt->call_stack_buf_end = (uint8_t *)buf + size;
}

