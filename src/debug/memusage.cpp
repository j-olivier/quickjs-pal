/*
 * QuickJS Javascript Engine
 *
 * memory usage
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* Compute memory used by various object types */
/* XXX: poor man's approach to handling multiply referenced objects */
typedef struct JSMemoryUsage_helper {
    double memoryUsedCount;
    double stringCount;
    double str_size;
    int64_t jsFunctionCount;
    double jsFunctionSize;
    int64_t jsFunctionCodeSize;
    int64_t jsFunctionPc2lineCount;
    int64_t jsFunctionPc2lineSize;
} JSMemoryUsage_helper;

static void computeValueSize(JSValueConst value, JSMemoryUsage_helper *hp);

static void computeJsstringSize(JSString *str, JSMemoryUsage_helper *hp)
{
    if (!str->atomType) {  /* atoms are handled separately */
        double sReferenceCount = jsRegisterCode(str)->ref_count;
        hp->stringCount += 1 / sReferenceCount;
        hp->str_size += ((sizeof(*str) + (str->length << str->isWideChar) +
                          1 - str->isWideChar) / sReferenceCount);
    }
}

static void computeBytecodeSize(JSFunctionBytecode *b, JSMemoryUsage_helper *hp)
{
    int memoryUsedCount, jsFunctionSize, i;

    memoryUsedCount = 0;
    jsFunctionSize = offsetof(JSFunctionBytecode, debug);
    if (b->vardefs) {
        jsFunctionSize += (b->arg_count + b->variableCount) * sizeof(*b->vardefs);
    }
    if (b->constantPool) {
        jsFunctionSize += b->constantPoolCount * sizeof(*b->constantPool);
        for (i = 0; i < b->constantPoolCount; i++) {
            JSValueConst value = b->constantPool[i];
            computeValueSize(value, hp);
        }
    }
    if (b->closureVariable) {
        jsFunctionSize += b->closureVariableCount * sizeof(*b->closureVariable);
    }
    if (!b->readOnlyBytecode && b->byteCodeBuffer) {
        hp->jsFunctionCodeSize += b->byteCodeLength;
    }
    if (b->hasDebug) {
        jsFunctionSize += sizeof(*b) - offsetof(JSFunctionBytecode, debug);
        if (b->debug.source) {
            memoryUsedCount++;
            jsFunctionSize += b->debug.sourceLength + 1;
        }
        if (b->debug.pc2lineLength) {
            memoryUsedCount++;
            hp->jsFunctionPc2lineCount += 1;
            hp->jsFunctionPc2lineSize += b->debug.pc2lineLength;
        }
    }
    hp->jsFunctionSize += jsFunctionSize;
    hp->jsFunctionCount += 1;
    hp->memoryUsedCount += memoryUsedCount;
}

static void computeValueSize(JSValueConst value, JSMemoryUsage_helper *hp)
{
    switch(value.tag()) {
    case JS_TAG_STRING:
        computeJsstringSize(JS_VALUE_GET_STRING(value), hp);
        break;
    case JS_TAG_BIG_INT:
        /* should track JSBigInt usage */
        break;
    }
}

