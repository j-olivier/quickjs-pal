/*
 * QuickJS Javascript Engine
 *
 * bytecode serialization
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/*******************************************************************/
/* object list */

typedef struct {
    JSObject *object;
    uint32_t hashNext; /* -1 if no next entry */
} JSObjectListEntry;

/* XXX: reuse it to optimize weak references */
typedef struct {
    JSObjectListEntry *objectTable;
    int object_count;
    int object_size;
    uint32_t *hash_table;
    uint32_t hashSize;
} JSObjectList;

static void jsObjectListInitialize(JSObjectList *s)
{
    memset(s, 0, sizeof(*s));
}

static uint32_t jsObjectListGetHash(JSObject *p, uint32_t hashSize)
{
    return ((uintptr_t)p * 3163) & (hashSize - 1);
}

static int jsObjectListResizeHash(JSContext *context, JSObjectList *s,
                                 uint32_t newHashSize)
{
    JSObjectListEntry *e;
    uint32_t i, h, *newHashTable;

    newHashTable = (uint32_t *)context->MallocArray(newHashSize, sizeof(newHashTable[0]));
    if (!newHashTable)
        return -1;
    context->Free(s->hash_table);
    s->hash_table = newHashTable;
    s->hashSize = newHashSize;

    for(i = 0; i < s->hashSize; i++) {
        s->hash_table[i] = -1;
    }
    for(i = 0; i < s->object_count; i++) {
        e = &s->objectTable[i];
        h = jsObjectListGetHash(e->object, s->hashSize);
        e->hashNext = s->hash_table[h];
        s->hash_table[h] = i;
    }
    return 0;
}

/* the reference count of 'obj' is not modified. Return 0 if OK, -1 if
   memory error */
static int jsObjectListAdd(JSContext *context, JSObjectList *s, JSObject *object)
{
    JSObjectListEntry *e;
    uint32_t h, newHashSize;

    if (jsExpandArray(context, &s->objectTable,
                        &s->object_size, s->object_count + 1))
        return -1;
    if (unlikely((s->object_count + 1) >= s->hashSize)) {
        newHashSize = maximumUint32(s->hashSize, 4);
        while (newHashSize <= s->object_count)
            newHashSize *= 2;
        if (jsObjectListResizeHash(context, s, newHashSize))
            return -1;
    }
    e = &s->objectTable[s->object_count++];
    h = jsObjectListGetHash(object, s->hashSize);
    e->object = object;
    e->hashNext = s->hash_table[h];
    s->hash_table[h] = s->object_count - 1;
    return 0;
}

/* return -1 if not present or the object index */
static int jsObjectListFind(JSContext *context, JSObjectList *s, JSObject *object)
{
    JSObjectListEntry *e;
    uint32_t h, p;

    /* must test empty size because there is no hash table */
    if (s->object_count == 0)
        return -1;
    h = jsObjectListGetHash(object, s->hashSize);
    p = s->hash_table[h];
    while (p != -1) {
        e = &s->objectTable[p];
        if (e->object == object)
            return p;
        p = e->hashNext;
    }
    return -1;
}

static void jsObjectListEnd(JSContext *context, JSObjectList *s)
{
    context->Free(s->objectTable);
    context->Free(s->hash_table);
}

/*******************************************************************/
/* binary object writer & reader */

enum class BCTagEnum : uint8_t {
    BC_TAG_NULL = 1,
    BC_TAG_UNDEFINED,
    BC_TAG_BOOL_FALSE,
    BC_TAG_BOOL_TRUE,
    BC_TAG_INT32,
    BC_TAG_FLOAT64,
    BC_TAG_STRING,
    BC_TAG_OBJECT,
    BC_TAG_ARRAY,
    BC_TAG_BIG_INT,
    BC_TAG_TEMPLATE_OBJECT,
    BC_TAG_FUNCTION_BYTECODE,
    BC_TAG_MODULE,
    BC_TAG_TYPED_ARRAY,
    BC_TAG_ARRAY_BUFFER,
    BC_TAG_SHARED_ARRAY_BUFFER,
    BC_TAG_DATE,
    BC_TAG_OBJECT_VALUE,
    BC_TAG_OBJECT_REFERENCE,
};

#define BC_VERSION 7

typedef struct BCWriterState {
    JSContext *context;
    DynBuf dynamicBuffer;
    BOOL allowBytecode : 8;
    BOOL allowSharedArrayBuffer : 8;
    BOOL allowReference : 8;
    uint32_t firstAtom;
    uint32_t *atomToIndex;
    int atomToIndexSize;
    JSAtom *indexToAtom;
    int indexToAtomCount;
    int indexToAtomSize;
    uint8_t **sharedArrayBufferTable;
    int sharedArrayBufferTableLength;
    int sharedArrayBufferTableSize;
    /* list of referenced objects (used if allow_reference = TRUE) */
    JSObjectList objectList;
} BCWriterState;

#ifdef DUMP_READ_OBJECT
static const char * const byteCodeTagString[] = {
    "invalid",
    "null",
    "undefined",
    "false",
    "true",
    "int32",
    "float64",
    "string",
    "object",
    "array",
    "bigint",
    "template",
    "function",
    "module",
    "TypedArray",
    "ArrayBuffer",
    "SharedArrayBuffer",
    "Date",
    "ObjectValue",
    "ObjectReference",
};
#endif


static void byteCodePutTag(BCWriterState *s, BCTagEnum tag);
static void byteCodePutU8(BCWriterState *s, uint8_t v)
{
    dynamicBufferPutc(&s->dynamicBuffer, v);
}

static void byteCodePutTag(BCWriterState *s, BCTagEnum tag)
{
    byteCodePutU8(s, (uint8_t)tag);
}

static void byteCodePutU16(BCWriterState *s, uint16_t v)
{
    if (isBe())
        v = bswap16(v);
    dynamicBufferPutU16(&s->dynamicBuffer, v);
}

static __maybe_unused void byteCodePutU32(BCWriterState *s, uint32_t v)
{
    if (isBe())
        v = bswap32(v);
    dynamicBufferPutU32(&s->dynamicBuffer, v);
}

static void byteCodePutU64(BCWriterState *s, uint64_t v)
{
    if (isBe())
        v = bswap64(v);
    dynamicBufferPut(&s->dynamicBuffer, (uint8_t *)&v, sizeof(v));
}

static void byteCodePutLeb128(BCWriterState *s, uint32_t v)
{
    dynamicBufferPutLeb128(&s->dynamicBuffer, v);
}

static void byteCodePutSleb128(BCWriterState *s, int32_t v)
{
    dynamicBufferPutSleb128(&s->dynamicBuffer, v);
}

static void byteCodeSetFlags(uint32_t *pflags, int *pidx, uint32_t value, int n)
{
    *pflags = *pflags | (value << *pidx);
    *pidx += n;
}

static int byteCodeAtomToIndex(BCWriterState *s, uint32_t *pres, JSAtom atom)
{
    uint32_t v;

    if (atom < s->firstAtom || __JS_AtomIsTaggedInt(atom)) {
        *pres = atom;
        return 0;
    }
    atom -= s->firstAtom;
    if (atom < s->atomToIndexSize && s->atomToIndex[atom] != 0) {
        *pres = s->atomToIndex[atom];
        return 0;
    }
    if (atom >= s->atomToIndexSize) {
        int old_size, i;
        old_size = s->atomToIndexSize;
        if (jsExpandArray(s->context, &s->atomToIndex,
                            &s->atomToIndexSize, atom + 1))
            return -1;
        /* XXX: could add a specific js_expand_array() function to do it */
        for(i = old_size; i < s->atomToIndexSize; i++)
            s->atomToIndex[i] = 0;
    }
    if (jsExpandArray(s->context, &s->indexToAtom,
                        &s->indexToAtomSize, s->indexToAtomCount + 1))
        goto fail;

    v = s->indexToAtomCount++;
    s->indexToAtom[v] = atom + s->firstAtom;
    v += s->firstAtom;
    s->atomToIndex[atom] = v;
    *pres = v;
    return 0;
 fail:
    *pres = 0;
    return -1;
}

static int byteCodePutAtom(BCWriterState *s, JSAtom atom)
{
    uint32_t v;

    if (__JS_AtomIsTaggedInt(atom)) {
        v = (__JS_AtomToUInt32(atom) << 1) | 1;
    } else {
        if (byteCodeAtomToIndex(s, &v, atom))
            return -1;
        v <<= 1;
    }
    byteCodePutLeb128(s, v);
    return 0;
}

/* The code of a function is its register IR (see compiler/ir.h). Registers, constants,
   instructions and labels are written in the order they were built, so the reader replays
   them through the checked IR builder: an ill-formed stream cannot produce an ill-typed IR,
   and the first call still runs the verifier on the encoded code. Absent operands are
   written as 0, a register or index as its value + 1. */
static void byteCodePutOpnd(BCWriterState *s, uint32_t v)
{
    byteCodePutLeb128(s, v == IR_NO_REG ? 0 : v + 1);
}

static int byteCodePutIr(BCWriterState *s, const IRFunc *f)
{
    uint32_t i, j;
    byteCodePutLeb128(s, f->registerCount);
    for (i = 0; i < f->registerCount; i++)
        byteCodePutU8(s, (uint8_t)f->registerTypes[i]);
    byteCodePutLeb128(s, f->nconsts);
    for (i = 0; i < f->nconsts; i++) {
        const IRConst *k = &f->consts[i];
        byteCodePutU8(s, (uint8_t)k->kind);
        if (k->kind == ConstKind::atom) {
            if (byteCodePutAtom(s, (JSAtom)(uint32_t)k->payload))
                return -1;
            byteCodePutLeb128(s, (uint32_t)(k->payload >> 32));
        } else {
            byteCodePutU64(s, k->payload);
        }
    }
    byteCodePutLeb128(s, f->nlabels);
    for (i = 0; i < f->nlabels; i++)
        byteCodePutLeb128(s, (uint32_t)(f->labelPosition[i] + 1));
    byteCodePutLeb128(s, f->ninsts);
    for (i = 0; i < f->ninsts; i++) {
        const IRInst *in = &f->instructions[i];
        byteCodePutLeb128(s, in->op);
        byteCodePutOpnd(s, in->a);
        byteCodePutOpnd(s, in->b);
        byteCodePutOpnd(s, in->c);
        byteCodePutSleb128(s, in->imm);
        byteCodePutOpnd(s, in->k);
        byteCodePutOpnd(s, in->label);
        byteCodePutOpnd(s, in->callee);
        byteCodePutOpnd(s, in->thisreg);
        byteCodePutLeb128(s, in->sourceProgramCounter);
        byteCodePutLeb128(s, in->argumentCount);
        for (j = 0; j < in->argumentCount; j++)
            byteCodePutLeb128(s, f->arguments[in->argumentsOff + j]);
    }
    return 0;
}

