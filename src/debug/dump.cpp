/*
 * QuickJS Javascript Engine
 *
 * debugging dump helpers (atoms, strings, shapes, objects, bigint, malloc)
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* forward declarations */
static __maybe_unused void JS_DumpAtom(JSContext *context, const char *str, JSAtom atom);

void jsDumpValueWrite(void *opaque, const char *buffer, size_t length)
{
    JSRuntime *runtime = (JSRuntime *)opaque;
    printf("%.*s", (int)length, buffer);
}

__maybe_unused void printAtom(JSContext *context, JSAtom atom)
{
    JSPrintValueState ss, *s = &ss;
    memset(s, 0, sizeof(*s));
    s->runtime = context->runtime;
    s->context = context;
    s->writeFunction = jsDumpValueWrite;
    s->writeOpaque = context->runtime;
    jsPrintAtom(s, atom);
}

static __maybe_unused void JS_DumpAtom(JSContext *context, const char *str, JSAtom atom)
{
    JSRuntime* runtime = context->runtime;
    printf("%s=", str);
    printAtom(context, atom);
    printf("\n");
}

__maybe_unused void JS_DumpValue(JSContext *context, const char *str, JSValueConst value)
{
    JSRuntime* runtime = context->runtime;
    printf("%s=", str);
    context->PrintValue(jsDumpValueWrite, runtime, value, NULL);
    printf("\n");
}

__maybe_unused void JSRuntime::DumpValue(const char *str, JSValueConst value)
{
    JSRuntime *runtime = this;
    printf("%s=", str);
    runtime->PrintValue(jsDumpValueWrite, runtime, value, NULL);
    printf("\n");
}

__maybe_unused void JSRuntime::DumpObjectHeader()
{
    JSRuntime *runtime = this;
    printf("%14s %4s %4s %14s %s\n",
           "ADDRESS", "REFS", "SHRF", "PROTO", "CONTENT");
}

/* for debug only: dump an object without side effect */
__maybe_unused void JSRuntime::DumpObject(JSObject *p)
{
    JSRuntime *runtime = this;
    JSShape *shape;
    JSPrintValueOptions options;
    
    /* XXX: should encode atoms with special characters */
    shape = p->shape; /* the shape can be NULL while freeing an object */
    printf("%14p %4d ",
           (void *)p,
           jsRegisterCode(p)->ref_count);
    if (shape) {
        printf("%3d%c %14p ",
               jsRegisterCode(shape)->ref_count,
               " *"[shape->isHashed],
               (void *)shape->prototype);
    } else {
        printf("%3s  %14s ", "-", "-");
    }

    JS_PrintValueSetDefaultOptions(&options);
    options.max_depth = 1;
    options.showHidden = TRUE;
    options.rawDump = TRUE;
    runtime->PrintValue(jsDumpValueWrite, runtime, JS_MKPTR(JS_TAG_OBJECT, p), &options);

    printf("\n");
}

__maybe_unused void JSRuntime::DumpGCObject(JSGCObjectHeader *p)
{
    JSRuntime *runtime = this;
    if (jsRegisterCode(p)->gcObjectType == JS_GC_OBJ_TYPE_JS_OBJECT) {
        runtime->DumpObject((JSObject *)p);
    } else {
        printf("%14p %4d ",
               (void *)p,
               jsRegisterCode(p)->ref_count);
        switch(jsRegisterCode(p)->gcObjectType) {
        case JS_GC_OBJ_TYPE_FUNCTION_BYTECODE:
            printf("[function bytecode]");
            break;
        case JS_GC_OBJ_TYPE_SHAPE:
            printf("[shape]");
            break;
        case JS_GC_OBJ_TYPE_VAR_REF:
            printf("[var_ref]");
            break;
        case JS_GC_OBJ_TYPE_ASYNC_FUNCTION:
            printf("[async_function]");
            break;
        case JS_GC_OBJ_TYPE_JS_CONTEXT:
            printf("[js_context]");
            break;
        case JS_GC_OBJ_TYPE_MODULE:
            printf("[module]");
            break;
        default:
            printf("[unknown %d]", jsRegisterCode(p)->gcObjectType);
            break;
        }
        printf("\n");
    }
}

static __maybe_unused void JS_DumpChar(JSRuntime* runtime, int c, int sep)
{
    JSPal* fo = runtime->pal;
    if (c == sep || c == '\\') {
        fputc('\\', fo);
        fputc(c, fo);
    } else if (c >= ' ' && c <= 126) {
        fputc(c, fo);
    } else if (c == '\n') {
        fputc('\\', fo);
        fputc('n', fo);
    } else {
        fprintf(fo, "\\u%04x", c);
    }
}