void JSRuntime::ComputeMemoryUsage(JSMemoryUsage *s)
{
    JSRuntime *runtime = this;
    struct listHead *el, *el1;
    int i;
    JSMemoryUsage_helper memory = { 0 }, *hp = &memory;

    memset(s, 0, sizeof(*s));
    s->mallocCount = runtime->mallocContext.mallocState.mallocCount;
    s->mallocSize = runtime->mallocContext.mallocState.mallocSize;
    s->mallocLimit = runtime->mallocContext.mallocState.mallocLimit;

    s->memoryUsedCount = 2; /* rt + rt->class_array */
    s->memoryUsedSize = sizeof(JSRuntime) + sizeof(JSValue) * runtime->class_count;

    listForEach(el, &runtime->contextList) {
        JSContext *context = listEntry(el, JSContext, link);
        JSShape *shape = context->arrayShape;
        s->memoryUsedCount += 2; /* ctx + ctx->class_proto */
        s->memoryUsedSize += sizeof(JSContext) +
            sizeof(JSValue) * runtime->class_count;
        s->binaryObjectCount += context->binaryObjectCount;
        s->binaryObjectSize += context->binaryObjectSize;

        /* the hashed shapes are counted separately */
        if (shape && !shape->isHashed) {
            int hashSize = shape->propertyHashMask + 1;
            s->shapeCount++;
            s->shapeSize += getShapeSize(hashSize, shape->propertySize);
        }
        listForEach(el1, &context->loadedModules) {
            JSModuleDef *m = listEntry(el1, JSModuleDef, link);
            s->memoryUsedCount += 1;
            s->memoryUsedSize += sizeof(*m);
            if (m->reqModuleEntries) {
                s->memoryUsedCount += 1;
                s->memoryUsedSize += m->reqModuleEntriesCount * sizeof(*m->reqModuleEntries);
            }
            if (m->exportEntries) {
                s->memoryUsedCount += 1;
                s->memoryUsedSize += m->exportEntriesCount * sizeof(*m->exportEntries);
                for (i = 0; i < m->exportEntriesCount; i++) {
                    JSExportEntry *me = &m->exportEntries[i];
                    if (me->exportType == JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL && me->u.local.variableReference) {
                        /* potential multiple count */
                        s->memoryUsedCount += 1;
                        computeValueSize(me->u.local.variableReference->value, hp);
                    }
                }
            }
            if (m->starExportEntries) {
                s->memoryUsedCount += 1;
                s->memoryUsedSize += m->starExportEntriesCount * sizeof(*m->starExportEntries);
            }
            if (m->importEntries) {
                s->memoryUsedCount += 1;
                s->memoryUsedSize += m->importEntriesCount * sizeof(*m->importEntries);
            }
            computeValueSize(m->moduleNanoseconds, hp);
            computeValueSize(m->functionObject, hp);
        }
    }

    listForEach(el, &runtime->gcObjectList) {
        JSGCObjectHeader *gp = listEntry(el, JSGCObjectHeader, link);
        JSObject *p;
        JSShape *shape;
        JSShapeProperty *shapeProperty;

        /* XXX: could count the other GC object types too */
        if (jsRegisterCode(gp)->gcObjectType == JS_GC_OBJ_TYPE_FUNCTION_BYTECODE) {
            computeBytecodeSize((JSFunctionBytecode *)gp, hp);
            continue;
        } else if (jsRegisterCode(gp)->gcObjectType != JS_GC_OBJ_TYPE_JS_OBJECT) {
            continue;
        }
        p = (JSObject *)gp;
        shape = p->shape;
        s->objectCount++;
        if (p->property) {
            s->memoryUsedCount++;
            s->propertySize += shape->propertySize * sizeof(*p->property);
            s->prop_count += shape->prop_count;
            shapeProperty = getShapeProperty(shape);
            for(i = 0; i < shape->prop_count; i++) {
                JSProperty *propertySlot = &p->property[i];
                if (shapeProperty->atom != JS_ATOM_NULL && !(shapeProperty->flags & JS_PROP_TMASK)) {
                    computeValueSize(propertySlot->u.value, hp);
                }
                shapeProperty++;
            }
        }
        /* the hashed shapes are counted separately */
        if (!shape->isHashed) {
            int hashSize = shape->propertyHashMask + 1;
            s->shapeCount++;
            s->shapeSize += getShapeSize(hashSize, shape->propertySize);
        }

        switch(p->class_id) {
        case JS_CLASS_ARRAY:             /* u.array | length */
        case JS_CLASS_ARGUMENTS:         /* u.array | length */
            s->array_count++;
            if (p->fastArray) {
                s->fastArrayCount++;
                if (p->u.array.u.values) {
                    s->memoryUsedCount++;
                    s->memoryUsedSize += p->u.array.count *
                        sizeof(*p->u.array.u.values);
                    s->fastArrayElements += p->u.array.count;
                    for (i = 0; i < p->u.array.count; i++) {
                        computeValueSize(p->u.array.u.values[i], hp);
                    }
                }
            }
            break;
        case JS_CLASS_MAPPED_ARGUMENTS:         /* u.array | length */
            if (p->fastArray) {
                s->fastArrayCount++;
                if (p->u.array.u.values) {
                    s->memoryUsedCount++;
                    s->memoryUsedSize += p->u.array.count *
                        sizeof(*p->u.array.u.variableReferences);
                    s->fastArrayElements += p->u.array.count;
                    for (i = 0; i < p->u.array.count; i++) {
                        computeValueSize(*p->u.array.u.variableReferences[i]->pvalue, hp);
                    }
                }
            }
            break;
        case JS_CLASS_ERROR:             /* u.object_data */
        case JS_CLASS_NUMBER:            /* u.object_data */
        case JS_CLASS_STRING:            /* u.object_data */
        case JS_CLASS_BOOLEAN:           /* u.object_data */
        case JS_CLASS_SYMBOL:            /* u.object_data */
        case JS_CLASS_DATE:              /* u.object_data */
        case JS_CLASS_BIG_INT:           /* u.object_data */
            computeValueSize(p->u.objectData, hp);
            break;
        case JS_CLASS_C_FUNCTION:        /* u.cfunc */
            s->cFunctionCount++;
            break;
        case JS_CLASS_BYTECODE_FUNCTION: /* u.func */
            {
                JSFunctionBytecode *b = p->u.func.functionBytecode;
                JSVarRef **variableReferences = p->u.func.variableReferences;
                /* home_object: object will be accounted for in list scan */
                if (variableReferences) {
                    s->memoryUsedCount++;
                    s->jsFunctionSize += b->closureVariableCount * sizeof(*variableReferences);
                    for (i = 0; i < b->closureVariableCount; i++) {
                        if (variableReferences[i]) {
                            double ref_count = jsRegisterCode(variableReferences[i])->ref_count;
                            s->memoryUsedCount += 1 / ref_count;
                            s->jsFunctionSize += sizeof(*variableReferences[i]) / ref_count;
                            /* handle non object closed values */
                            if (variableReferences[i]->pvalue == &variableReferences[i]->value) {
                                /* potential multiple count */
                                computeValueSize(variableReferences[i]->value, hp);
                            }
                        }
                    }
                }
            }
            break;
        case JS_CLASS_BOUND_FUNCTION:    /* u.bound_function */
            {
                JSBoundFunction *bf = p->u.boundFunction;
                /* func_obj and this_val are objects */
                for (i = 0; i < bf->argumentCount; i++) {
                    computeValueSize(bf->argumentValues[i], hp);
                }
                s->memoryUsedCount += 1;
                s->memoryUsedSize += sizeof(*bf) + bf->argumentCount * sizeof(*bf->argumentValues);
            }
            break;
        case JS_CLASS_C_FUNCTION_DATA:   /* u.c_function_data_record */
            {
                JSCFunctionDataRecord *functionDefinition = p->u.cFunctionDataRecord;
                if (functionDefinition) {
                    for (i = 0; i < functionDefinition->data_len; i++) {
                        computeValueSize(functionDefinition->data[i], hp);
                    }
                    s->memoryUsedCount += 1;
                    s->memoryUsedSize += sizeof(*functionDefinition) + functionDefinition->data_len * sizeof(*functionDefinition->data);
                }
            }
            break;
        case JS_CLASS_REGEXP:            /* u.regexp */
            computeJsstringSize(p->u.regexp.pattern, hp);
            computeJsstringSize(p->u.regexp.bytecode, hp);
            break;

        case JS_CLASS_FOR_IN_ITERATOR:   /* u.for_in_iterator */
            {
                JSForInIterator *it = p->u.forInIterator;
                if (it) {
                    computeValueSize(it->object, hp);
                    s->memoryUsedCount += 1;
                    s->memoryUsedSize += sizeof(*it);
                }
            }
            break;
        case JS_CLASS_ARRAY_BUFFER:      /* u.array_buffer */
        case JS_CLASS_SHARED_ARRAY_BUFFER: /* u.array_buffer */
            {
                JSArrayBuffer *abuf = p->u.arrayBuffer;
                if (abuf) {
                    s->memoryUsedCount += 1;
                    s->memoryUsedSize += sizeof(*abuf);
                    if (abuf->data) {
                        s->memoryUsedCount += 1;
                        s->memoryUsedSize += abuf->byte_length;
                    }
                }
            }
            break;
        case JS_CLASS_GENERATOR:         /* u.generator_data */
        case JS_CLASS_UINT8C_ARRAY:      /* u.typed_array / u.array */
        case JS_CLASS_INT8_ARRAY:        /* u.typed_array / u.array */
        case JS_CLASS_UINT8_ARRAY:       /* u.typed_array / u.array */
        case JS_CLASS_INT16_ARRAY:       /* u.typed_array / u.array */
        case JS_CLASS_UINT16_ARRAY:      /* u.typed_array / u.array */
        case JS_CLASS_INT32_ARRAY:       /* u.typed_array / u.array */
        case JS_CLASS_UINT32_ARRAY:      /* u.typed_array / u.array */
        case JS_CLASS_BIG_INT64_ARRAY:   /* u.typed_array / u.array */
        case JS_CLASS_BIG_UINT64_ARRAY:  /* u.typed_array / u.array */
        case JS_CLASS_FLOAT16_ARRAY:     /* u.typed_array / u.array */
        case JS_CLASS_FLOAT32_ARRAY:     /* u.typed_array / u.array */
        case JS_CLASS_FLOAT64_ARRAY:     /* u.typed_array / u.array */
        case JS_CLASS_DATAVIEW:          /* u.typed_array */
        case JS_CLASS_MAP:               /* u.map_state */
        case JS_CLASS_SET:               /* u.map_state */
        case JS_CLASS_WEAKMAP:           /* u.map_state */
        case JS_CLASS_WEAKSET:           /* u.map_state */
        case JS_CLASS_MAP_ITERATOR:      /* u.map_iterator_data */
        case JS_CLASS_SET_ITERATOR:      /* u.map_iterator_data */
        case JS_CLASS_ARRAY_ITERATOR:    /* u.array_iterator_data */
        case JS_CLASS_STRING_ITERATOR:   /* u.array_iterator_data */
        case JS_CLASS_PROXY:             /* u.proxy_data */
        case JS_CLASS_PROMISE:           /* u.promise_data */
        case JS_CLASS_PROMISE_RESOLVE_FUNCTION:  /* u.promise_function_data */
        case JS_CLASS_PROMISE_REJECT_FUNCTION:   /* u.promise_function_data */
        case JS_CLASS_ASYNC_FUNCTION_RESOLVE:    /* u.async_function_data */
        case JS_CLASS_ASYNC_FUNCTION_REJECT:     /* u.async_function_data */
        case JS_CLASS_ASYNC_FROM_SYNC_ITERATOR:  /* u.async_from_sync_iterator_data */
        case JS_CLASS_ASYNC_GENERATOR:   /* u.async_generator_data */
            /* TODO */
        default:
            /* XXX: class definition should have an opaque block size */
            if (p->u.opaque) {
                s->memoryUsedCount += 1;
            }
            break;
        }
    }
    s->obj_size += s->objectCount * sizeof(JSObject);

    /* hashed shapes */
    s->memoryUsedCount++; /* rt->shape_hash */
    s->memoryUsedSize += sizeof(runtime->shapeHash[0]) * runtime->shapeHashSize;
    for(i = 0; i < runtime->shapeHashSize; i++) {
        JSShape *shape;
        for(shape = runtime->shapeHash[i]; shape != NULL; shape = shape->shapeHashNext) {
            int hashSize = shape->propertyHashMask + 1;
            s->shapeCount++;
            s->shapeSize += getShapeSize(hashSize, shape->propertySize);
        }
    }

    /* atoms */
    s->memoryUsedCount += 2; /* rt->atom_array, rt->atom_hash */
    s->atomCount = runtime->atomCount;
    s->atomSize = sizeof(runtime->atomArray[0]) * runtime->atomSize +
        sizeof(runtime->atomHash[0]) * runtime->atomHashSize;
    for(i = 0; i < runtime->atomSize; i++) {
        JSAtomStruct *p = runtime->atomArray[i];
        if (!atomIsFree(p)) {
            s->atomSize += (sizeof(*p) + (p->length << p->isWideChar) +
                             1 - p->isWideChar);
        }
    }
    s->stringCount = round(memory.stringCount);
    s->str_size = round(memory.str_size);
    s->jsFunctionCount = memory.jsFunctionCount;
    s->jsFunctionSize = round(memory.jsFunctionSize);
    s->jsFunctionCodeSize = memory.jsFunctionCodeSize;
    s->jsFunctionPc2lineCount = memory.jsFunctionPc2lineCount;
    s->jsFunctionPc2lineSize = memory.jsFunctionPc2lineSize;
    s->memoryUsedCount += round(memory.memoryUsedCount) +
        s->atomCount + s->stringCount +
        s->objectCount + s->shapeCount +
        s->jsFunctionCount + s->jsFunctionPc2lineCount;
    s->memoryUsedSize += s->atomSize + s->str_size +
        s->obj_size + s->propertySize + s->shapeSize +
        s->jsFunctionSize + s->jsFunctionCodeSize + s->jsFunctionPc2lineSize;
}