static void JS_WriteString(BCWriterState *s, JSString *p)
{
    int i;
    byteCodePutLeb128(s, ((uint32_t)p->length << 1) | p->isWideChar);
    if (p->isWideChar) {
        for(i = 0; i < p->length; i++)
            byteCodePutU16(s, p->u.str16[i]);
    } else {
        dynamicBufferPut(&s->dynamicBuffer, p->u.str8, p->length);
    }
}

static int JS_WriteBigInt(BCWriterState *s, JSValueConst object)
{
    JSBigIntBuf buffer;
    JSBigInt *p;
    uint32_t length, i;
    jsLimbT v, b;
    int shift;
    
    byteCodePutTag(s, BCTagEnum::BC_TAG_BIG_INT);

    if (object.tag() == JS_TAG_SHORT_BIG_INT)
        p = jsBigintSetShort(&buffer, object);
    else
        p = (JSBigInt *)object.asPointer();
    if (p->length == 1 && p->tab[0] == 0) {
        /* zero case */
        length = 0;
    } else {
        /* compute the length of the two's complement representation
           in bytes */
        length = p->length * (JS_LIMB_BITS / 8);
        v = p->tab[p->length - 1];
        shift = JS_LIMB_BITS - 8;
        while (shift > 0) {
            b = (v >> shift) & 0xff;
            if (b != 0x00 && b != 0xff)
                break;
            if ((b & 1) != ((v >> (shift - 1)) & 1))
                break;
            shift -= 8;
            length--;
        }
    }
    byteCodePutLeb128(s, length);
    if (length > 0) {
        for(i = 0; i < (length / (JS_LIMB_BITS / 8)); i++) {
#if JS_LIMB_BITS == 32
            byteCodePutU32(s, p->tab[i]);
#else
            byteCodePutU64(s, p->tab[i]);
#endif
        }
        for(i = 0; i < length % (JS_LIMB_BITS / 8); i++) {
            byteCodePutU8(s, (p->tab[p->length - 1] >> (i * 8)) & 0xff);
        }
    }
    return 0;
}

static int JS_WriteObjectRec(BCWriterState *s, JSValueConst object);

static int JS_WriteFunctionTag(BCWriterState *s, JSValueConst object)
{
    JSFunctionBytecode *b = (JSFunctionBytecode *)object.asPointer();
    uint32_t flags;
    int index, i;

    byteCodePutTag(s, BCTagEnum::BC_TAG_FUNCTION_BYTECODE);
    flags = index = 0;
    byteCodeSetFlags(&flags, &index, b->hasPrototype, 1);
    byteCodeSetFlags(&flags, &index, b->hasSimpleParameterList, 1);
    byteCodeSetFlags(&flags, &index, b->isDerivedClassConstructor, 1);
    byteCodeSetFlags(&flags, &index, b->needHomeObject, 1);
    byteCodeSetFlags(&flags, &index, b->functionKind, 2);
    byteCodeSetFlags(&flags, &index, b->newTargetAllowed, 1);
    byteCodeSetFlags(&flags, &index, b->superCallAllowed, 1);
    byteCodeSetFlags(&flags, &index, b->superAllowed, 1);
    byteCodeSetFlags(&flags, &index, b->argumentsAllowed, 1);
    byteCodeSetFlags(&flags, &index, b->hasDebug, 1);
    byteCodeSetFlags(&flags, &index, b->isDirectOrIndirectEval, 1);
    assert(index <= 16);
    byteCodePutU16(s, flags);
    byteCodePutU8(s, b->jsMode);
    byteCodePutAtom(s, b->func_name);

    byteCodePutLeb128(s, b->arg_count);
    byteCodePutLeb128(s, b->variableCount);
    byteCodePutLeb128(s, b->definedArgumentCount);
    byteCodePutLeb128(s, b->stackSize);
    byteCodePutLeb128(s, b->variableReferenceCount);
    byteCodePutLeb128(s, b->closureVariableCount);
    byteCodePutLeb128(s, b->constantPoolCount);
    byteCodePutLeb128(s, b->byteCodeLength);
    if (b->vardefs) {
        byteCodePutLeb128(s, b->arg_count + b->variableCount);
        for(i = 0; i < b->arg_count + b->variableCount; i++) {
            JSBytecodeVarDef *variableDefinition = &b->vardefs[i];
            byteCodePutAtom(s, variableDefinition->var_name);
            byteCodePutLeb128(s, variableDefinition->scopeNext + 1);
            byteCodePutLeb128(s, variableDefinition->variableReferenceIndex);
            flags = index = 0;
            byteCodeSetFlags(&flags, &index, (uint32_t)variableDefinition->variableKind, 4);
            byteCodeSetFlags(&flags, &index, variableDefinition->is_const, 1);
            byteCodeSetFlags(&flags, &index, variableDefinition->isLexical, 1);
            byteCodeSetFlags(&flags, &index, variableDefinition->isCaptured, 1);
            byteCodeSetFlags(&flags, &index, variableDefinition->hasScope, 1);
            assert(index <= 8);
            byteCodePutU8(s, flags);
        }
    } else {
        byteCodePutLeb128(s, 0);
    }

    for(i = 0; i < b->closureVariableCount; i++) {
        JSClosureVar *closureVariableEntry = &b->closureVariable[i];
        byteCodePutAtom(s, closureVariableEntry->var_name);
        byteCodePutLeb128(s, closureVariableEntry->variableIndex);
        flags = index = 0;
        byteCodeSetFlags(&flags, &index, (uint32_t)closureVariableEntry->closureType, 3);
        byteCodeSetFlags(&flags, &index, closureVariableEntry->is_const, 1);
        byteCodeSetFlags(&flags, &index, closureVariableEntry->isLexical, 1);
        byteCodeSetFlags(&flags, &index, (uint32_t)closureVariableEntry->variableKind, 4);
        assert(index <= 16);
        byteCodePutU16(s, flags);
    }

    if (!b->ir) {
        /* the register code is consumed when the function first runs */
        s->context->ThrowTypeError("cannot serialize a function that has already run");
        goto fail;
    }
    if (byteCodePutIr(s, b->ir))
        goto fail;

    if (b->hasDebug) {
        byteCodePutAtom(s, b->debug.filename);
        byteCodePutLeb128(s, b->debug.pc2lineLength);
        dynamicBufferPut(&s->dynamicBuffer, b->debug.pc2lineBuffer, b->debug.pc2lineLength);
        if (b->debug.source) {
            byteCodePutLeb128(s, b->debug.sourceLength);
            dynamicBufferPut(&s->dynamicBuffer, (uint8_t *)b->debug.source, b->debug.sourceLength);
        } else {
            byteCodePutLeb128(s, 0);
        }
    }

    for(i = 0; i < b->constantPoolCount; i++) {
        if (JS_WriteObjectRec(s, b->constantPool[i]))
            goto fail;
    }
    return 0;
 fail:
    return -1;
}

static int JS_WriteModule(BCWriterState *s, JSValueConst object)
{
    JSModuleDef *m = (JSModuleDef *)object.asPointer();
    int i;

    byteCodePutTag(s, BCTagEnum::BC_TAG_MODULE);
    byteCodePutAtom(s, m->module_name);

    byteCodePutLeb128(s, m->reqModuleEntriesCount);
    for(i = 0; i < m->reqModuleEntriesCount; i++) {
        JSReqModuleEntry *rme = &m->reqModuleEntries[i];
        byteCodePutAtom(s, rme->module_name);
        if (JS_WriteObjectRec(s, rme->attributes))
            goto fail;
    }

    byteCodePutLeb128(s, m->exportEntriesCount);
    for(i = 0; i < m->exportEntriesCount; i++) {
        JSExportEntry *me = &m->exportEntries[i];
        byteCodePutU8(s, (uint8_t)me->exportType);
        if (me->exportType == JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL) {
            byteCodePutLeb128(s, me->u.local.variableIndex);
        } else {
            byteCodePutLeb128(s, me->u.reqModuleIndex);
            byteCodePutAtom(s, me->local_name);
        }
        byteCodePutAtom(s, me->export_name);
    }

    byteCodePutLeb128(s, m->starExportEntriesCount);
    for(i = 0; i < m->starExportEntriesCount; i++) {
        JSStarExportEntry *se = &m->starExportEntries[i];
        byteCodePutLeb128(s, se->reqModuleIndex);
    }

    byteCodePutLeb128(s, m->importEntriesCount);
    for(i = 0; i < m->importEntriesCount; i++) {
        JSImportEntry *mi = &m->importEntries[i];
        byteCodePutLeb128(s, mi->variableIndex);
        byteCodePutU8(s, mi->isStar);
        byteCodePutAtom(s, mi->importName);
        byteCodePutLeb128(s, mi->reqModuleIndex);
    }

    byteCodePutU8(s, m->hasTla);

    if (JS_WriteObjectRec(s, m->functionObject))
        goto fail;
    return 0;
 fail:
    return -1;
}