__maybe_unused void JSRuntime::DumpString(const JSString *p)
{
    JSRuntime *runtime = this;
    int i, sep;

    if (p == NULL) {
        printf("<null>");
        return;
    }
    printf("%d", jsRegisterCode((void *)p)->ref_count);
    sep = (jsRegisterCode((void *)p)->ref_count == 1) ? '\"' : '\'';
    putchar(sep);
    for(i = 0; i < p->length; i++) {
        JS_DumpChar(runtime, stringGet(p, i), sep);
    }
    putchar(sep);
}

__maybe_unused void JSRuntime::DumpAtoms()
{
    JSRuntime *runtime = this;
    JSAtomStruct *p;
    int h, i;
    /* This only dumps hashed atoms, not JS_ATOM_TYPE_SYMBOL atoms */
    printf("JSAtom count=%d size=%d hash_size=%d:\n",
           runtime->atomCount, runtime->atomSize, runtime->atomHashSize);
    printf("JSAtom hash table: {\n");
    for(i = 0; i < runtime->atomHashSize; i++) {
        h = runtime->atomHash[i];
        if (h) {
            printf("  %d:", i);
            while (h) {
                p = runtime->atomArray[h];
                printf(" ");
                runtime->DumpString(p);
                h = p->hashNext;
            }
            printf("\n");
        }
    }
    printf("}\n");
    printf("JSAtom table: {\n");
    for(i = 0; i < runtime->atomSize; i++) {
        p = runtime->atomArray[i];
        if (!atomIsFree(p)) {
            printf("  %d: { %d %08x ", i, p->atomType, p->hash);
            if (!(p->length == 0 && p->isWideChar != 0))
                runtime->DumpString(p);
            printf(" %d }\n", p->hashNext);
        }
    }
    printf("}\n");
}

static __maybe_unused void jsBigintDump1(JSContext *context, const char *str,
                                           const jsLimbT *tab, int length)
{
    int i;
    JSRuntime* runtime = context->runtime;
    printf("%s: ", str);
    for(i = length - 1; i >= 0; i--) {
#if JS_LIMB_BITS == 32
        printf(" %08x", tab[i]);
#else
        printf(" %016" PRIx64, tab[i]);
#endif
    }
    printf("\n");
}

static __maybe_unused void jsBigintDump(JSContext *context, const char *str,
                                          const JSBigInt *p)
{
    jsBigintDump1(context, str, p->tab, p->length);
}

__maybe_unused void JSRuntime::MallocDumpArenas()
{
    JSRuntime *runtime = this;
    struct listHead *el;
    int blockSizeIndex;
    JSMallocContext* s = &runtime->mallocContext;

    printf("%20s %10s %10s\n", "PTR", "BLK_SIZE", "ALLOC");
    for(blockSizeIndex = 0; blockSizeIndex < JS_MALLOC_BLOCK_SIZE_COUNT; blockSizeIndex++) {
        int block_size = jsMallocBlockSizes[blockSizeIndex];
        listForEach(el, &s->arenaList[blockSizeIndex]) {
            JSMallocArena *ar = listEntry(el, JSMallocArena, link);
            printf("%20p %10u %9.1f%%\n",
                   ar, block_size,
                   (double)ar->nUsedBlocks / ar->n_blocks * 100);
        }
    }
}

__maybe_unused void JSRuntime::DumpShape(int i, JSShape *shape)
{
    JSRuntime *runtime = this;
    char atomBuffer[ATOM_GET_STR_BUF_SIZE];
    int j;

    /* XXX: should output readable class prototype */
    printf("%5d %3d%c %14p %5d %5d", i,
           jsRegisterCode(shape)->ref_count, " *"[shape->isHashed],
           (void *)shape->prototype, shape->propertySize, shape->prop_count);
    for(j = 0; j < shape->prop_count; j++) {
        printf(" %s", runtime->AtomGetStr(atomBuffer, sizeof(atomBuffer),
                                      getShapeProperty(shape)[j].atom));
    }
    printf("\n");
}

__maybe_unused void JSRuntime::DumpShapes()
{
    JSRuntime *runtime = this;
    int i;
    JSShape *shape;
    struct listHead *el;
    JSObject *p;
    JSGCObjectHeader *gp;

    printf("JSShapes: {\n");
    printf("%5s %4s %14s %5s %5s %s\n", "SLOT", "REFS", "PROTO", "SIZE", "COUNT", "PROPS");
    for(i = 0; i < runtime->shapeHashSize; i++) {
        for(shape = runtime->shapeHash[i]; shape != NULL; shape = shape->shapeHashNext) {
            runtime->DumpShape(i, shape);
            assert(shape->isHashed);
        }
    }
    /* dump non-hashed shapes */
    listForEach(el, &runtime->gcObjectList) {
        gp = listEntry(el, JSGCObjectHeader, link);
        if (jsRegisterCode(gp)->gcObjectType == JS_GC_OBJ_TYPE_JS_OBJECT) {
            p = (JSObject *)gp;
            if (!p->shape->isHashed) {
                runtime->DumpShape(-1, p->shape);
            }
        }
    }
    printf("}\n");
}