void JS_DumpMemoryUsage(JSPal *fp, const JSMemoryUsage *s, JSRuntime *runtime)
{
    fprintf(fp, "QuickJS memory usage -- " CONFIG_VERSION " version, %d-bit, malloc limit: %" PRId64 "\n\n",
            (int)sizeof(void *) * 8, s->mallocLimit);
#if 1
    if (runtime) {
        static const struct {
            const char *name;
            size_t size;
        } objectTypes[] = {
            { "JSRuntime", sizeof(JSRuntime) },
            { "JSContext", sizeof(JSContext) },
            { "JSObject", sizeof(JSObject) },
            { "JSString", sizeof(JSString) },
            { "JSFunctionBytecode", sizeof(JSFunctionBytecode) },
        };
        int i, usageSizeOk = 0;
        for(i = 0; i < countof(objectTypes); i++) {
            unsigned int size = objectTypes[i].size;
            void *p = runtime->Malloc(size);
            if (p) {
                unsigned int size1 = runtime->UsableSize(p);
                if (size1 >= size) {
                    usageSizeOk = 1;
                    fprintf(fp, "  %3u + %-2u  %s\n",
                            size, size1 - size, objectTypes[i].name);
                }
                runtime->Free(p);
            }
        }
        if (!usageSizeOk) {
            fprintf(fp, "  malloc_usable_size unavailable\n");
        }
        {
            int objectClasses[JS_CLASS_INIT_COUNT + 1] = { 0 };
            int class_id;
            struct listHead *el;
            listForEach(el, &runtime->gcObjectList) {
                JSGCObjectHeader *gp = listEntry(el, JSGCObjectHeader, link);
                JSObject *p;
                if (jsRegisterCode(gp)->gcObjectType == JS_GC_OBJ_TYPE_JS_OBJECT) {
                    p = (JSObject *)gp;
                    objectClasses[minimumUint32(p->class_id, JS_CLASS_INIT_COUNT)]++;
                }
            }
            fprintf(fp, "\n" "JSObject classes\n");
            if (objectClasses[0])
                fprintf(fp, "  %5d  %2.0d %s\n", objectClasses[0], 0, "none");
            for (class_id = 1; class_id < JS_CLASS_INIT_COUNT; class_id++) {
                if (objectClasses[class_id] && class_id < runtime->class_count) {
                    char buffer[ATOM_GET_STR_BUF_SIZE];
                    fprintf(fp, "  %5d  %2.0d %s\n", objectClasses[class_id], class_id,
                            runtime->AtomGetStr(buffer, sizeof(buffer), runtime->classArray[class_id].class_name));
                }
            }
            if (objectClasses[JS_CLASS_INIT_COUNT])
                fprintf(fp, "  %5d  %2.0d %s\n", objectClasses[JS_CLASS_INIT_COUNT], 0, "other");
        }
        fprintf(fp, "\n");
    }
#endif
    fprintf(fp, "%-20s %8s %8s\n", "NAME", "COUNT", "SIZE");

    if (s->mallocCount) {
        fprintf(fp, "%-20s %8" PRId64 " %8" PRId64 "  (%0.1f per block)\n",
                "memory allocated", s->mallocCount, s->mallocSize,
                (double)s->mallocSize / s->mallocCount);
        fprintf(fp, "%-20s %8" PRId64 " %8" PRId64 "  (%d overhead, %0.1f average slack)\n",
                "memory used", s->memoryUsedCount, s->memoryUsedSize,
                MALLOC_OVERHEAD, ((double)(s->mallocSize - s->memoryUsedSize) /
                                  s->memoryUsedCount));
    }
    if (s->atomCount) {
        fprintf(fp, "%-20s %8" PRId64 " %8" PRId64 "  (%0.1f per atom)\n",
                "atoms", s->atomCount, s->atomSize,
                (double)s->atomSize / s->atomCount);
    }
    if (s->stringCount) {
        fprintf(fp, "%-20s %8" PRId64 " %8" PRId64 "  (%0.1f per string)\n",
                "strings", s->stringCount, s->str_size,
                (double)s->str_size / s->stringCount);
    }
    if (s->objectCount) {
        fprintf(fp, "%-20s %8" PRId64 " %8" PRId64 "  (%0.1f per object)\n",
                "objects", s->objectCount, s->obj_size,
                (double)s->obj_size / s->objectCount);
        fprintf(fp, "%-20s %8" PRId64 " %8" PRId64 "  (%0.1f per object)\n",
                "  properties", s->prop_count, s->propertySize,
                (double)s->prop_count / s->objectCount);
        fprintf(fp, "%-20s %8" PRId64 " %8" PRId64 "  (%0.1f per shape)\n",
                "  shapes", s->shapeCount, s->shapeSize,
                (double)s->shapeSize / s->shapeCount);
    }
    if (s->jsFunctionCount) {
        fprintf(fp, "%-20s %8" PRId64 " %8" PRId64 "\n",
                "bytecode functions", s->jsFunctionCount, s->jsFunctionSize);
        fprintf(fp, "%-20s %8" PRId64 " %8" PRId64 "  (%0.1f per function)\n",
                "  bytecode", s->jsFunctionCount, s->jsFunctionCodeSize,
                (double)s->jsFunctionCodeSize / s->jsFunctionCount);
        if (s->jsFunctionPc2lineCount) {
            fprintf(fp, "%-20s %8" PRId64 " %8" PRId64 "  (%0.1f per function)\n",
                    "  pc2line", s->jsFunctionPc2lineCount,
                    s->jsFunctionPc2lineSize,
                    (double)s->jsFunctionPc2lineSize / s->jsFunctionPc2lineCount);
        }
    }
    if (s->cFunctionCount) {
        fprintf(fp, "%-20s %8" PRId64 "\n", "C functions", s->cFunctionCount);
    }
    if (s->array_count) {
        fprintf(fp, "%-20s %8" PRId64 "\n", "arrays", s->array_count);
        if (s->fastArrayCount) {
            fprintf(fp, "%-20s %8" PRId64 "\n", "  fast arrays", s->fastArrayCount);
            fprintf(fp, "%-20s %8" PRId64 " %8" PRId64 "  (%0.1f per fast array)\n",
                    "  elements", s->fastArrayElements,
                    s->fastArrayElements * (int)sizeof(JSValue),
                    (double)s->fastArrayElements / s->fastArrayCount);
        }
    }
    if (s->binaryObjectCount) {
        fprintf(fp, "%-20s %8" PRId64 " %8" PRId64 "\n",
                "binary objects", s->binaryObjectCount, s->binaryObjectSize);
    }
}