/* XXX: be compatible with the structured clone algorithm */
static int JS_WriteArray(BCWriterState *s, JSValueConst object)
{
    JSContext *context = s->context;
    JSObject *p = JS_VALUE_GET_OBJ(object);
    uint32_t i, length;
    int returnValue;
    BOOL is_template;
    JSShapeProperty *shapeProperty;
    JSProperty *propertySlot;
    
    if (s->allowBytecode && !p->extensible) {
        /* not extensible array: we consider it is a
           template when we are saving bytecode */
        byteCodePutTag(s, BCTagEnum::BC_TAG_TEMPLATE_OBJECT);
        is_template = TRUE;
    } else {
        byteCodePutTag(s, BCTagEnum::BC_TAG_ARRAY);
        is_template = FALSE;
    }
    if (jsGetLength32(context, &length, object)) /* no side effect */
        goto fail;
    byteCodePutLeb128(s, length);
    if (p->fastArray) {
        for(i = 0; i < p->u.array.count; i++) {
            returnValue = JS_WriteObjectRec(s, p->u.array.u.values[i]);
            if (returnValue)
                goto fail;
        }
        for(i = p->u.array.count; i < length; i++) {
            returnValue = JS_WriteObjectRec(s, JS_UNDEFINED);
            if (returnValue)
                goto fail;
        }
    } else {
        for(i = 0; i < length; i++) {
            JSAtom atom;
            atom = context->NewAtomUInt32(i);
            if (atom == JS_ATOM_NULL)
                goto fail;
            shapeProperty = findOwnProperty(&propertySlot, p, atom);
            context->FreeAtom(atom);
            if (shapeProperty && (shapeProperty->flags & JS_PROP_ENUMERABLE)) {
                if (shapeProperty->flags & JS_PROP_TMASK) {
                    context->ThrowTypeError("only value properties are supported");
                    goto fail;
                }
                returnValue = JS_WriteObjectRec(s, propertySlot->u.value);
                if (returnValue)
                    goto fail;
            } else {
                returnValue = JS_WriteObjectRec(s, JS_UNDEFINED);
                if (returnValue)
                    goto fail;
            }
        }
    }
    if (is_template) {
        /* the 'raw' property is not enumerable */
        shapeProperty = findOwnProperty(&propertySlot, p, JS_ATOM_raw);
        if (shapeProperty) {
            if (shapeProperty->flags & JS_PROP_TMASK) {
                context->ThrowTypeError("only value properties are supported");
                goto fail;
            }
            returnValue = JS_WriteObjectRec(s, propertySlot->u.value);
            if (returnValue)
                goto fail;
        } else {
            returnValue = JS_WriteObjectRec(s, JS_UNDEFINED);
            if (returnValue)
                goto fail;
        }
    }
    return 0;
 fail:
    return -1;
}

static int JS_WriteObjectTag(BCWriterState *s, JSValueConst object)
{
    JSObject *p = JS_VALUE_GET_OBJ(object);
    uint32_t i, prop_count;
    JSShape *shape;
    JSShapeProperty *propertySlot;
    int pass;
    JSAtom atom;

    byteCodePutTag(s, BCTagEnum::BC_TAG_OBJECT);
    prop_count = 0;
    shape = p->shape;
    for(pass = 0; pass < 2; pass++) {
        if (pass == 1)
            byteCodePutLeb128(s, prop_count);
        for(i = 0, propertySlot = getShapeProperty(shape); i < shape->prop_count; i++, propertySlot++) {
            atom = propertySlot->atom;
            if (atom != JS_ATOM_NULL &&
                JS_AtomIsString(s->context, atom) &&
                (propertySlot->flags & JS_PROP_ENUMERABLE)) {
                if (propertySlot->flags & JS_PROP_TMASK) {
                    s->context->ThrowTypeError("only value properties are supported");
                    goto fail;
                }
                if (pass == 0) {
                    prop_count++;
                } else {
                    byteCodePutAtom(s, atom);
                    if (JS_WriteObjectRec(s, p->property[i].u.value))
                        goto fail;
                }
            }
        }
    }
    return 0;
 fail:
    return -1;
}

static int JS_WriteTypedArray(BCWriterState *s, JSValueConst object)
{
    JSObject *p = JS_VALUE_GET_OBJ(object);
    JSTypedArray *ta = p->u.typedArray;

    byteCodePutTag(s, BCTagEnum::BC_TAG_TYPED_ARRAY);
    byteCodePutU8(s, p->class_id - JS_CLASS_UINT8C_ARRAY);
    byteCodePutLeb128(s, p->u.array.count);
    byteCodePutLeb128(s, ta->offset);
    if (JS_WriteObjectRec(s, JS_MKPTR(JS_TAG_OBJECT, ta->buffer)))
        return -1;
    return 0;
}

static int JS_WriteArrayBuffer(BCWriterState *s, JSValueConst object)
{
    JSObject *p = JS_VALUE_GET_OBJ(object);
    JSArrayBuffer *abuf = p->u.arrayBuffer;
    if (abuf->detached) {
        s->context->ThrowTypeErrorDetachedArrayBuffer();
        return -1;
    }
    byteCodePutTag(s, BCTagEnum::BC_TAG_ARRAY_BUFFER);
    byteCodePutLeb128(s, abuf->byte_length);
    byteCodePutLeb128(s, abuf->maximumByteLength);
    dynamicBufferPut(&s->dynamicBuffer, abuf->data, abuf->byte_length);
    return 0;
}

static int JS_WriteSharedArrayBuffer(BCWriterState *s, JSValueConst object)
{
    JSObject *p = JS_VALUE_GET_OBJ(object);
    JSArrayBuffer *abuf = p->u.arrayBuffer;
    assert(!abuf->detached); /* SharedArrayBuffer are never detached */
    byteCodePutTag(s, BCTagEnum::BC_TAG_SHARED_ARRAY_BUFFER);
    byteCodePutLeb128(s, abuf->byte_length);
    byteCodePutLeb128(s, abuf->maximumByteLength);
    byteCodePutU64(s, (uintptr_t)abuf->data);
    if (jsExpandArray(s->context, &s->sharedArrayBufferTable,
                        &s->sharedArrayBufferTableSize, s->sharedArrayBufferTableLength + 1))
        return -1;
    /* keep the SAB pointer so that the user can clone it or free it */
    s->sharedArrayBufferTable[s->sharedArrayBufferTableLength++] = abuf->data;
    return 0;
}

static int JS_WriteObjectRec(BCWriterState *s, JSValueConst object)
{
    uint32_t tag;

    if (s->context->runtime->CheckStackOverflow(0)) {
        s->context->ThrowStackOverflow();
        return -1;
    }

    tag = object.normTag();
    switch((int)(tag)) {
    case JS_TAG_NULL:
        byteCodePutTag(s, BCTagEnum::BC_TAG_NULL);
        break;
    case JS_TAG_UNDEFINED:
        byteCodePutTag(s, BCTagEnum::BC_TAG_UNDEFINED);
        break;
    case JS_TAG_BOOL:
        byteCodePutTag(s, object.as_int() ? BCTagEnum::BC_TAG_BOOL_TRUE : BCTagEnum::BC_TAG_BOOL_FALSE);
        break;
    case JS_TAG_INT:
        byteCodePutTag(s, BCTagEnum::BC_TAG_INT32);
        byteCodePutSleb128(s, object.as_int());
        break;
    case JS_TAG_FLOAT64:
        {
            JSFloat64Union u;
            byteCodePutTag(s, BCTagEnum::BC_TAG_FLOAT64);
            u.d = object.asFloat64();
            byteCodePutU64(s, u.u64);
        }
        break;
    case JS_TAG_STRING:
        {
            JSString *p = JS_VALUE_GET_STRING(object);
            byteCodePutTag(s, BCTagEnum::BC_TAG_STRING);
            JS_WriteString(s, p);
        }
        break;
    case JS_TAG_STRING_ROPE:
        {
            JSValue str;
            int returnValue;
            str = s->context->ToString(object);
            if (JS_IsException(str))
                goto fail;
            returnValue = JS_WriteObjectRec(s, str);
            s->context->FreeValue(str);
            if (returnValue)
                goto fail;
        }
        break;
    case JS_TAG_FUNCTION_BYTECODE:
        if (!s->allowBytecode)
            goto invalidTag;
        if (JS_WriteFunctionTag(s, object))
            goto fail;
        break;
    case JS_TAG_MODULE:
        if (!s->allowBytecode)
            goto invalidTag;
        if (JS_WriteModule(s, object))
            goto fail;
        break;
    case JS_TAG_OBJECT:
        {
            JSObject *p = JS_VALUE_GET_OBJ(object);
            int returnValue, index;

            if (s->allowReference) {
                index = jsObjectListFind(s->context, &s->objectList, p);
                if (index >= 0) {
                    byteCodePutTag(s, BCTagEnum::BC_TAG_OBJECT_REFERENCE);
                    byteCodePutLeb128(s, index);
                    break;
                } else {
                    if (jsObjectListAdd(s->context, &s->objectList, p))
                        goto fail;
                }
            } else {
                if (p->temporaryMark) {
                    s->context->ThrowTypeError("circular reference");
                    goto fail;
                }
                p->temporaryMark = 1;
            }
            switch(p->class_id) {
            case JS_CLASS_ARRAY:
                returnValue = JS_WriteArray(s, object);
                break;
            case JS_CLASS_OBJECT:
                returnValue = JS_WriteObjectTag(s, object);
                break;
            case JS_CLASS_ARRAY_BUFFER:
                returnValue = JS_WriteArrayBuffer(s, object);
                break;
            case JS_CLASS_SHARED_ARRAY_BUFFER:
                if (!s->allowSharedArrayBuffer)
                    goto invalidTag;
                returnValue = JS_WriteSharedArrayBuffer(s, object);
                break;
            case JS_CLASS_DATE:
                byteCodePutTag(s, BCTagEnum::BC_TAG_DATE);
                returnValue = JS_WriteObjectRec(s, p->u.objectData);
                break;
            case JS_CLASS_NUMBER:
            case JS_CLASS_STRING:
            case JS_CLASS_BOOLEAN:
            case JS_CLASS_BIG_INT:
                byteCodePutTag(s, BCTagEnum::BC_TAG_OBJECT_VALUE);
                returnValue = JS_WriteObjectRec(s, p->u.objectData);
                break;
            default:
                if (p->class_id >= JS_CLASS_UINT8C_ARRAY &&
                    p->class_id <= JS_CLASS_FLOAT64_ARRAY) {
                    returnValue = JS_WriteTypedArray(s, object);
                } else {
                    s->context->ThrowTypeError("unsupported object class");
                    returnValue = -1;
                }
                break;
            }
            p->temporaryMark = 0;
            if (returnValue)
                goto fail;
        }
        break;
    case JS_TAG_SHORT_BIG_INT:
    case JS_TAG_BIG_INT:
        if (JS_WriteBigInt(s, object))
            goto fail;
        break;
    default:
    invalidTag:
        s->context->ThrowInternalError("unsupported tag (%d)", tag);
        goto fail;
    }
    return 0;

 fail:
    return -1;
}

/* create the atom table */
static int JS_WriteObjectAtoms(BCWriterState *s)
{
    JSRuntime *runtime = s->context->runtime;
    DynBuf dbuf1;
    int i, atomsSize;

    dbuf1 = s->dynamicBuffer;
    jsDynamicBufferInitialize(s->context, &s->dynamicBuffer);
    byteCodePutU8(s, BC_VERSION);

    byteCodePutLeb128(s, s->indexToAtomCount);
    for(i = 0; i < s->indexToAtomCount; i++) {
        JSAtomStruct *p = runtime->atomArray[s->indexToAtom[i]];
        JS_WriteString(s, p);
    }
    /* XXX: should check for OOM in above phase */

    /* move the atoms at the start */
    /* XXX: could just append dbuf1 data, but it uses more memory if
       dbuf1 is larger than dbuf */
    atomsSize = s->dynamicBuffer.size;
    if (dynamicBufferClaim(&dbuf1, atomsSize))
        goto fail;
    memmove(dbuf1.buffer + atomsSize, dbuf1.buffer, dbuf1.size);
    memcpy(dbuf1.buffer, s->dynamicBuffer.buffer, atomsSize);
    dbuf1.size += atomsSize;
    dynamicBufferFree(&s->dynamicBuffer);
    s->dynamicBuffer = dbuf1;
    return 0;
 fail:
    dynamicBufferFree(&dbuf1);
    return -1;
}

uint8_t *JSContext::WriteObject2(size_t *psize, JSValueConst object, int flags, uint8_t ***psabTable, size_t *psabTableLength)
{
    JSContext *context = this;
    BCWriterState ss, *s = &ss;

    memset(s, 0, sizeof(*s));
    s->context = context;
    s->allowBytecode = ((flags & JS_WRITE_OBJ_BYTECODE) != 0);
    s->allowSharedArrayBuffer = ((flags & JS_WRITE_OBJ_SAB) != 0);
    s->allowReference = ((flags & JS_WRITE_OBJ_REFERENCE) != 0);
    /* XXX: could use a different version when bytecode is included */
    if (s->allowBytecode)
        s->firstAtom = JS_ATOM_END;
    else
        s->firstAtom = 1;
    jsDynamicBufferInitialize(context, &s->dynamicBuffer);
    jsObjectListInitialize(&s->objectList);

    if (JS_WriteObjectRec(s, object))
        goto fail;
    if (JS_WriteObjectAtoms(s))
        goto fail;
    jsObjectListEnd(context, &s->objectList);
    context->Free(s->atomToIndex);
    context->Free(s->indexToAtom);
    *psize = s->dynamicBuffer.size;
    if (psabTable)
        *psabTable = s->sharedArrayBufferTable;
    if (psabTableLength)
        *psabTableLength = s->sharedArrayBufferTableLength;
    return s->dynamicBuffer.buffer;
 fail:
    jsObjectListEnd(context, &s->objectList);
    context->Free(s->atomToIndex);
    context->Free(s->indexToAtom);
    dynamicBufferFree(&s->dynamicBuffer);
    *psize = 0;
    if (psabTable)
        *psabTable = NULL;
    if (psabTableLength)
        *psabTableLength = 0;
    return NULL;
}

uint8_t *JSContext::WriteObject(size_t *psize, JSValueConst object, int flags)
{
    JSContext *context = this;
    return context->WriteObject2(psize, object, flags, NULL, NULL);
}

typedef struct BCReaderState {
    JSContext *context;
    ByteReader rd;
    uint32_t firstAtom;
    uint32_t indexToAtomCount;
    JSAtom *indexToAtom;
    int errorState;
    BOOL allowSharedArrayBuffer : 8;
    BOOL allowBytecode : 8;
    BOOL isRomData : 8;
    BOOL allowReference : 8;
    /* object references */
    JSObject **objects;
    int objectsCount;
    int objectsSize;

#ifdef DUMP_READ_OBJECT
    size_t positionLast;
    int level;
#endif
} BCReaderState;

#ifdef DUMP_READ_OBJECT
static void __attribute__((format(printf, 2, 3))) byteCodeReadTrace(BCReaderState *s, const char *format, ...) {
    JSRuntime *runtime = s->context->runtime;
    va_list ap;
    int i, n, n0;

    n = n0 = 0;
    if (s->rd.position() > s->positionLast || s->rd.position() == 0) {
        n0 = printf("%04x: ", (int)s->positionLast);
        n += n0;
    }
    for (i = 0; s->positionLast < s->rd.position(); i++) {
        if ((i & 7) == 0 && i > 0) {
            printf("\n%*s", n0, "");
            n = n0;
        }
        n += printf(" %02x", s->rd.buffer()[s->positionLast++]);
    }
    if (*format == '}')
        s->level--;
    if (n < 32 + s->level * 2) {
        printf("%*s", 32 + s->level * 2 - n, "");
    }
    va_start(ap, format);
    vfprintf(stdout, format, ap);
    va_end(ap);
    if (strchr(format, '{'))
        s->level++;
}
#else
#define byteCodeReadTrace(...)
#endif

static int byteCodeReadErrorEnd(BCReaderState *s)
{
    if (!s->errorState) {
        s->context->ThrowSyntaxError("read after the end of the buffer");
    }
    return s->errorState = -1;
}

static int byteCodeGetU8(BCReaderState *s, uint8_t *pval)
{
    if (unlikely(!s->rd.readU8(pval)))
        return byteCodeReadErrorEnd(s);
    return 0;
}

static int byteCodeGetU16(BCReaderState *s, uint16_t *pval)
{
    if (unlikely(!s->rd.readU16(pval)))
        return byteCodeReadErrorEnd(s);
    return 0;
}

static __maybe_unused int byteCodeGetU32(BCReaderState *s, uint32_t *pval)
{
    if (unlikely(!s->rd.readU32(pval)))
        return byteCodeReadErrorEnd(s);
    return 0;
}

static int byteCodeGetU64(BCReaderState *s, uint64_t *pval)
{
    if (unlikely(!s->rd.readU64(pval)))
        return byteCodeReadErrorEnd(s);
    return 0;
}

static int byteCodeGetLeb128(BCReaderState *s, uint32_t *pval)
{
    ByteSpan rest = s->rd.rest();
    int returnValue = getLeb128(pval, rest.data(), rest.data() + rest.size());
    if (unlikely(returnValue < 0 || !s->rd.skip(returnValue)))
        return byteCodeReadErrorEnd(s);
    return 0;
}

static int byteCodeGetSleb128(BCReaderState *s, int32_t *pval)
{
    ByteSpan rest = s->rd.rest();
    int returnValue = getSleb128(pval, rest.data(), rest.data() + rest.size());
    if (unlikely(returnValue < 0 || !s->rd.skip(returnValue)))
        return byteCodeReadErrorEnd(s);
    return 0;
}

/* XXX: used to read an `int` with a positive value */
static int byteCodeGetLeb128Int(BCReaderState *s, int *pval)
{
    return byteCodeGetLeb128(s, (uint32_t *)pval);
}

static int byteCodeGetLeb128U16(BCReaderState *s, uint16_t *pval)
{
    uint32_t value;
    if (byteCodeGetLeb128(s, &value)) {
        *pval = 0;
        return -1;
    }
    *pval = value;
    return 0;
}

static int byteCodeGetBuffer(BCReaderState *s, uint8_t *buffer, uint32_t bufferLength)
{
    if (bufferLength != 0) {
        if (unlikely(!buffer || !s->rd.read_bytes(buffer, bufferLength)))
            return byteCodeReadErrorEnd(s);
    }
    return 0;
}

static int byteCodeIndexToAtom(BCReaderState *s, JSAtom *patom, uint32_t index)
{
    JSAtom atom;

    if (__JS_AtomIsTaggedInt(index)) {
        atom = index;
    } else if (index < s->firstAtom) {
        atom = s->context->DupAtom(index);
    } else {
        index -= s->firstAtom;
        if (index >= s->indexToAtomCount) {
            s->context->ThrowSyntaxError("invalid atom index (pos=%u)",
                                (unsigned int)s->rd.position());
            *patom = JS_ATOM_NULL;
            return s->errorState = -1;
        }
        atom = s->context->DupAtom(s->indexToAtom[index]);
    }
    *patom = atom;
    return 0;
}

static int byteCodeGetAtom(BCReaderState *s, JSAtom *patom)
{
    uint32_t v;
    if (byteCodeGetLeb128(s, &v))
        return -1;
    if (v & 1) {
        *patom = __JS_AtomFromUInt32(v >> 1);
        return 0;
    } else {
        return byteCodeIndexToAtom(s, patom, v >> 1);
    }
}

static JSString *JS_ReadString(BCReaderState *s)
{
#ifdef DUMP_READ_OBJECT
    JSRuntime *runtime = s->context->runtime;
#endif
    uint32_t length;
    size_t size;
    BOOL isWideChar;
    JSString *p;

    if (byteCodeGetLeb128(s, &length))
        return NULL;
    isWideChar = length & 1;
    length >>= 1;
    if (length > JS_STRING_LEN_MAX) {
        s->context->ThrowInternalError("string too long");
        return NULL;
    }
    p = jsAllocateString(s->context, length, isWideChar);
    if (!p) {
        s->errorState = -1;
        return NULL;
    }
    size = (size_t)length << isWideChar;
    if (!s->rd.read_bytes(p->u.str8, size)) {
        byteCodeReadErrorEnd(s);
        s->context->runtime->FreeString(p);
        return NULL;
    }
    if (isWideChar) {
        if (isBe()) {
            uint32_t i;
            for (i = 0; i < length; i++)
                p->u.str16[i] = bswap16(p->u.str16[i]);
        }
    } else {
        p->u.str8[size] = '\0'; /* add the trailing zero for 8 bit strings */
    }
#ifdef DUMP_READ_OBJECT
    s->context->runtime->DumpString(p); printf("\n");
#endif
    return p;
}

static uint32_t byteCodeGetFlags(uint32_t flags, int *pidx, int n);

static int byteCodeGetVariableKind(BCReaderState *s, uint32_t v, JSVarKindEnum *pkind)
{
    if (v > (uint32_t)JSVarKindEnum::JS_VAR_USING_METHOD) {
        s->context->ThrowSyntaxError("invalid variable kind");
        return s->errorState = -1;
    }
    *pkind = (JSVarKindEnum)v;
    return 0;
}

static uint32_t byteCodeGetFlags(uint32_t flags, int *pidx, int n)
{
    uint32_t value;
    /* XXX: this does not work for n == 32 */
    value = (flags >> *pidx) & ((1U << n) - 1);
    *pidx += n;
    return value;
}

/* check that the bytecode is a sequence of valid opcodes whose operands
   are fully inside the buffer: the fixups below and the interpreter rely
   on it */

static int byteCodeGetOpnd(BCReaderState *s, uint32_t *pv)
{
    uint32_t v;
    if (byteCodeGetLeb128(s, &v))
        return -1;
    *pv = v == 0 ? IR_NO_REG : v - 1;
    return 0;
}

static int byteCodeIrError(BCReaderState *s)
{
    if (!s->errorState)
        s->context->ThrowSyntaxError("invalid bytecode");
    return s->errorState = -1;
}

/* read the register IR written by bc_put_ir through the checked builder */
static int JS_ReadFunctionIR(BCReaderState *s, JSFunctionBytecode *b,
                             int byteCodeOffset, uint32_t byteCodeLength)
{
    JSContext *context = s->context;
    JSRuntime *runtime = context->runtime;
    RegAllocator al = { runtime, jsVmAllocateCallback };
    IRFunc *f;
    uint32_t n, i, j, v;
    uint8_t v8;
    uint32_t *argumentValues = NULL, argumentValuesCap = 0;
    int returnValue = -1;

    if (s->isRomData) {
        /* the code is rebuilt in the heap: there is no room for it in a read-only function */
        context->ThrowSyntaxError("read-only bytecode is not supported");
        return s->errorState = -1;
    }
    b->byteCodeBuffer = (uint8_t *)(void *)((uint8_t*)b + byteCodeOffset);
    b->byteCodeLength = 0;
    f = (IRFunc *)runtime->Mallocz(sizeof(IRFunc));
    if (!f)
        return -1;
    f->initialize(al);
    if (byteCodeGetLeb128(s, &n) || n > IR_MAX_REGS)
        goto bad;
    for (i = 0; i < n; i++) {
        if (byteCodeGetU8(s, &v8))
            goto fail;
        if (v8 == 0 || v8 > (uint8_t)IRType::ref || f->newRegister((IRType)v8) == IR_NO_REG)
            goto bad;
    }
    if (byteCodeGetLeb128(s, &n) || n > IR_MAX_CONSTS)
        goto bad;
    for (i = 0; i < n; i++) {
        uint64_t payload;
        if (byteCodeGetU8(s, &v8))
            goto fail;
        if (v8 > (uint8_t)ConstKind::i64)
            goto bad;
        if ((ConstKind)v8 == ConstKind::atom) {
            JSAtom atom;
            uint32_t hi;
            uint32_t *na;
            if (byteCodeGetAtom(s, &atom))
                goto fail;
            na = (uint32_t *)runtime->Realloc(b->irAtoms, ((size_t)b->irNatoms + 1) * sizeof(uint32_t));
            if (!na) {
                context->FreeAtom(atom);
                goto fail;
            }
            b->irAtoms = na;
            b->irAtoms[b->irNatoms++] = atom;
            if (byteCodeGetLeb128(s, &hi))
                goto fail;
            payload = (uint64_t)atom | ((uint64_t)hi << 32);
        } else if (byteCodeGetU64(s, &payload)) {
            goto fail;
        }
        if (f->add_const((ConstKind)v8, payload) == ~0u)
            goto bad;
    }
    {
        uint32_t nlabels;
        uint32_t *lpos;
        if (byteCodeGetLeb128(s, &nlabels) || nlabels > IR_MAX_LABELS)
            goto bad;
        lpos = (uint32_t *)runtime->Mallocz(((size_t)nlabels + 1) * sizeof(uint32_t));
        if (!lpos)
            goto fail;
        for (i = 0; i < nlabels; i++) {
            if (byteCodeGetLeb128(s, &lpos[i]) || f->newLabel() == IR_NO_LABEL) {
                runtime->Free(lpos);
                goto bad;
            }
        }
        if (byteCodeGetLeb128(s, &n) || n > IR_MAX_INSTS) {
            runtime->Free(lpos);
            goto bad;
        }
        for (i = 0; i < n; i++) {
            uint32_t op, a, bb, c, k, label, callee, thisreg, sourceProgramCounter, argumentCount;
            int32_t imm;
            for (j = 0; j < nlabels; j++)
                if (lpos[j] == i + 1 && !f->bind(j))
                    break;
            if (j < nlabels) {
                runtime->Free(lpos);
                goto bad;
            }
            if (byteCodeGetLeb128(s, &op) || byteCodeGetOpnd(s, &a) || byteCodeGetOpnd(s, &bb) || byteCodeGetOpnd(s, &c) ||
                byteCodeGetSleb128(s, &imm) || byteCodeGetOpnd(s, &k) || byteCodeGetOpnd(s, &label) ||
                byteCodeGetOpnd(s, &callee) || byteCodeGetOpnd(s, &thisreg) || byteCodeGetLeb128(s, &sourceProgramCounter) ||
                byteCodeGetLeb128(s, &argumentCount)) {
                runtime->Free(lpos);
                goto fail;
            }
            if (op >= (uint32_t)IROp::count || argumentCount > IR_MAX_REGS) {
                runtime->Free(lpos);
                goto bad;
            }
            if (argumentCount > argumentValuesCap) {
                uint32_t *na = (uint32_t *)runtime->Realloc(argumentValues, (size_t)argumentCount * sizeof(uint32_t));
                if (!na) {
                    runtime->Free(lpos);
                    goto fail;
                }
                argumentValues = na;
                argumentValuesCap = argumentCount;
            }
            for (j = 0; j < argumentCount; j++) {
                if (byteCodeGetLeb128(s, &argumentValues[j])) {
                    runtime->Free(lpos);
                    goto fail;
                }
            }
            f->currentSourceProgramCounter = sourceProgramCounter;
            switch (op_info((uint16_t)op).cls) {
            case InstClass::RI: case InstClass::RRI:
                f->emitImm((IROp)op, a, bb, imm);
                break;
            case InstClass::RK: case InstClass::RRK:
                f->emitK((IROp)op, a, bb, k);
                break;
            case InstClass::J: case InstClass::RJ: case InstClass::RRJ:
                f->emit_jump((IROp)op, a, bb, label);
                break;
            case InstClass::CALL:
                f->emitCall((IROp)op, a, callee, thisreg, argumentValues, argumentCount, k);
                break;
            default:
                f->emit((IROp)op, a, bb, c);
                break;
            }
            if (!f->ok()) {
                runtime->Free(lpos);
                goto bad;
            }
        }
        for (j = 0; j < nlabels; j++)
            if (lpos[j] == n + 1 && !f->bind(j))
                break;
        runtime->Free(lpos);
        if (j < nlabels)
            goto bad;
    }
    /* the pc of an instruction is its index: the buffer only covers the indexes */
    if (byteCodeLength < f->ninsts + 2)
        goto bad;
    memset(b->byteCodeBuffer, OP_return_undef, byteCodeLength);
    b->byteCodeLength = (int)byteCodeLength;
    b->ir = f;
    f = NULL;
    returnValue = 0;
    goto done;
 bad:
    byteCodeIrError(s);
 fail:
 done:
    runtime->Free(argumentValues);
    if (f) {
        f->destroy();
        runtime->Free(f);
    }
    (void)v;
    return returnValue;
}

static JSValue JS_ReadBigInt(BCReaderState *s)
{
    uint32_t length, i, n;
    JSBigInt *p;
    jsLimbT v;
    uint8_t v8;
    
    if (byteCodeGetLeb128(s, &length))
        return JS_EXCEPTION;
    byteCodeReadTrace(s, "len=%" PRId64 "\n", (int64_t)length);
    if (length == 0) {
        /* zero case */
        byteCodeReadTrace(s, "}\n");
        return __JS_NewShortBigInt(s->context, 0);
    }
    p = jsBigintNew(s->context, (length - 1) / (JS_LIMB_BITS / 8) + 1);
    if (!p)
        return JS_EXCEPTION;
    for(i = 0; i < length / (JS_LIMB_BITS / 8); i++) {
#if JS_LIMB_BITS == 32
        if (byteCodeGetU32(s, &v))
            goto fail;
#else
        if (byteCodeGetU64(s, &v))
            goto fail;
#endif
        p->tab[i] = v;
    }
    n = length % (JS_LIMB_BITS / 8);
    if (n != 0) {
        int shift;
        v = 0;
        for(i = 0; i < n; i++) {
            if (byteCodeGetU8(s, &v8))
                goto fail;
            v |= (jsLimbT)v8 << (i * 8);
        }
        shift = JS_LIMB_BITS - n * 8;
        /* extend the sign */
        if (shift != 0) {
            v = (jsSlimbT)(v << shift) >> shift;
        }
        p->tab[p->length - 1] = v;
    }
    byteCodeReadTrace(s, "}\n");
    return JS_CompactBigInt(s->context, p);
 fail:
    s->context->Free(p);
    return JS_EXCEPTION;
}

static JSValue JS_ReadObjectRec(BCReaderState *s);

static int BC_add_object_ref1(BCReaderState *s, JSObject *p)
{
    if (s->allowReference) {
        if (jsExpandArray(s->context, &s->objects,
                            &s->objectsSize, s->objectsCount + 1))
            return -1;
        s->objects[s->objectsCount++] = p;
    }
    return 0;
}

static int BC_add_object_ref(BCReaderState *s, JSValueConst object)
{
    return BC_add_object_ref1(s, JS_VALUE_GET_OBJ(object));
}

static JSValue JS_ReadFunctionTag(BCReaderState *s)
{
    JSContext *context = s->context;
#ifdef DUMP_READ_OBJECT
    JSRuntime *runtime = context->runtime;
#endif
    JSFunctionBytecode byteCode, *b;
    JSValue object = JS_UNDEFINED;
    uint16_t v16;
    uint8_t v8;
    int index, i, local_count;
    int constantPoolOffset, byteCodeOffset;
    int closureVariableOffset, vardefsOffset;
    uint64_t functionSize;
    
    memset(&byteCode, 0, sizeof(byteCode));

    if (byteCodeGetU16(s, &v16))
        goto fail;
    index = 0;
    byteCode.hasPrototype = byteCodeGetFlags(v16, &index, 1);
    byteCode.hasSimpleParameterList = byteCodeGetFlags(v16, &index, 1);
    byteCode.isDerivedClassConstructor = byteCodeGetFlags(v16, &index, 1);
    byteCode.needHomeObject = byteCodeGetFlags(v16, &index, 1);
    byteCode.functionKind = byteCodeGetFlags(v16, &index, 2);
    byteCode.newTargetAllowed = byteCodeGetFlags(v16, &index, 1);
    byteCode.superCallAllowed = byteCodeGetFlags(v16, &index, 1);
    byteCode.superAllowed = byteCodeGetFlags(v16, &index, 1);
    byteCode.argumentsAllowed = byteCodeGetFlags(v16, &index, 1);
    byteCode.hasDebug = byteCodeGetFlags(v16, &index, 1);
    byteCode.isDirectOrIndirectEval = byteCodeGetFlags(v16, &index, 1);
    byteCode.readOnlyBytecode = s->isRomData;
    if (byteCodeGetU8(s, &v8))
        goto fail;
    byteCode.jsMode = v8;
    if (byteCodeGetAtom(s, &byteCode.func_name))  //@ atom leak if failure
        goto fail;
    if (byteCodeGetLeb128U16(s, &byteCode.arg_count))
        goto fail;
    if (byteCodeGetLeb128U16(s, &byteCode.variableCount))
        goto fail;
    if (byteCodeGetLeb128U16(s, &byteCode.definedArgumentCount))
        goto fail;
    if (byteCodeGetLeb128U16(s, &byteCode.stackSize))
        goto fail;
    if (byteCodeGetLeb128U16(s, &byteCode.variableReferenceCount))
        goto fail;
    if (byteCodeGetLeb128Int(s, &byteCode.closureVariableCount))
        goto fail;
    if (byteCodeGetLeb128Int(s, &byteCode.constantPoolCount))
        goto fail;
    if (byteCodeGetLeb128Int(s, &byteCode.byteCodeLength))
        goto fail;
    if (byteCodeGetLeb128Int(s, &local_count))
        goto fail;
    /* the writer always emits arg_count + var_count; freeing the function
       relies on it */
    if (local_count != byteCode.arg_count + byteCode.variableCount) {
        context->ThrowSyntaxError("invalid bytecode");
        s->errorState = -1;
        goto fail;
    }

    if (byteCode.hasDebug) {
        functionSize = sizeof(*b);
    } else {
        functionSize = offsetof(JSFunctionBytecode, debug);
    }
    constantPoolOffset = functionSize;
    functionSize += (uint64_t)byteCode.constantPoolCount * sizeof(*byteCode.constantPool);
    vardefsOffset = functionSize;
    functionSize += (uint64_t)local_count * sizeof(*byteCode.vardefs);
    closureVariableOffset = functionSize;
    functionSize += (uint64_t)byteCode.closureVariableCount * sizeof(*byteCode.closureVariable);
    byteCodeOffset = functionSize;
    if (!byteCode.readOnlyBytecode) {
        functionSize += byteCode.byteCodeLength;
    }

    if (functionSize > INT32_MAX)
        return context->ThrowOutOfMemory();

    b = (JSFunctionBytecode *)context->Mallocz(functionSize);
    if (!b)
        return JS_EXCEPTION;

    memcpy(b, &byteCode, offsetof(JSFunctionBytecode, debug));
    if (local_count != 0) {
        b->vardefs = (JSBytecodeVarDef *)(void *)((uint8_t*)b + vardefsOffset);
    }
    if (b->closureVariableCount != 0) {
        b->closureVariable = (JSClosureVar *)(void *)((uint8_t*)b + closureVariableOffset);
    }
    if (b->constantPoolCount != 0) {
        b->constantPool = (JSValue *)(void *)((uint8_t*)b + constantPoolOffset);
    }

    jsRegisterCode(b)->ref_count = 1;
    addGcObject(context->runtime, &b->header, JS_GC_OBJ_TYPE_FUNCTION_BYTECODE);

    object = JS_MKPTR(JS_TAG_FUNCTION_BYTECODE, b);

#ifdef DUMP_READ_OBJECT
    byteCodeReadTrace(s, "name: "); printAtom(s->context, b->func_name); printf("\n");
#endif
    byteCodeReadTrace(s, "args=%d vars=%d defargs=%d closures=%d cpool=%d\n",
                  b->arg_count, b->variableCount, b->definedArgumentCount,
                  b->closureVariableCount, b->constantPoolCount);
    byteCodeReadTrace(s, "stack=%d bclen=%d locals=%d\n",
                  b->stackSize, b->byteCodeLength, local_count);

    if (local_count != 0) {
        byteCodeReadTrace(s, "vars {\n");
        for(i = 0; i < local_count; i++) {
            JSBytecodeVarDef *variableDefinition = &b->vardefs[i];
            JSVarKindEnum vk;
            if (byteCodeGetAtom(s, &variableDefinition->var_name))
                goto fail;
            if (byteCodeGetLeb128Int(s, &variableDefinition->scopeNext))
                goto fail;
            variableDefinition->scopeNext--;
            if (byteCodeGetLeb128U16(s, &variableDefinition->variableReferenceIndex))
                goto fail;
            if (byteCodeGetU8(s, &v8))
                goto fail;
            index = 0;
            if (byteCodeGetVariableKind(s, byteCodeGetFlags(v8, &index, 4), &vk))
                goto fail;
            variableDefinition->variableKind = vk;
            variableDefinition->is_const = byteCodeGetFlags(v8, &index, 1);
            variableDefinition->isLexical = byteCodeGetFlags(v8, &index, 1);
            variableDefinition->isCaptured = byteCodeGetFlags(v8, &index, 1);
            variableDefinition->hasScope = byteCodeGetFlags(v8, &index, 1);
#ifdef DUMP_READ_OBJECT
            byteCodeReadTrace(s, "name: "); printAtom(s->context, variableDefinition->var_name); printf("\n");
#endif
        }
        byteCodeReadTrace(s, "}\n");
    }
    if (b->closureVariableCount != 0) {
        byteCodeReadTrace(s, "closure vars {\n");
        for(i = 0; i < b->closureVariableCount; i++) {
            JSClosureVar *closureVariableEntry = &b->closureVariable[i];
            JSVarKindEnum vk;
            int variableIndex;
            if (byteCodeGetAtom(s, &closureVariableEntry->var_name))
                goto fail;
            if (byteCodeGetLeb128Int(s, &variableIndex))
                goto fail;
            closureVariableEntry->variableIndex = variableIndex;
            if (byteCodeGetU16(s, &v16))
                goto fail;
            index = 0;
            closureVariableEntry->closureType = (JSClosureTypeEnum)byteCodeGetFlags(v16, &index, 3); /* all 8 values are valid */
            closureVariableEntry->is_const = byteCodeGetFlags(v16, &index, 1);
            closureVariableEntry->isLexical = byteCodeGetFlags(v16, &index, 1);
            if (byteCodeGetVariableKind(s, byteCodeGetFlags(v16, &index, 4), &vk))
                goto fail;
            closureVariableEntry->variableKind = vk;
#ifdef DUMP_READ_OBJECT
            byteCodeReadTrace(s, "name: "); printAtom(s->context, closureVariableEntry->var_name); printf("\n");
#endif
        }
        byteCodeReadTrace(s, "}\n");
    }
    {
        byteCodeReadTrace(s, "bytecode {\n");
        if (JS_ReadFunctionIR(s, b, byteCodeOffset, b->byteCodeLength))
            goto fail;
        byteCodeReadTrace(s, "}\n");
    }
    if (b->hasDebug) {
        /* read optional debug information */
        byteCodeReadTrace(s, "debug {\n");
        if (byteCodeGetAtom(s, &b->debug.filename))
            goto fail;
#ifdef DUMP_READ_OBJECT
        byteCodeReadTrace(s, "filename: "); printAtom(s->context, b->debug.filename); printf("\n");
#endif
        if (byteCodeGetLeb128Int(s, &b->debug.pc2lineLength))
            goto fail;
        if (b->debug.pc2lineLength) {
            b->debug.pc2lineBuffer = (uint8_t *)context->Mallocz(b->debug.pc2lineLength);
            if (!b->debug.pc2lineBuffer)
                goto fail;
            if (byteCodeGetBuffer(s, b->debug.pc2lineBuffer, b->debug.pc2lineLength))
                goto fail;
        }
        if (byteCodeGetLeb128Int(s, &b->debug.sourceLength))
            goto fail;
        if (b->debug.sourceLength) {
            byteCodeReadTrace(s, "source: %d bytes\n", b->debug.sourceLength);
            b->debug.source = (char *)context->Mallocz(b->debug.sourceLength);
            if (!b->debug.source)
                goto fail;
            if (byteCodeGetBuffer(s, (uint8_t *)b->debug.source, b->debug.sourceLength))
                goto fail;
        }
        byteCodeReadTrace(s, "}\n");
    }
    if (b->constantPoolCount != 0) {
        byteCodeReadTrace(s, "cpool {\n");
        for(i = 0; i < b->constantPoolCount; i++) {
            JSValue value;
            value = JS_ReadObjectRec(s);
            if (JS_IsException(value))
                goto fail;
            b->constantPool[i] = value;
        }
        byteCodeReadTrace(s, "}\n");
    }
    b->realm = context->DupContext();
    return object;
 fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue JS_ReadModule(BCReaderState *s)
{
    JSContext *context = s->context;
#ifdef DUMP_READ_OBJECT
    JSRuntime *runtime = context->runtime;
#endif
    JSValue object;
    JSModuleDef *m = NULL;
    JSAtom module_name;
    int i;
    uint8_t v8;

    if (byteCodeGetAtom(s, &module_name))
        goto fail;
#ifdef DUMP_READ_OBJECT
    byteCodeReadTrace(s, "name: "); printAtom(s->context, module_name); printf("\n");
#endif
    m = jsNewModuleDefinition(context, module_name);
    if (!m)
        goto fail;
    object = JS_NewModuleValue(context, m);
    if (byteCodeGetLeb128Int(s, &m->reqModuleEntriesCount))
        goto fail;
    if (m->reqModuleEntriesCount != 0) {
        m->reqModuleEntriesSize = m->reqModuleEntriesCount;
        m->reqModuleEntries = (JSReqModuleEntry *)context->MalloczArray(m->reqModuleEntriesSize, sizeof(m->reqModuleEntries[0]));
        if (!m->reqModuleEntries) {
            m->reqModuleEntriesCount = 0;  /* the array is not there: nothing to mark or free */
            m->reqModuleEntriesSize = 0;
            goto fail;
        }
        for(i = 0; i < m->reqModuleEntriesCount; i++) {
            JSReqModuleEntry *rme = &m->reqModuleEntries[i];
            JSValue value;
            if (byteCodeGetAtom(s, &rme->module_name))
                goto fail;
            value = JS_ReadObjectRec(s);
            if (JS_IsException(value))
                goto fail;
            rme->attributes = value;
        }
    }

    if (byteCodeGetLeb128Int(s, &m->exportEntriesCount))
        goto fail;
    if (m->exportEntriesCount != 0) {
        m->exportEntriesSize = m->exportEntriesCount;
        m->exportEntries = (JSExportEntry *)context->MalloczArray(m->exportEntriesSize, sizeof(m->exportEntries[0]));
        if (!m->exportEntries) {
            m->exportEntriesCount = 0;  /* the array is not there: nothing to mark or free */
            m->exportEntriesSize = 0;
            goto fail;
        }
        for(i = 0; i < m->exportEntriesCount; i++) {
            JSExportEntry *me = &m->exportEntries[i];
            if (byteCodeGetU8(s, &v8))
                goto fail;
            me->exportType = (JSExportTypeEnum)v8;
            if (me->exportType == JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL) {
                if (byteCodeGetLeb128Int(s, &me->u.local.variableIndex))
                    goto fail;
            } else {
                if (byteCodeGetLeb128Int(s, &me->u.reqModuleIndex))
                    goto fail;
                if (byteCodeGetAtom(s, &me->local_name))
                    goto fail;
            }
            if (byteCodeGetAtom(s, &me->export_name))
                goto fail;
        }
    }

    if (byteCodeGetLeb128Int(s, &m->starExportEntriesCount))
        goto fail;
    if (m->starExportEntriesCount != 0) {
        m->starExportEntriesSize = m->starExportEntriesCount;
        m->starExportEntries = (JSStarExportEntry *)context->MalloczArray(m->starExportEntriesSize, sizeof(m->starExportEntries[0]));
        if (!m->starExportEntries) {
            m->starExportEntriesCount = 0;  /* the array is not there: nothing to mark or free */
            m->starExportEntriesSize = 0;
            goto fail;
        }
        for(i = 0; i < m->starExportEntriesCount; i++) {
            JSStarExportEntry *se = &m->starExportEntries[i];
            if (byteCodeGetLeb128Int(s, &se->reqModuleIndex))
                goto fail;
        }
    }

    if (byteCodeGetLeb128Int(s, &m->importEntriesCount))
        goto fail;
    if (m->importEntriesCount != 0) {
        m->importEntriesSize = m->importEntriesCount;
        m->importEntries = (JSImportEntry *)context->MalloczArray(m->importEntriesSize, sizeof(m->importEntries[0]));
        if (!m->importEntries) {
            m->importEntriesCount = 0;  /* the array is not there: nothing to mark or free */
            m->importEntriesSize = 0;
            goto fail;
        }
        for(i = 0; i < m->importEntriesCount; i++) {
            JSImportEntry *mi = &m->importEntries[i];
            uint8_t v8;
            if (byteCodeGetLeb128Int(s, &mi->variableIndex))
                goto fail;
            if (byteCodeGetU8(s, &v8))
                goto fail;
            mi->isStar = (v8 != 0);
            if (byteCodeGetAtom(s, &mi->importName))
                goto fail;
            if (byteCodeGetLeb128Int(s, &mi->reqModuleIndex))
                goto fail;
        }
    }

    if (byteCodeGetU8(s, &v8))
        goto fail;
    m->hasTla = (v8 != 0);

    m->functionObject = JS_ReadObjectRec(s);
    if (JS_IsException(m->functionObject))
        goto fail;
    return object;
 fail:
    if (m) {
        context->FreeValue(JS_MKPTR(JS_TAG_MODULE, m));
    }
    return JS_EXCEPTION;
}

static JSValue JS_ReadObjectTag(BCReaderState *s)
{
    JSContext *context = s->context;
#ifdef DUMP_READ_OBJECT
    JSRuntime *runtime = context->runtime;
#endif
    JSValue object;
    uint32_t prop_count, i;
    JSAtom atom;
    JSValue value;
    int returnValue;

    object = context->NewObject();
    if (BC_add_object_ref(s, object))
        goto fail;
    if (byteCodeGetLeb128(s, &prop_count))
        goto fail;
    for(i = 0; i < prop_count; i++) {
        if (byteCodeGetAtom(s, &atom))
            goto fail;
#ifdef DUMP_READ_OBJECT
        byteCodeReadTrace(s, "propname: "); printAtom(s->context, atom); printf("\n");
#endif
        value = JS_ReadObjectRec(s);
        if (JS_IsException(value)) {
            context->FreeAtom(atom);
            goto fail;
        }
        returnValue = context->DefinePropertyValue(object, atom, value, JS_PROP_C_W_E);
        context->FreeAtom(atom);
        if (returnValue < 0)
            goto fail;
    }
    return object;
 fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue JS_ReadArray(BCReaderState *s, int tag)
{
    JSContext *context = s->context;
    JSValue object;
    uint32_t length, i;
    JSValue value;
    int returnValue, propertyFlags;
    BOOL is_template;

    object = context->NewArray();
    if (BC_add_object_ref(s, object))
        goto fail;
    is_template = ((BCTagEnum)tag == BCTagEnum::BC_TAG_TEMPLATE_OBJECT);
    if (byteCodeGetLeb128(s, &length))
        goto fail;
    for(i = 0; i < length; i++) {
        value = JS_ReadObjectRec(s);
        if (JS_IsException(value))
            goto fail;
        if (is_template)
            propertyFlags = JS_PROP_ENUMERABLE;
        else
            propertyFlags = JS_PROP_C_W_E;
        returnValue = context->DefinePropertyValueUint32(object, i, value,
                                           propertyFlags);
        if (returnValue < 0)
            goto fail;
    }
    if (is_template) {
        value = JS_ReadObjectRec(s);
        if (JS_IsException(value))
            goto fail;
        if (!JS_IsUndefined(value)) {
            returnValue = context->DefinePropertyValue(object, JS_ATOM_raw, value, 0);
            if (returnValue < 0)
                goto fail;
        }
        if (sealTemplateObject(context, object))
            goto fail;
    }
    return object;
 fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue JS_ReadTypedArray(BCReaderState *s)
{
    JSContext *context = s->context;
    JSValue object = JS_UNDEFINED, arrayBuffer = JS_UNDEFINED;
    uint8_t arrayTag;
    JSValueConst arguments[3];
    uint32_t offset, length, index;

    if (byteCodeGetU8(s, &arrayTag))
        return JS_EXCEPTION;
    if (arrayTag >= JS_TYPED_ARRAY_COUNT)
        return context->ThrowTypeError("invalid typed array");
    if (byteCodeGetLeb128(s, &length))
        return JS_EXCEPTION;
    if (byteCodeGetLeb128(s, &offset))
        return JS_EXCEPTION;
    /* XXX: this hack could be avoided if the typed array could be
       created before the array buffer */
    index = s->objectsCount;
    if (BC_add_object_ref1(s, NULL))
        goto fail;
    arrayBuffer = JS_ReadObjectRec(s);
    if (JS_IsException(arrayBuffer))
        return JS_EXCEPTION;
    if (!jsGetArrayBuffer(context, arrayBuffer)) {
        context->FreeValue(arrayBuffer);
        return JS_EXCEPTION;
    }
    arguments[0] = arrayBuffer;
    arguments[1] = context->NewInt64(offset);
    arguments[2] = context->NewInt64(length);
    object = jsTypedArrayConstructor(context, JS_UNDEFINED,
                                     3, arguments,
                                     JS_CLASS_UINT8C_ARRAY + arrayTag);
    if (JS_IsException(object))
        goto fail;
    if (s->allowReference) {
        s->objects[index] = JS_VALUE_GET_OBJ(object);
    }
    context->FreeValue(arrayBuffer);
    return object;
 fail:
    context->FreeValue(arrayBuffer);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue JS_ReadArrayBuffer(BCReaderState *s)
{
    JSContext *context = s->context;
    uint32_t byte_length, maximumByteLength;
    uint64_t maximumByteLengthU64, *pmaxByteLength = NULL;
    JSValue object;

    if (byteCodeGetLeb128(s, &byte_length))
        return JS_EXCEPTION;
    if (byteCodeGetLeb128(s, &maximumByteLength))
        return JS_EXCEPTION;
    if (maximumByteLength < byte_length)
        return context->ThrowTypeError("invalid array buffer");
    if (maximumByteLength != UINT32_MAX) {
        maximumByteLengthU64 = maximumByteLength;
        pmaxByteLength = &maximumByteLengthU64;
    }
    ByteSpan data;
    if (unlikely(!s->rd.take(byte_length, &data))) {
        byteCodeReadErrorEnd(s);
        return JS_EXCEPTION;
    }
    // makes a copy of the input
    object = jsArrayBufferConstructor3(context, JS_UNDEFINED,
                                       byte_length, pmaxByteLength,
                                       JS_CLASS_ARRAY_BUFFER,
                                       (uint8_t*)data.data(),
                                       jsArrayBufferFree, NULL,
                                       /*alloc_flag*/TRUE);
    if (JS_IsException(object))
        goto fail;
    if (BC_add_object_ref(s, object))
        goto fail;
    return object;
 fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue JS_ReadSharedArrayBuffer(BCReaderState *s)
{
    JSContext *context = s->context;
    uint32_t byte_length, maximumByteLength;
    uint64_t maximumByteLengthU64, *pmaxByteLength = NULL;
    uint8_t *data_ptr;
    JSValue object;
    uint64_t u64;

    if (byteCodeGetLeb128(s, &byte_length))
        return JS_EXCEPTION;
    if (byteCodeGetLeb128(s, &maximumByteLength))
        return JS_EXCEPTION;
    if (maximumByteLength < byte_length)
        return context->ThrowTypeError("invalid array buffer");
    if (maximumByteLength != UINT32_MAX) {
        maximumByteLengthU64 = maximumByteLength;
        pmaxByteLength = &maximumByteLengthU64;
    }
    if (byteCodeGetU64(s, &u64))
        return JS_EXCEPTION;
    data_ptr = (uint8_t *)(uintptr_t)u64;
    /* the SharedArrayBuffer is cloned */
    object = jsArrayBufferConstructor3(context, JS_UNDEFINED,
                                       byte_length, pmaxByteLength,
                                       JS_CLASS_SHARED_ARRAY_BUFFER,
                                       data_ptr,
                                       NULL, NULL, FALSE);
    if (JS_IsException(object))
        goto fail;
    if (BC_add_object_ref(s, object))
        goto fail;
    return object;
 fail:
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue JS_ReadDate(BCReaderState *s)
{
    JSContext *context = s->context;
    JSValue value, object = JS_UNDEFINED;

    value = JS_ReadObjectRec(s);
    if (JS_IsException(value))
        goto fail;
    if (!JS_IsNumber(value)) {
        context->ThrowTypeError("Number tag expected for date");
        goto fail;
    }
    object = context->NewObjectProtoClass(context->classPrototype[JS_CLASS_DATE],
                                 JS_CLASS_DATE);
    if (JS_IsException(object))
        goto fail;
    if (BC_add_object_ref(s, object))
        goto fail;
    JS_SetObjectData(context, object, value);
    return object;
 fail:
    context->FreeValue(value);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue JS_ReadObjectValue(BCReaderState *s)
{
    JSContext *context = s->context;
    JSValue value, object = JS_UNDEFINED;

    value = JS_ReadObjectRec(s);
    if (JS_IsException(value))
        goto fail;
    object = context->ToObject(value);
    if (JS_IsException(object))
        goto fail;
    if (BC_add_object_ref(s, object))
        goto fail;
    context->FreeValue(value);
    return object;
 fail:
    context->FreeValue(value);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static JSValue JS_ReadObjectRec(BCReaderState *s)
{
    JSContext *context = s->context;
    uint8_t tag;
    JSValue object = JS_UNDEFINED;

    if (context->runtime->CheckStackOverflow(0))
        return context->ThrowStackOverflow();

    if (byteCodeGetU8(s, &tag))
        return JS_EXCEPTION;

    byteCodeReadTrace(s, "%s {\n", byteCodeTagString[tag]);

    switch((BCTagEnum)tag) {
    case BCTagEnum::BC_TAG_NULL:
        object = JS_NULL;
        break;
    case BCTagEnum::BC_TAG_UNDEFINED:
        object = JS_UNDEFINED;
        break;
    case BCTagEnum::BC_TAG_BOOL_FALSE:
    case BCTagEnum::BC_TAG_BOOL_TRUE:
        object = context->NewBool((BCTagEnum)tag == BCTagEnum::BC_TAG_BOOL_TRUE);
        break;
    case BCTagEnum::BC_TAG_INT32:
        {
            int32_t value;
            if (byteCodeGetSleb128(s, &value))
                return JS_EXCEPTION;
            byteCodeReadTrace(s, "%d\n", value);
            object = context->NewInt32(value);
        }
        break;
    case BCTagEnum::BC_TAG_FLOAT64:
        {
            JSFloat64Union u;
            if (byteCodeGetU64(s, &u.u64))
                return JS_EXCEPTION;
            byteCodeReadTrace(s, "%g\n", u.d);
            object = __JS_NewFloat64(context, u.d);
        }
        break;
    case BCTagEnum::BC_TAG_STRING:
        {
            JSString *p;
            p = JS_ReadString(s);
            if (!p)
                return JS_EXCEPTION;
            object = JS_MKPTR(JS_TAG_STRING, p);
        }
        break;
    case BCTagEnum::BC_TAG_FUNCTION_BYTECODE:
        if (!s->allowBytecode)
            goto invalidTag;
        object = JS_ReadFunctionTag(s);
        break;
    case BCTagEnum::BC_TAG_MODULE:
        if (!s->allowBytecode)
            goto invalidTag;
        object = JS_ReadModule(s);
        break;
    case BCTagEnum::BC_TAG_OBJECT:
        object = JS_ReadObjectTag(s);
        break;
    case BCTagEnum::BC_TAG_ARRAY:
    case BCTagEnum::BC_TAG_TEMPLATE_OBJECT:
        object = JS_ReadArray(s, tag);
        break;
    case BCTagEnum::BC_TAG_TYPED_ARRAY:
        object = JS_ReadTypedArray(s);
        break;
    case BCTagEnum::BC_TAG_ARRAY_BUFFER:
        object = JS_ReadArrayBuffer(s);
        break;
    case BCTagEnum::BC_TAG_SHARED_ARRAY_BUFFER:
        if (!s->allowSharedArrayBuffer || !context->runtime->sharedArrayBufferFunctions.sharedArrayBufferDuplicate)
            goto invalidTag;
        object = JS_ReadSharedArrayBuffer(s);
        break;
    case BCTagEnum::BC_TAG_DATE:
        object = JS_ReadDate(s);
        break;
    case BCTagEnum::BC_TAG_OBJECT_VALUE:
        object = JS_ReadObjectValue(s);
        break;
    case BCTagEnum::BC_TAG_BIG_INT:
        object = JS_ReadBigInt(s);
        break;
    case BCTagEnum::BC_TAG_OBJECT_REFERENCE:
        {
            uint32_t value;
            if (!s->allowReference)
                return context->ThrowSyntaxError("object references are not allowed");
            if (byteCodeGetLeb128(s, &value))
                return JS_EXCEPTION;
            byteCodeReadTrace(s, "%u\n", value);
            if (value >= s->objectsCount || !s->objects[value]) {
                return context->ThrowSyntaxError("invalid object reference (%u >= %u)",
                                           value, s->objectsCount);
            }
            object = context->DupValue(JS_MKPTR(JS_TAG_OBJECT, s->objects[value]));
        }
        break;
    default:
    invalidTag:
        return context->ThrowSyntaxError("invalid tag (tag=%d pos=%u)",
                                   tag, (unsigned int)s->rd.position());
    }
    byteCodeReadTrace(s, "}\n");
    return object;
}

static int JS_ReadObjectAtoms(BCReaderState *s)
{
    uint8_t v8;
    JSString *p;
    int i;
    JSAtom atom;

    if (byteCodeGetU8(s, &v8))
        return -1;
    if (v8 != BC_VERSION) {
        s->context->ThrowSyntaxError("invalid version (%d expected=%d)",
                            v8, BC_VERSION);
        return -1;
    }
    if (byteCodeGetLeb128(s, &s->indexToAtomCount))
        return -1;

    byteCodeReadTrace(s, "%d atom indexes {\n", s->indexToAtomCount);

    if (s->indexToAtomCount != 0) {
        s->indexToAtom = (JSAtom *)s->context->MalloczArray(s->indexToAtomCount,
                                          sizeof(s->indexToAtom[0]));
        if (!s->indexToAtom)
            return s->errorState = -1;
    }
    for(i = 0; i < s->indexToAtomCount; i++) {
        p = JS_ReadString(s);
        if (!p)
            return -1;
        atom = JS_NewAtomStr(s->context, p);
        if (atom == JS_ATOM_NULL)
            return s->errorState = -1;
        s->indexToAtom[i] = atom;
        if (s->isRomData && (atom != (i + s->firstAtom)))
            s->isRomData = FALSE; /* atoms must be relocated */
    }
    byteCodeReadTrace(s, "}\n");
    return 0;
}

static void byteCodeReaderFree(BCReaderState *s)
{
    int i;
    if (s->indexToAtom) {
        for(i = 0; i < s->indexToAtomCount; i++) {
            s->context->FreeAtom(s->indexToAtom[i]);
        }
        s->context->Free(s->indexToAtom);
    }
    s->context->Free(s->objects);
}

JSValue JSContext::ReadObject(const uint8_t *buffer, size_t bufferLength, int flags)
{
    JSContext *context = this;
    BCReaderState ss, *s = &ss;
    JSValue object;

    context->binaryObjectCount += 1;
    context->binaryObjectSize += bufferLength;

    *s = BCReaderState();
    s->context = context;
    s->rd = ByteReader(ByteSpan(buffer, bufferLength));
    s->allowBytecode = ((flags & JS_READ_OBJ_BYTECODE) != 0);
    s->isRomData = ((flags & JS_READ_OBJ_ROM_DATA) != 0);
    s->allowSharedArrayBuffer = ((flags & JS_READ_OBJ_SAB) != 0);
    s->allowReference = ((flags & JS_READ_OBJ_REFERENCE) != 0);
    if (s->allowBytecode)
        s->firstAtom = JS_ATOM_END;
    else
        s->firstAtom = 1;
    if (JS_ReadObjectAtoms(s)) {
        object = JS_EXCEPTION;
    } else {
        object = JS_ReadObjectRec(s);
    }
    byteCodeReaderFree(s);
    return object;
}
