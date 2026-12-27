/*
 * QuickJS Javascript Engine
 *
 * Map, Set, WeakMap and WeakSet
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* Set/Map/WeakSet/WeakMap */

BOOL jsWeakrefIsTarget(JSValueConst value)
{
    switch (value.tag()) {
    case JS_TAG_OBJECT:
        return TRUE;
    case JS_TAG_SYMBOL:
        {
            JSAtomStruct *p = (JSAtomStruct *)value.asPointer();
            if (p->atomType == JS_ATOM_TYPE_SYMBOL &&
                p->hash != JS_ATOM_HASH_PRIVATE)
                return TRUE;
        }
        break;
    default:
        break;
    }
    return FALSE;
}

/* JS_UNDEFINED is considered as a live weakref */
/* XXX: add a specific JSWeakRef value type ? */
BOOL jsWeakrefIsLive(JSValueConst value)
{
    void *p;
    if (JS_IsUndefined(value))
        return TRUE;
    p = value.asPointer();
    return (jsRegisterCode(p)->ref_count != 0);
}

/* 'val' can be JS_UNDEFINED */
void JSRuntime::WeakrefFree(JSValue value)
{
    JSRuntime *runtime = this;
    if (value.tag() == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(value);
        assert(p->weakrefCount >= 1);
        p->weakrefCount--;
        /* 'mark' is tested to avoid freeing the object structure when
           it is about to be freed in a cycle or in
           free_zero_refcount() */
        if (p->weakrefCount == 0 && jsRegisterCode(p)->ref_count == 0 &&
            jsRegisterCode(p)->mark == 0) {
            runtime->Free(p);
        }
    } else if (value.tag() == JS_TAG_SYMBOL) {
        JSString *p = JS_VALUE_GET_STRING(value);
        assert(p->hash >= 1);
        p->hash--;
        if (p->hash == 0 && jsRegisterCode(p)->ref_count == 0) {
            /* can remove the dummy structure */
            runtime->Free(p);
        }
    }
}

/* val must be an object, a symbol or undefined (see
   js_weakref_is_target). */
JSValue jsWeakrefNew(JSContext *context, JSValueConst value)
{
    if (value.tag() == JS_TAG_OBJECT) {
        JSObject *p = JS_VALUE_GET_OBJ(value);
        p->weakrefCount++;
    } else if (value.tag() == JS_TAG_SYMBOL) {
        JSString *p = JS_VALUE_GET_STRING(value);
        /* XXX: could return an exception if too many references */
        assert(p->hash < JS_ATOM_HASH_MASK - 2);
        p->hash++;
    } else {
        assert(JS_IsUndefined(value));
    }
    return (JSValue)value;
}

#define MAGIC_SET (1 << 0)
#define MAGIC_WEAK (1 << 1)

static JSValue jsMapConstructor(JSContext *context, JSValueConst new_target,
                                  int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSMapState *s;
    JSValue object, adder = JS_UNDEFINED, iterator = JS_UNDEFINED, nextMethod = JS_UNDEFINED;
    JSValueConst array;
    BOOL isSet, isWeak;

    isSet = magic & MAGIC_SET;
    isWeak = ((magic & MAGIC_WEAK) != 0);
    object = context->CreateFromConstructor(new_target, JS_CLASS_MAP + magic);
    if (JS_IsException(object))
        return JS_EXCEPTION;
    s = (JSMapState *)context->Mallocz(sizeof(*s));
    if (!s)
        goto fail;
    initializeListHead(&s->iterators);
    s->isWeak = isWeak;
    if (isWeak) {
        s->weakrefHeader.weakrefType = JSWeakRefHeaderTypeEnum::JS_WEAKREF_TYPE_MAP;
        listAddTail(&s->weakrefHeader.link, &context->runtime->weakrefList);
    }
    JS_SetOpaque(object, s);
    s->hashBits = 1;
    s->hashSize = 1U << s->hashBits;
    s->hash_table = (uint32_t *)context->MalloczArray(s->hashSize, sizeof(s->hash_table[0]));
    if (!s->hash_table)
        goto fail;
    s->recordCountThreshold = 4;

    array = JS_UNDEFINED;
    if (argumentCount > 0)
        array = argumentValues[0];
    if (!JS_IsUndefined(array) && !JS_IsNull(array)) {
        JSValue item, returnValue;
        BOOL done;

        adder = context->GetProperty(object, isSet ? JS_ATOM_add : JS_ATOM_set);
        if (JS_IsException(adder))
            goto fail;
        if (!JS_IsFunction(context, adder)) {
            context->ThrowTypeError("set/add is not a function");
            goto fail;
        }

        iterator = context->GetIterator(array, FALSE);
        if (JS_IsException(iterator))
            goto fail;
        nextMethod = context->GetProperty(iterator, JS_ATOM_next);
        if (JS_IsException(nextMethod))
            goto fail;

        for(;;) {
            item = context->IteratorNext(iterator, nextMethod, &done);
            if (JS_IsException(item))
                goto fail;
            if (done)
                break;
            if (isSet) {
                returnValue = context->Call(adder, object, 1, (JSValueConst *)&item);
                if (JS_IsException(returnValue)) {
                    context->FreeValue(item);
                    goto failClose;
                }
            } else {
                JSValue key, value;
                JSValueConst arguments[2];
                key = JS_UNDEFINED;
                value = JS_UNDEFINED;
                if (!JS_IsObject(item)) {
                    context->ThrowTypeErrorNotAnObject();
                    goto fail1;
                }
                key = context->GetPropertyUint32(item, 0);
                if (JS_IsException(key))
                    goto fail1;
                value = context->GetPropertyUint32(item, 1);
                if (JS_IsException(value))
                    goto fail1;
                arguments[0] = key;
                arguments[1] = value;
                returnValue = context->Call(adder, object, 2, arguments);
                if (JS_IsException(returnValue)) {
                fail1:
                    context->FreeValue(item);
                    context->FreeValue(key);
                    context->FreeValue(value);
                    goto failClose;
                }
                context->FreeValue(key);
                context->FreeValue(value);
            }
            context->FreeValue(returnValue);
            context->FreeValue(item);
        }
        context->FreeValue(nextMethod);
        context->FreeValue(iterator);
        context->FreeValue(adder);
    }
    return object;
 failClose:
    /* close the iterator object, preserving pending exception */
    context->IteratorClose(iterator, TRUE);
 fail:
    context->FreeValue(nextMethod);
    context->FreeValue(iterator);
    context->FreeValue(adder);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

/* XXX: could normalize strings to speed up comparison */
static JSValue mapNormalizeKey(JSContext *context, JSValue key)
{
    uint32_t tag = key.tag();
    /* convert -0.0 to +0.0 */
    if (JS_TAG_IS_FLOAT64(tag) && key.asFloat64() == 0.0) {
        key = context->NewInt32(0);
    }
    return key;
}

static JSValueConst mapNormalizeKeyConst(JSContext *context, JSValueConst key)
{
    return (JSValueConst)mapNormalizeKey(context, (JSValue)key);
}

/* hash multipliers, same as the Linux kernel (see Knuth vol 3,
   section 6.4, exercise 9) */
#define HASH_MUL32 0x61C88647
#define HASH_MUL64 UINT64_C(0x61C8864680B583EB)

static uint32_t mapHash32(uint32_t a, int hashBits)
{
    return (a * HASH_MUL32) >> (32 - hashBits);
}

static uint32_t mapHash64(uint64_t a, int hashBits)
{
    return (a * HASH_MUL64) >> (64 - hashBits);
}

static uint32_t mapHashPointer(uintptr_t a, int hashBits)
{
#ifdef JS_PTR64
    return mapHash64(a, hashBits);
#else
    return mapHash32(a, hashBits);
#endif
}

/* XXX: better hash ? */
/* precondition: 1 <= hash_bits <= 32 */
static uint32_t mapHashKey(JSValueConst key, int hashBits)
{
    uint32_t tag = key.normTag();
    uint32_t h;
    double d;
    JSBigInt *p;
    JSBigIntBuf buffer;
    
    switch((int)(tag)) {
    case JS_TAG_BOOL:
        h = mapHash32(key.as_int() ^ JS_TAG_BOOL, hashBits);
        break;
    case JS_TAG_STRING:
        h = mapHash32(hashString(JS_VALUE_GET_STRING(key), 0) ^ JS_TAG_STRING, hashBits);
        break;
    case JS_TAG_STRING_ROPE:
        h = mapHash32(hashStringRope(key, 0) ^ JS_TAG_STRING, hashBits);
        break;
    case JS_TAG_OBJECT:
    case JS_TAG_SYMBOL:
        h = mapHashPointer((uintptr_t)key.asPointer() ^ tag, hashBits);
        break;
    case JS_TAG_INT:
        d = key.as_int();
        goto hashFloat64;
    case JS_TAG_FLOAT64:
        d = key.asFloat64();
        /* normalize the NaN */
        if (isnan(d))
            d = JS_FLOAT64_NAN;
    hashFloat64:
        h = mapHash64(float64AsUint64(d) ^ JS_TAG_FLOAT64, hashBits);
        break;
    case JS_TAG_SHORT_BIG_INT:
        p = jsBigintSetShort(&buffer, key);
        goto hashBigint;
    case JS_TAG_BIG_INT:
        p = (JSBigInt *)key.asPointer();
    hashBigint:
        {
            int i;
            h = 1;
            for(i = p->length - 1; i >= 0; i--) {
                h = h * 263 + p->tab[i];
            }
            /* the final step is necessary otherwise h mod n only
               depends of p->tab[i] mod n */
            h = mapHash32(h ^ JS_TAG_BIG_INT, hashBits);
        }
        break;
    default:
        h = 0;
        break;
    }
    return h;
}

static JSMapRecord *mapFindRecord(JSContext *context, JSMapState *s,
                                    JSValueConst key)
{
    JSMapRecord *mr;
    uint32_t h;
    h = mapHashKey(key, s->hashBits);
    for(h = s->hash_table[h]; h != 0; h = mr->hashNext) {
        mr = &s->records[h - 1];
        if (s->isWeak && !jsWeakrefIsLive(mr->key)) {
            /* cannot match */
        } else {
            if (jsSameValueZero(context, mr->key, key))
                return mr;
        }
    }
    return NULL;
}

static void mapHashResize(JSContext *context, JSMapState *s)
{
    uint32_t newHashSize, h, *newHashTable;
    int newHashBits, i;
    JSMapRecord *mr;

    /* XXX: no reporting of memory allocation failure */
    newHashBits = minimumInt(s->hashBits + 1, 31);
    newHashSize = 1U << newHashBits;
    newHashTable = (uint32_t *)context->ReallocArray(s->hash_table,
                                      newHashSize, sizeof(newHashTable[0]), NULL);
    if (!newHashTable)
        return;

    memset(newHashTable, 0, sizeof(newHashTable[0]) * newHashSize);

    for(i = 0; i < s->recordTotal; i++) {
        mr = &s->records[i];
        if (JS_IsUninitialized(mr->key))
            continue;
        h = mapHashKey(mr->key, newHashBits);
        mr->hashNext = newHashTable[h];
        newHashTable[h] = i + 1;
    }
    s->hash_table = newHashTable;
    s->hashBits = newHashBits;
    s->hashSize = newHashSize;
    s->recordCountThreshold = newHashSize * 2;
}

static int mapIteratorCompare(const void *p1, const void *p2, void *opaque)
{
    JSMapIteratorData *it1 = *(JSMapIteratorData **)p1;
    JSMapIteratorData *it2 = *(JSMapIteratorData **)p2;
    return (it1->index > it2->index) - (it1->index < it2->index);
}

static void mapUpdateIterators(JSMapIteratorData **iterators, size_t *pidx, size_t iteratorCount,
                                 int oldIndex, int newIndex)
{
    size_t index = *pidx;
    while (index < iteratorCount) {
        JSMapIteratorData *it = iterators[index];
        /* Note: this code also works with it->idx = -1 which is kept
           to -1 as new_idx = 0 in this case */
        if (it->index < oldIndex) {
            /* before: modify and skip */
            it->index = newIndex - 1;
            index++;
        } else if (it->index == oldIndex) {
            /* equal: modify and skip */
            it->index = newIndex;
            index++;
        } else {
            break;
        }
    }
    *pidx = index;
}

static void mapCompact(JSContext *context, JSMapState *s)
{
    int i, j;
    JSMapRecord *mr, *mr1;
    uint32_t h;
    JSMapRecord *newRecords;
    JSMapIteratorData **iterators;
    size_t iteratorCount, index;
    struct listHead *el;
    
    memset(s->hash_table, 0, sizeof(s->hash_table[0]) * s->hashSize);

    /* sort the iterators by increasing JSMapIteratorData.idx in 'iterators' */
    iteratorCount = 0;
    listForEach(el, &s->iterators) {
        iteratorCount++;
    }
    if (iteratorCount > 0) {
        iterators = (JSMapIteratorData **)context->MallocArray(iteratorCount, sizeof(iterators[0]));
        if (!iterators)
            return;
        
        index = 0;
        listForEach(el, &s->iterators) {
            JSMapIteratorData *it = listEntry(el, JSMapIteratorData, link);
            iterators[index++] = it;
        }
        
        rqsort(iterators, iteratorCount, sizeof(iterators[0]), mapIteratorCompare, NULL);
    } else {
        iterators = NULL;
    }

    index = 0;
    j = 0;
    for(i = 0; i < s->recordTotal; i++) {
        mr = &s->records[i];
        if (JS_IsUninitialized(mr->key))
            continue;
        mapUpdateIterators(iterators, &index, iteratorCount, i, j);
        mr1 = &s->records[j++];
        mr1->key = mr->key;
        mr1->value = mr->value;
        h = mapHashKey(mr1->key, s->hashBits);
        mr1->hashNext = s->hash_table[h];
        s->hash_table[h] = j; /* index + 1 */
    }
    /* if there are iterators left, they are not closed, hence they
       did not reach the end of the Map/Set */
    for(; index < iteratorCount; index++)
        iterators[index]->index = j - 1;
    
    context->Free(iterators);
    
    s->recordTotal = j;
    s->deletedRecordCount = 0;

    /* reduce the size of the records */
    newRecords = (JSMapRecord *)context->Realloc(s->records, jsArraySize(s->recordTotal, sizeof(s->records[0])));
    if (newRecords || s->recordTotal == 0) {
        s->records = newRecords;
        s->recordSize = s->recordTotal;
    }
}

/* compact the deleted records if there are too many ones */
static void mapTryCompact(JSContext *context, JSMapState *s)
{
    if (unlikely(s->deletedRecordCount >= 8 &&
                 s->deletedRecordCount >= s->recordTotal / 2)) {
        mapCompact(context, s);
    }
}

static JSMapRecord *mapAddRecord(JSContext *context, JSMapState *s,
                                   JSValueConst key)
{
    uint32_t h;
    JSMapRecord *mr;

    if (unlikely(s->recordTotal >= INT32_MAX)) {
        context->ThrowOutOfMemory();
        return NULL;
    }
    if (jsExpandArrayMinimum(context, &s->records, &s->recordSize, s->recordTotal + 1, 4))
        return NULL;
    mr = &s->records[s->recordTotal++];
    if (s->isWeak) {
        mr->key = jsWeakrefNew(context, key);
    } else {
        mr->key = context->DupValue(key);
    }
    h = mapHashKey(key, s->hashBits);
    mr->hashNext = s->hash_table[h];
    s->hash_table[h] = s->recordTotal; /* index + 1 */
    if (unlikely(s->recordTotal >= s->recordCountThreshold)) {
        mapHashResize(context, s);
    }
    return mr;
}

static JSMapRecord *setAddRecord(JSContext *context, JSMapState *s,
                                   JSValueConst key)
{
    JSMapRecord *mr;
    mr = mapAddRecord(context, s, key);
    if (!mr)
        return NULL;
    mr->value = JS_UNDEFINED;
    return mr;
}

/* warning: the record must be removed from the hash table before */
static void mapDeleteRecordInternal(JSRuntime *runtime, JSMapState *s, JSMapRecord *mr)
{
    if (s->isWeak) {
        runtime->WeakrefFree(mr->key);
    } else {
        runtime->FreeValue(mr->key);
    }
    runtime->FreeValue(mr->value);
    mr->key = JS_UNINITIALIZED;
    mr->value = JS_UNDEFINED;
    s->deletedRecordCount++;
}

void mapDeleteWeakrefs(JSRuntime *runtime, JSWeakRefHeader *wh)
{
    JSMapState *s = containerOf(wh, JSMapState, weakrefHeader);
    JSMapRecord *mr1;
    uint32_t h, i, *phashNext;

    for(i = 0; i < s->recordTotal; i++) {
        JSMapRecord *mr = &s->records[i];
        if (JS_IsUninitialized(mr->key))
            continue;
        if (!jsWeakrefIsLive(mr->key)) {

            /* even if key is not live it can be hashed as a pointer */
            h = mapHashKey(mr->key, s->hashBits);
            phashNext = &s->hash_table[h];
            for(;;) {
                h = *phashNext;
                /* the entry may already be removed from the hash
                   table if the map was resized */
                if (h == 0)
                    goto done; 
                mr1 = &s->records[h - 1];
                if (mr1 == mr)
                    break;
                phashNext = &mr1->hashNext;
            }
            /* remove from the hash table */
            *phashNext = mr1->hashNext;
        done:
            mapDeleteRecordInternal(runtime, s, mr);
        }
    }
    /* XXX: call map_try_compact() ? */
}

static JSValue jsMapSet(JSContext *context, JSValueConst thisValue,
                          int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSMapState *s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_MAP + magic);
    JSMapRecord *mr;
    JSValueConst key, value;

    if (!s)
        return JS_EXCEPTION;
    key = mapNormalizeKeyConst(context, argumentValues[0]);
    if (s->isWeak && !jsWeakrefIsTarget(key))
        return context->ThrowTypeError("invalid value used as %s key", (magic & MAGIC_SET) ? "WeakSet" : "WeakMap");
    if (magic & MAGIC_SET)
        value = JS_UNDEFINED;
    else
        value = argumentValues[1];
    mr = mapFindRecord(context, s, key);
    if (mr) {
        context->FreeValue(mr->value);
    } else {
        mr = mapAddRecord(context, s, key);
        if (!mr)
            return JS_EXCEPTION;
    }
    mr->value = context->DupValue(value);
    return context->DupValue(thisValue);
}

static JSValue jsMapGet(JSContext *context, JSValueConst thisValue,
                          int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSMapState *s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_MAP + magic);
    JSMapRecord *mr;
    JSValueConst key;

    if (!s)
        return JS_EXCEPTION;
    key = mapNormalizeKeyConst(context, argumentValues[0]);
    mr = mapFindRecord(context, s, key);
    if (!mr)
        return JS_UNDEFINED;
    else
        return context->DupValue(mr->value);
}

/* return JS_TRUE or JS_FALSE */
static JSValue mapDeleteRecord(JSContext *context, JSMapState *s, JSValueConst key)
{
    JSMapRecord *mr;
    uint32_t h, *phashNext;

    key = mapNormalizeKeyConst(context, key);
    
    h = mapHashKey(key, s->hashBits);
    phashNext = &s->hash_table[h];
    for(;;) {
        h = *phashNext;
        if (h == 0)
            return JS_FALSE;
        mr = &s->records[h - 1];
        if ((s->isWeak && !jsWeakrefIsLive(mr->key))) {
            /* not valid */
        } else {
            if (jsSameValueZero(context, mr->key, key))
                break;
        }
        phashNext = &mr->hashNext;
    }

    /* remove from the hash table */
    *phashNext = mr->hashNext;
    
    mapDeleteRecordInternal(context->runtime, s, mr);
    mapTryCompact(context, s);
    return JS_TRUE;
}

static JSValue js_map_getOrInsert(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues, int magic)
{
    BOOL computed = magic & 1;
    JSClassID class_id = magic >> 1;
    JSMapState *s = (JSMapState *)context->GetOpaque2(thisValue, class_id);
    JSMapRecord *mr;
    JSValueConst key;
    JSValue value;

    if (!s)
        return JS_EXCEPTION;
    if (computed && !JS_IsFunction(context, argumentValues[1]))
        return context->ThrowTypeError("not a function");
    key = mapNormalizeKeyConst(context, argumentValues[0]);
    if (s->isWeak && !jsWeakrefIsTarget(key))
        return context->ThrowTypeError("invalid value used as WeakMap key");
    mr = mapFindRecord(context, s, key);
    if (!mr) {
        if (computed) {
            value = context->Call(argumentValues[1], JS_UNDEFINED, 1, &key);
            if (JS_IsException(value))
                return JS_EXCEPTION;
            mapDeleteRecord(context, s, key);
        } else {
            value = context->DupValue(argumentValues[1]);
        }
        mr = mapAddRecord(context, s, key);
        if (!mr) {
            context->FreeValue(value);
            return JS_EXCEPTION;
        }
        mr->value = value;
    }
    return context->DupValue(mr->value);
}

static JSValue jsMapHas(JSContext *context, JSValueConst thisValue,
                          int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSMapState *s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_MAP + magic);
    JSMapRecord *mr;
    JSValueConst key;

    if (!s)
        return JS_EXCEPTION;
    key = mapNormalizeKeyConst(context, argumentValues[0]);
    mr = mapFindRecord(context, s, key);
    return context->NewBool(mr != NULL);
}

static JSValue jsMapDelete(JSContext *context, JSValueConst thisValue,
                             int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSMapState *s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_MAP + magic);
    if (!s)
        return JS_EXCEPTION;
    return mapDeleteRecord(context, s, argumentValues[0]);
}

static JSValue jsMapClear(JSContext *context, JSValueConst thisValue,
                            int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSMapState *s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_MAP + magic);
    int i;
    JSMapRecord *mr;

    if (!s)
        return JS_EXCEPTION;

    /* remove from the hash table */
    memset(s->hash_table, 0, sizeof(s->hash_table[0]) * s->hashSize);
    for(i = 0; i < s->recordTotal; i++) {
        mr = &s->records[i];
        if (JS_IsUninitialized(mr->key))
            continue;
        mapDeleteRecordInternal(context->runtime, s, mr);
    }
    mapTryCompact(context, s);
    return JS_UNDEFINED;
}

static JSValue jsMapGetSize(JSContext *context, JSValueConst thisValue, int magic)
{
    JSMapState *s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_MAP + magic);
    if (!s)
        return JS_EXCEPTION;
    return context->NewUint32(mapGetSize(s));
}

/* 'obj' must be a Set or Map */
static JSMapIteratorData *jsCreateMapIteratorInternal(JSContext *context, JSValueConst object, int kind)
{
    JSMapIteratorData *it;
    JSObject *p = JS_VALUE_GET_OBJ(object);
    JSMapState *s = p->u.mapState;

    it = (JSMapIteratorData *)context->Malloc(sizeof(*it));
    if (!it)
        return NULL;
    it->object = context->DupValue(object);
    it->kind = (JSIteratorKindEnum)kind;
    it->index = -1;
    listAddTail(&it->link, &s->iterators);
    return it;
}

void JSRuntime::FreeMapIteratorInternal(JSMapIteratorData *it)
{
    JSRuntime *runtime = this;
    /* During the GC sweep phase the Map finalizer may be
       called before the Map iterator finalizer */
    if (it->link.next)
        listDel(&it->link);
    runtime->FreeValue(it->object);
    runtime->Free(it);
}

static JSValue js_map_forEach(JSContext *context, JSValueConst thisValue,
                              int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSMapState *s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_MAP + magic);
    JSValueConst func, thisArgument;
    JSValue returnValue, arguments[3];
    JSMapRecord *mr;
    JSMapIteratorData *it;

    if (!s)
        return JS_EXCEPTION;
    func = argumentValues[0];
    if (argumentCount > 1)
        thisArgument = argumentValues[1];
    else
        thisArgument = JS_UNDEFINED;
    if (checkFunction(context, func))
        return JS_EXCEPTION;
    /* we add an explicit iterator so that the index is updated when
       the map is compacted */
    it = jsCreateMapIteratorInternal(context, thisValue, JS_ITERATOR_KIND_VALUE);
    if (!it)
        return JS_EXCEPTION;
    for(;;) {
        it->index++;
        if (it->index >= s->recordTotal)
            break;
        mr = &s->records[it->index];
        if (!JS_IsUninitialized(mr->key)) {
            /* must duplicate in case the record is deleted */
            arguments[1] = context->DupValue(mr->key);
            if (magic)
                arguments[0] = arguments[1];
            else
                arguments[0] = context->DupValue(mr->value);
            arguments[2] = (JSValue)thisValue;
            returnValue = context->Call(func, thisArgument, 3, (JSValueConst *)arguments);
            context->FreeValue(arguments[0]);
            if (!magic)
                context->FreeValue(arguments[1]);
            if (JS_IsException(returnValue)) {
                context->runtime->FreeMapIteratorInternal(it);
                return JS_EXCEPTION;
            }
            context->FreeValue(returnValue);
        }
    }
    context->runtime->FreeMapIteratorInternal(it);
    return JS_UNDEFINED;
}

JSValue js_object_groupBy(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues, int isMap)
{
    JSValueConst cb, arguments[2];
    JSValue result, iterator, next, groups, key, v, property;
    JSAtom keyAtom = JS_ATOM_NULL;
    int64_t index;
    BOOL done;

    // "is function?" check must be observed before argv[0] is accessed
    cb = argumentValues[1];
    if (checkFunction(context, cb))
        return JS_EXCEPTION;

    iterator = context->GetIterator(argumentValues[0], /*is_async*/FALSE);
    if (JS_IsException(iterator))
        return JS_EXCEPTION;

    key = JS_UNDEFINED;
    keyAtom = JS_ATOM_NULL;
    v = JS_UNDEFINED;
    property = JS_UNDEFINED;
    groups = JS_UNDEFINED;

    next = context->GetProperty(iterator, JS_ATOM_next);
    if (JS_IsException(next))
        goto exception;

    if (isMap) {
        groups = jsMapConstructor(context, JS_UNDEFINED, 0, NULL, 0);
    } else {
        groups = context->NewObjectProto(JS_NULL);
    }
    if (JS_IsException(groups))
        goto exception;

    for (index = 0; ; index++) {
        if (index >= MAX_SAFE_INTEGER) {
            context->ThrowTypeError("too many elements");
            goto iteratorCloseException;
        }
        v = context->IteratorNext(iterator, next, &done);
        if (JS_IsException(v))
            goto exception;
        if (done)
            break; // v is JS_UNDEFINED

        arguments[0] = v;
        arguments[1] = context->NewInt64(index);
        key = context->Call(cb, context->globalObject, 2, arguments);
        if (JS_IsException(key))
            goto iteratorCloseException;

        if (isMap) {
            property = jsMapGet(context, groups, 1, (JSValueConst *)&key, 0);
        } else {
            keyAtom = context->ValueToAtom(key);
            context->FreeValue(key);
            key = JS_UNDEFINED;
            if (keyAtom == JS_ATOM_NULL)
                goto iteratorCloseException;
            property = context->GetProperty(groups, keyAtom);
        }
        if (JS_IsException(property))
            goto exception;

        if (JS_IsUndefined(property)) {
            property = context->NewArray();
            if (JS_IsException(property))
                goto exception;
            if (isMap) {
                arguments[0] = key;
                arguments[1] = property;
                result = jsMapSet(context, groups, 2, arguments, 0);
                if (JS_IsException(result))
                    goto exception;
                context->FreeValue(result);
            } else {
                if (JS_DefinePropertyValueC(context, groups, keyAtom, property,
                                           JS_PROP_C_W_E) < 0) {
                    goto exception;
                }
            }
        }
        result = jsArrayPush(context, property, 1, (JSValueConst *)&v, /*unshift*/0);
        if (JS_IsException(result))
            goto exception;
        // res is an int64

        context->FreeValue(property);
        context->FreeValue(key);
        context->FreeAtom(keyAtom);
        context->FreeValue(v);
        property = JS_UNDEFINED;
        key = JS_UNDEFINED;
        keyAtom = JS_ATOM_NULL;
        v = JS_UNDEFINED;
    }

    context->FreeValue(iterator);
    context->FreeValue(next);
    return groups;

 iteratorCloseException:
    context->IteratorClose(iterator, TRUE);
 exception:
    context->FreeAtom(keyAtom);
    context->FreeValue(property);
    context->FreeValue(key);
    context->FreeValue(v);
    context->FreeValue(groups);
    context->FreeValue(iterator);
    context->FreeValue(next);
    return JS_EXCEPTION;
}

void jsMapFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p;
    JSMapState *s;
    int i;
    JSMapRecord *mr;
    struct listHead *el, *el1;
    
    p = JS_VALUE_GET_OBJ(value);
    s = p->u.mapState;
    if (s) {
        /* the map may be deleted before its iterators in case of
           cycle, hence we detach the iterators from the list here */
        listForEachSafe(el, el1, &s->iterators) {
            JSMapIteratorData *it = listEntry(el, JSMapIteratorData, link);
            it->link.prev = NULL;
            it->link.next = NULL;
        }

        for(i = 0; i < s->recordTotal; i++) {
            mr = &s->records[i];
            if (JS_IsUninitialized(mr->key))
                continue;
            if (s->isWeak)
                runtime->WeakrefFree(mr->key);
            else
                runtime->FreeValue(mr->key);
            runtime->FreeValue(mr->value);
        }
        runtime->Free(s->records);
        runtime->Free(s->hash_table);
        if (s->isWeak) {
            listDel(&s->weakrefHeader.link);
        }
        runtime->Free(s);
    }
}

void jsMapMark(JSRuntime *runtime, JSValueConst value, JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSMapState *s;
    int i;
    JSMapRecord *mr;

    s = p->u.mapState;
    if (s) {
        for(i = 0; i < s->recordTotal; i++) {
            mr = &s->records[i];
            if (JS_IsUninitialized(mr->key))
                continue;
            if (!s->isWeak)
                runtime->MarkValue(mr->key, markFunction);
            runtime->MarkValue(mr->value, markFunction);
        }
    }
}

/* Map Iterator */

void jsMapIteratorFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p;
    JSMapIteratorData *it;

    p = JS_VALUE_GET_OBJ(value);
    it = p->u.mapIteratorData;
    if (it)
        runtime->FreeMapIteratorInternal(it);
}

void jsMapIteratorMark(JSRuntime *runtime, JSValueConst value,
                                 JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSMapIteratorData *it;
    it = p->u.mapIteratorData;
    if (it) {
        runtime->MarkValue(it->object, markFunction);
    }
}

static JSValue jsCreateMapIterator(JSContext *context, JSValueConst thisValue,
                                      int argumentCount, JSValueConst *argumentValues, int magic)
{
    JSIteratorKindEnum kind;
    JSMapState *s;
    JSMapIteratorData *it;
    JSValue enum_obj;

    kind = (JSIteratorKindEnum)(magic >> 2);
    magic &= 3;
    s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_MAP + magic);
    if (!s)
        return JS_EXCEPTION;
    enum_obj = context->NewObjectClass(JS_CLASS_MAP_ITERATOR + magic);
    if (JS_IsException(enum_obj))
        goto fail;
    it = jsCreateMapIteratorInternal(context, thisValue, kind);
    if (!it) {
        context->FreeValue(enum_obj);
        goto fail;
    }
    JS_SetOpaque(enum_obj, it);
    return enum_obj;
 fail:
    return JS_EXCEPTION;
}

static JSValue jsMapIteratorNext(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues,
                                    BOOL *pdone, int magic)
{
    JSMapIteratorData *it;
    JSMapState *s;
    JSMapRecord *mr;

    it = (JSMapIteratorData *)context->GetOpaque2(thisValue, JS_CLASS_MAP_ITERATOR + magic);
    if (!it) {
        *pdone = FALSE;
        return JS_EXCEPTION;
    }
    if (JS_IsUndefined(it->object))
        goto done;
    s = (JSMapState *)JS_GetOpaque(it->object, JS_CLASS_MAP + magic);
    assert(s != NULL);

    it->index++;
    for(;;) {
        if (it->index >= s->recordTotal) {
            /* no more record */
            listDel(&it->link);
            context->FreeValue(it->object);
            it->object = JS_UNDEFINED;
        done:
            /* end of enumeration */
            *pdone = TRUE;
            return JS_UNDEFINED;
        }
        mr = &s->records[it->index];
        if (!JS_IsUninitialized(mr->key))
            break;
        it->index++;
    }
    *pdone = FALSE;

    if (it->kind == JS_ITERATOR_KIND_KEY) {
        return context->DupValue(mr->key);
    } else {
        JSValueConst arguments[2];
        arguments[0] = mr->key;
        if (magic)
            arguments[1] = mr->key;
        else
            arguments[1] = mr->value;
        if (it->kind == JS_ITERATOR_KIND_VALUE) {
            return context->DupValue(arguments[1]);
        } else {
            return jsCreateArray(context, 2, arguments);
        }
    }
}

static int getSetRecord(JSContext *context, JSValueConst object,
                          int64_t *psize, JSValue *phas, JSValue *pkeys)
{
    JSMapState *s;
    int64_t size;
    JSValue has = JS_UNDEFINED, keys = JS_UNDEFINED;
    
    s = (JSMapState *)JS_GetOpaque(object, JS_CLASS_SET);
    if (s) {
        size = mapGetSize(s);
    } else {
        JSValue v;
        double d;

        v = context->GetProperty(object, JS_ATOM_size);
        if (JS_IsException(v))
            goto exception;
        if (JS_ToFloat64Free(context, &d, v) < 0)
            goto exception;
        if (isnan(d)) {
            context->ThrowTypeError(".size is not a number");
            goto exception;
        }
        if (d < INT64_MIN)
            size = INT64_MIN;
        else if (d >= 0x1p63) /* must use INT64_MAX + 1 because INT64_MAX cannot be exactly represented as a double */
            size = INT64_MAX;
        else
            size = (int64_t)d;
        if (size < 0) {
            context->ThrowRangeError(".size must be positive");
            goto exception;
        }
    }

    has = context->GetProperty(object, JS_ATOM_has);
    if (JS_IsException(has))
        goto exception;
    if (JS_IsUndefined(has)) {
        context->ThrowTypeError(".has is undefined");
        goto exception;
    }
    if (!JS_IsFunction(context, has)) {
        context->ThrowTypeError(".has is not a function");
        goto exception;
    }

    keys = context->GetProperty(object, JS_ATOM_keys);
    if (JS_IsException(keys))
        goto exception;
    if (JS_IsUndefined(keys)) {
        context->ThrowTypeError(".keys is undefined");
        goto exception;
    }
    if (!JS_IsFunction(context, keys)) {
        context->ThrowTypeError(".keys is not a function");
        goto exception;
    }
    *psize = size;
    *phas = has;
    *pkeys = keys;
    return 0;

 exception:
    context->FreeValue(has);
    context->FreeValue(keys);
    *psize = 0;
    *phas = JS_UNDEFINED;
    *pkeys = JS_UNDEFINED;
    return -1;
}

/* copy 'this_val' in a new set without side effects */
static JSValue jsCopySet(JSContext *context, JSValueConst thisValue)
{
    JSValue newset;
    JSMapState *s, *t;
    int i;
   
    s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_SET);
    if (!s)
        return JS_EXCEPTION;

    newset = jsMapConstructor(context, JS_UNDEFINED, 0, NULL, MAGIC_SET);
    if (JS_IsException(newset))
        return JS_EXCEPTION;
    t = (JSMapState *)JS_GetOpaque(newset, JS_CLASS_SET);

    // can't clone this_val using js_map_constructor(),
    // test262 mandates we don't call the .add method
    for(i = 0; i < s->recordTotal; i++) {
        JSMapRecord *mr = &s->records[i];
        if (JS_IsUninitialized(mr->key))
            continue;
        if (!setAddRecord(context, t, mr->key))
            goto exception;
    }
    return newset;
 exception:
    context->FreeValue(newset);
    return JS_EXCEPTION;
}

static JSValue js_set_isDisjointFrom(JSContext *context, JSValueConst thisValue,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSValue item, iterator, keys, has, next, rv, rval;
    int done;
    BOOL found;
    JSMapState *s;
    int64_t size;
    int ok;

    iterator = JS_UNDEFINED;
    next = JS_UNDEFINED;
    rval = JS_EXCEPTION;
    s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_SET);
    if (!s)
        return JS_EXCEPTION;
    if (getSetRecord(context, argumentValues[0], &size, &has, &keys) < 0)
        goto exception;
    if (mapGetSize(s) <= size) {
        iterator = jsCreateMapIterator(context, thisValue, 0, NULL, MAGIC_SET);
        if (JS_IsException(iterator))
            goto exception;
        found = FALSE;
        do {
            item = jsMapIteratorNext(context, iterator, 0, NULL, &done, MAGIC_SET);
            if (JS_IsException(item))
                goto exception;
            if (done) // item is JS_UNDEFINED
                break;
            rv = context->Call(has, argumentValues[0], 1, (JSValueConst *)&item);
            context->FreeValue(item);
            ok = JS_ToBoolFree(context, rv); // returns -1 if rv is JS_EXCEPTION
            if (ok < 0)
                goto exception;
            found = (ok > 0);
        } while (!found);
    } else {
        iterator = context->Call(keys, argumentValues[0], 0, NULL);
        if (JS_IsException(iterator))
            goto exception;
        next = context->GetProperty(iterator, JS_ATOM_next);
        if (JS_IsException(next))
            goto exception;
        found = FALSE;
        for(;;) {
            item = context->IteratorNext(iterator, next, &done);
            if (JS_IsException(item))
                goto exception;
            if (done) // item is JS_UNDEFINED
                break;
            item = mapNormalizeKey(context, item);
            found = (NULL != mapFindRecord(context, s, item));
            context->FreeValue(item);
            if (found) {
                context->IteratorClose(iterator, FALSE);
                break;
            }
        }
    }
    rval = !found ? JS_TRUE : JS_FALSE;
exception:
    context->FreeValue(has);
    context->FreeValue(keys);
    context->FreeValue(iterator);
    context->FreeValue(next);
    return rval;
}

static JSValue js_set_isSubsetOf(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSValue item, iterator, keys, has, next, rv, rval;
    BOOL found;
    JSMapState *s;
    int64_t size;
    int done, ok;

    iterator = JS_UNDEFINED;
    next = JS_UNDEFINED;
    rval = JS_EXCEPTION;
    s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_SET);
    if (!s)
        return JS_EXCEPTION;
    if (getSetRecord(context, argumentValues[0], &size, &has, &keys) < 0)
        goto exception;
    found = FALSE;
    if (mapGetSize(s) > size)
        goto fini;
    iterator = jsCreateMapIterator(context, thisValue, 0, NULL, MAGIC_SET);
    if (JS_IsException(iterator))
        goto exception;
    found = TRUE;
    do {
        item = jsMapIteratorNext(context, iterator, 0, NULL, &done, MAGIC_SET);
        if (JS_IsException(item))
            goto exception;
        if (done) // item is JS_UNDEFINED
            break;
        rv = context->Call(has, argumentValues[0], 1, (JSValueConst *)&item);
        context->FreeValue(item);
        ok = JS_ToBoolFree(context, rv); // returns -1 if rv is JS_EXCEPTION
        if (ok < 0)
            goto exception;
        found = (ok > 0);
    } while (found);
fini:
    rval = found ? JS_TRUE : JS_FALSE;
exception:
    context->FreeValue(has);
    context->FreeValue(keys);
    context->FreeValue(iterator);
    context->FreeValue(next);
    return rval;
}

static JSValue js_set_isSupersetOf(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSValue item, iterator, keys, has, next, rval;
    int done;
    BOOL found;
    JSMapState *s;
    int64_t size;

    iterator = JS_UNDEFINED;
    next = JS_UNDEFINED;
    rval = JS_EXCEPTION;
    s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_SET);
    if (!s)
        return JS_EXCEPTION;
    if (getSetRecord(context, argumentValues[0], &size, &has, &keys) < 0)
        goto exception;
    found = FALSE;
    if (mapGetSize(s) < size)
        goto fini;
    iterator = context->Call(keys, argumentValues[0], 0, NULL);
    if (JS_IsException(iterator))
        goto exception;
    next = context->GetProperty(iterator, JS_ATOM_next);
    if (JS_IsException(next))
        goto exception;
    found = TRUE;
    for(;;) {
        item = context->IteratorNext(iterator, next, &done);
        if (JS_IsException(item))
            goto exception;
        if (done) // item is JS_UNDEFINED
            break;
        item = mapNormalizeKey(context, item);
        found = (NULL != mapFindRecord(context, s, item));
        context->FreeValue(item);
        if (!found) {
            context->IteratorClose(iterator, FALSE);
            break;
        }
    }
fini:
    rval = found ? JS_TRUE : JS_FALSE;
exception:
    context->FreeValue(has);
    context->FreeValue(keys);
    context->FreeValue(iterator);
    context->FreeValue(next);
    return rval;
}

static JSValue jsSetIntersection(JSContext *context, JSValueConst thisValue,
                                   int argumentCount, JSValueConst *argumentValues)
{
    JSValue newset, item, iterator, keys, has, next, rv;
    JSMapState *s, *t;
    JSMapRecord *mr;
    int64_t size;
    int done, ok;

    iterator = JS_UNDEFINED;
    next = JS_UNDEFINED;
    newset = JS_UNDEFINED;
    s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_SET);
    if (!s)
        return JS_EXCEPTION;
    if (getSetRecord(context, argumentValues[0], &size, &has, &keys) < 0)
        goto exception;
    if (mapGetSize(s) > size) {
        iterator = context->Call(keys, argumentValues[0], 0, NULL);
        if (JS_IsException(iterator))
            goto exception;
        next = context->GetProperty(iterator, JS_ATOM_next);
        if (JS_IsException(next))
            goto exception;
        newset = jsMapConstructor(context, JS_UNDEFINED, 0, NULL, MAGIC_SET);
        if (JS_IsException(newset))
            goto exception;
        t = (JSMapState *)JS_GetOpaque(newset, JS_CLASS_SET);
        for (;;) {
            item = context->IteratorNext(iterator, next, &done);
            if (JS_IsException(item))
                goto exception;
            if (done) // item is JS_UNDEFINED
                break;
            item = mapNormalizeKey(context, item);
            if (!mapFindRecord(context, s, item)) {
                context->FreeValue(item);
            } else if (mapFindRecord(context, t, item)) {
                context->FreeValue(item); // no duplicates
            } else {
                mr = setAddRecord(context, t, item);
                context->FreeValue(item);
                if (!mr)
                    goto exception;
            }
        }
    } else {
        iterator = jsCreateMapIterator(context, thisValue, 0, NULL, MAGIC_SET);
        if (JS_IsException(iterator))
            goto exception;
        newset = jsMapConstructor(context, JS_UNDEFINED, 0, NULL, MAGIC_SET);
        if (JS_IsException(newset))
            goto exception;
        t = (JSMapState *)JS_GetOpaque(newset, JS_CLASS_SET);
        for (;;) {
            item = jsMapIteratorNext(context, iterator, 0, NULL, &done, MAGIC_SET);
            if (JS_IsException(item))
                goto exception;
            if (done) // item is JS_UNDEFINED
                break;
            rv = context->Call(has, argumentValues[0], 1, (JSValueConst *)&item);
            ok = JS_ToBoolFree(context, rv); // returns -1 if rv is JS_EXCEPTION
            if (ok > 0) {
                item = mapNormalizeKey(context, item);
                if (mapFindRecord(context, t, item)) {
                    context->FreeValue(item); // no duplicates
                } else {
                    mr = setAddRecord(context, t, item);
                    context->FreeValue(item);
                    if (!mr)
                        goto exception;
                }
            } else {
                context->FreeValue(item);
                if (ok < 0)
                    goto exception;
            }
        }
    }
    goto fini;
exception:
    context->FreeValue(newset);
    newset = JS_EXCEPTION;
fini:
    context->FreeValue(has);
    context->FreeValue(keys);
    context->FreeValue(iterator);
    context->FreeValue(next);
    return newset;
}

static JSValue jsSetDifference(JSContext *context, JSValueConst thisValue,
                                 int argumentCount, JSValueConst *argumentValues)
{
    JSValue newset, item, iterator, keys, has, next, rv;
    JSMapState *s, *t;
    int64_t size;
    int done;
    int ok;

    iterator = JS_UNDEFINED;
    next = JS_UNDEFINED;
    newset = JS_UNDEFINED;
    s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_SET);
    if (!s)
        return JS_EXCEPTION;
    if (getSetRecord(context, argumentValues[0], &size, &has, &keys) < 0)
        goto exception;

    newset = jsCopySet(context, thisValue);
    if (JS_IsException(newset))
        goto exception;
    t = (JSMapState *)JS_GetOpaque(newset, JS_CLASS_SET);
    
    if (mapGetSize(s) <= size) {
        iterator = jsCreateMapIterator(context, newset, 0, NULL, MAGIC_SET);
        if (JS_IsException(iterator))
            goto exception;
        for (;;) {
            item = jsMapIteratorNext(context, iterator, 0, NULL, &done, MAGIC_SET);
            if (JS_IsException(item))
                goto exception;
            if (done) // item is JS_UNDEFINED
                break;
            rv = context->Call(has, argumentValues[0], 1, (JSValueConst *)&item);
            ok = JS_ToBoolFree(context, rv); // returns -1 if rv is JS_EXCEPTION
            if (ok < 0) {
                context->FreeValue(item);
                goto exception;
            }
            if (ok) {
                mapDeleteRecord(context, t, item);
            }
            context->FreeValue(item);
        }
    } else {
        iterator = context->Call(keys, argumentValues[0], 0, NULL);
        if (JS_IsException(iterator))
            goto exception;
        next = context->GetProperty(iterator, JS_ATOM_next);
        if (JS_IsException(next))
            goto exception;
        for (;;) {
            item = context->IteratorNext(iterator, next, &done);
            if (JS_IsException(item))
                goto exception;
            if (done) // item is JS_UNDEFINED
                break;
            mapDeleteRecord(context, t, item);
            context->FreeValue(item);
        }
    }
    goto fini;
exception:
    context->FreeValue(newset);
    newset = JS_EXCEPTION;
fini:
    context->FreeValue(has);
    context->FreeValue(keys);
    context->FreeValue(iterator);
    context->FreeValue(next);
    return newset;
}

static JSValue js_set_symmetricDifference(JSContext *context, JSValueConst thisValue,
                                          int argumentCount, JSValueConst *argumentValues)
{
    JSValue newset, item, iterator, next, has, keys;
    JSMapState *s, *t;
    JSMapRecord *mr;
    int64_t size;
    int done;
    BOOL present;

    s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_SET);
    if (!s)
        return JS_EXCEPTION;
    if (getSetRecord(context, argumentValues[0], &size, &has, &keys) < 0)
        return JS_EXCEPTION;
    context->FreeValue(has);

    next = JS_UNDEFINED;
    newset = JS_UNDEFINED;
    iterator = context->Call(keys, argumentValues[0], 0, NULL);
    if (JS_IsException(iterator))
        goto exception;
    next = context->GetProperty(iterator, JS_ATOM_next);
    if (JS_IsException(next))
        goto exception;
    newset = jsCopySet(context, thisValue);
    if (JS_IsException(newset))
        goto exception;
    t = (JSMapState *)JS_GetOpaque(newset, JS_CLASS_SET);
    for (;;) {
        item = context->IteratorNext(iterator, next, &done);
        if (JS_IsException(item))
            goto exception;
        if (done) // item is JS_UNDEFINED
            break;
        // note the subtlety here: due to mutating iterators, it's
        // possible for keys to disappear during iteration; test262
        // still expects us to maintain insertion order though, so
        // we first check |this|, then |new|; |new| is a copy of |this|
        // - if item exists in |this|, delete (if it exists) from |new|
        // - if item misses in |this| and |new|, add to |new|
        // - if item exists in |new| but misses in |this|, *don't* add it,
        //   mutating iterator erased it
        item = mapNormalizeKey(context, item);
        present = (NULL != mapFindRecord(context, s, item));
        mr = mapFindRecord(context, t, item);
        if (present) {
            mapDeleteRecord(context, t, item);
            context->FreeValue(item);
        } else if (mr) {
            context->FreeValue(item);
        } else {
            mr = setAddRecord(context, t, item);
            context->FreeValue(item);
            if (!mr)
                goto exception;
        }
    }
    goto fini;
exception:
    context->FreeValue(newset);
    newset = JS_EXCEPTION;
fini:
    context->FreeValue(next);
    context->FreeValue(iterator);
    context->FreeValue(keys);
    return newset;
}

static JSValue jsSetUnion(JSContext *context, JSValueConst thisValue,
                            int argumentCount, JSValueConst *argumentValues)
{
    JSValue newset, item, iterator, next, has, keys, rv;
    JSMapState *s;
    int64_t size;
    int done;

    s = (JSMapState *)context->GetOpaque2(thisValue, JS_CLASS_SET);
    if (!s)
        return JS_EXCEPTION;
    if (getSetRecord(context, argumentValues[0], &size, &has, &keys) < 0)
        return JS_EXCEPTION;
    context->FreeValue(has);

    next = JS_UNDEFINED;
    newset = JS_UNDEFINED;
    iterator = context->Call(keys, argumentValues[0], 0, NULL);
    if (JS_IsException(iterator))
        goto exception;
    next = context->GetProperty(iterator, JS_ATOM_next);
    if (JS_IsException(next))
        goto exception;

    newset = jsCopySet(context, thisValue);
    if (JS_IsException(newset))
        goto exception;

    for (;;) {
        item = context->IteratorNext(iterator, next, &done);
        if (JS_IsException(item))
            goto exception;
        if (done) // item is JS_UNDEFINED
            break;
        rv = jsMapSet(context, newset, 1, (JSValueConst *)&item, MAGIC_SET);
        context->FreeValue(item);
        if (JS_IsException(rv))
            goto exception;
        context->FreeValue(rv);
    }
    goto fini;
exception:
    context->FreeValue(newset);
    newset = JS_EXCEPTION;
fini:
    context->FreeValue(next);
    context->FreeValue(iterator);
    context->FreeValue(keys);
    return newset;
}

static const JSCFunctionListEntry jsMapFunctions[] = {
    JS_CFUNC_MAGIC_DEF("groupBy", 2, js_object_groupBy, 1 ),
    JS_CGETSET_DEF("[Symbol.species]", jsGetThis, NULL ),
};

static const JSCFunctionListEntry jsMapPrototypeFunctions[] = {
    JS_CFUNC_MAGIC_DEF("set", 2, jsMapSet, 0 ),
    JS_CFUNC_MAGIC_DEF("get", 1, jsMapGet, 0 ),
    JS_CFUNC_MAGIC_DEF("getOrInsert", 2, js_map_getOrInsert,
                       (JS_CLASS_MAP << 1) | /*computed*/FALSE ),
    JS_CFUNC_MAGIC_DEF("getOrInsertComputed", 2, js_map_getOrInsert,
                       (JS_CLASS_MAP << 1) | /*computed*/TRUE ),
    JS_CFUNC_MAGIC_DEF("has", 1, jsMapHas, 0 ),
    JS_CFUNC_MAGIC_DEF("delete", 1, jsMapDelete, 0 ),
    JS_CFUNC_MAGIC_DEF("clear", 0, jsMapClear, 0 ),
    JS_CGETSET_MAGIC_DEF("size", jsMapGetSize, NULL, 0),
    JS_CFUNC_MAGIC_DEF("forEach", 1, js_map_forEach, 0 ),
    JS_CFUNC_MAGIC_DEF("values", 0, jsCreateMapIterator, (JS_ITERATOR_KIND_VALUE << 2) | 0 ),
    JS_CFUNC_MAGIC_DEF("keys", 0, jsCreateMapIterator, (JS_ITERATOR_KIND_KEY << 2) | 0 ),
    JS_CFUNC_MAGIC_DEF("entries", 0, jsCreateMapIterator, (JS_ITERATOR_KIND_KEY_AND_VALUE << 2) | 0 ),
    JS_ALIAS_DEF("[Symbol.iterator]", "entries" ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Map", JS_PROP_CONFIGURABLE ),
};

static const JSCFunctionListEntry jsMapIteratorPrototypeFunctions[] = {
    JS_ITERATOR_NEXT_DEF("next", 0, jsMapIteratorNext, 0 ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Map Iterator", JS_PROP_CONFIGURABLE ),
};

static const JSCFunctionListEntry jsSetPrototypeFunctions[] = {
    JS_CFUNC_MAGIC_DEF("add", 1, jsMapSet, MAGIC_SET ),
    JS_CFUNC_MAGIC_DEF("has", 1, jsMapHas, MAGIC_SET ),
    JS_CFUNC_MAGIC_DEF("delete", 1, jsMapDelete, MAGIC_SET ),
    JS_CFUNC_MAGIC_DEF("clear", 0, jsMapClear, MAGIC_SET ),
    JS_CGETSET_MAGIC_DEF("size", jsMapGetSize, NULL, MAGIC_SET ),
    JS_CFUNC_MAGIC_DEF("forEach", 1, js_map_forEach, MAGIC_SET ),
    JS_CFUNC_DEF("isDisjointFrom", 1, js_set_isDisjointFrom ),
    JS_CFUNC_DEF("isSubsetOf", 1, js_set_isSubsetOf ),
    JS_CFUNC_DEF("isSupersetOf", 1, js_set_isSupersetOf ),
    JS_CFUNC_DEF("intersection", 1, jsSetIntersection ),
    JS_CFUNC_DEF("difference", 1, jsSetDifference ),
    JS_CFUNC_DEF("symmetricDifference", 1, js_set_symmetricDifference ),
    JS_CFUNC_DEF("union", 1, jsSetUnion ),
    JS_CFUNC_MAGIC_DEF("values", 0, jsCreateMapIterator, (JS_ITERATOR_KIND_KEY << 2) | MAGIC_SET ),
    JS_ALIAS_DEF("keys", "values" ),
    JS_ALIAS_DEF("[Symbol.iterator]", "values" ),
    JS_CFUNC_MAGIC_DEF("entries", 0, jsCreateMapIterator, (JS_ITERATOR_KIND_KEY_AND_VALUE << 2) | MAGIC_SET ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Set", JS_PROP_CONFIGURABLE ),
};

static const JSCFunctionListEntry jsSetIteratorPrototypeFunctions[] = {
    JS_ITERATOR_NEXT_DEF("next", 0, jsMapIteratorNext, MAGIC_SET ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Set Iterator", JS_PROP_CONFIGURABLE ),
};

static const JSCFunctionListEntry jsWeakMapPrototypeFunctions[] = {
    JS_CFUNC_MAGIC_DEF("set", 2, jsMapSet, MAGIC_WEAK ),
    JS_CFUNC_MAGIC_DEF("get", 1, jsMapGet, MAGIC_WEAK ),
    JS_CFUNC_MAGIC_DEF("getOrInsert", 2, js_map_getOrInsert,
                       (JS_CLASS_WEAKMAP << 1) | /*computed*/FALSE ),
    JS_CFUNC_MAGIC_DEF("getOrInsertComputed", 2, js_map_getOrInsert,
                       (JS_CLASS_WEAKMAP << 1) | /*computed*/TRUE ),
    JS_CFUNC_MAGIC_DEF("has", 1, jsMapHas, MAGIC_WEAK ),
    JS_CFUNC_MAGIC_DEF("delete", 1, jsMapDelete, MAGIC_WEAK ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "WeakMap", JS_PROP_CONFIGURABLE ),
};

static const JSCFunctionListEntry jsWeakSetPrototypeFunctions[] = {
    JS_CFUNC_MAGIC_DEF("add", 1, jsMapSet, MAGIC_SET | MAGIC_WEAK ),
    JS_CFUNC_MAGIC_DEF("has", 1, jsMapHas, MAGIC_SET | MAGIC_WEAK ),
    JS_CFUNC_MAGIC_DEF("delete", 1, jsMapDelete, MAGIC_SET | MAGIC_WEAK ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "WeakSet", JS_PROP_CONFIGURABLE ),
};

static const JSCFunctionListEntry * const jsMapPrototypeFunctionsPointer[6] = {
    jsMapPrototypeFunctions,
    jsSetPrototypeFunctions,
    jsWeakMapPrototypeFunctions,
    jsWeakSetPrototypeFunctions,
    jsMapIteratorPrototypeFunctions,
    jsSetIteratorPrototypeFunctions,
};

static const uint8_t jsMapPrototypeFunctionsCount[6] = {
    countof(jsMapPrototypeFunctions),
    countof(jsSetPrototypeFunctions),
    countof(jsWeakMapPrototypeFunctions),
    countof(jsWeakSetPrototypeFunctions),
    countof(jsMapIteratorPrototypeFunctions),
    countof(jsSetIteratorPrototypeFunctions),
};

int JSContext::AddIntrinsicMapSet()
{
    JSContext *context = this;
    int i;
    JSValue obj1;
    char buffer[ATOM_GET_STR_BUF_SIZE];

    for(i = 0; i < 4; i++) {
        JSCFunctionType ft;
        const char *name = JS_AtomGetStr(context, buffer, sizeof(buffer),
                                         JS_ATOM_Map + i);
        ft.constructor_magic = jsMapConstructor;
        obj1 = context->NewCConstructor(JS_CLASS_MAP + i, CString::FromNul(name, CSTRING_MAX_LEN),
                                  ft.generic, 0, JS_CFUNC_constructor_magic, i,
                                  JS_UNDEFINED,
                                  jsMapFunctions, i < 2 ? countof(jsMapFunctions) : 0,
                                  jsMapPrototypeFunctionsPointer[i], jsMapPrototypeFunctionsCount[i],
                                  0);
        if (JS_IsException(obj1))
            return -1;
        context->FreeValue(obj1);
    }

    for(i = 0; i < 2; i++) {
        context->classPrototype[JS_CLASS_MAP_ITERATOR + i] =
            JS_NewObjectProtoList(context, context->classPrototype[JS_CLASS_ITERATOR], 
                                  jsMapPrototypeFunctionsPointer[i + 4],
                                  jsMapPrototypeFunctionsCount[i + 4]);
        if (JS_IsException(context->classPrototype[JS_CLASS_MAP_ITERATOR + i]))
            return -1;
    }
    return 0;
}

/* Generator */
const JSCFunctionListEntry jsGeneratorFunctionPrototypeFunctions[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "GeneratorFunction", JS_PROP_CONFIGURABLE),
};

const JSCFunctionListEntry jsGeneratorPrototypeFunctions[] = {
    JS_ITERATOR_NEXT_DEF("next", 1, jsGeneratorNext, GEN_MAGIC_NEXT ),
    JS_ITERATOR_NEXT_DEF("return", 1, jsGeneratorNext, GEN_MAGIC_RETURN ),
    JS_ITERATOR_NEXT_DEF("throw", 1, jsGeneratorNext, GEN_MAGIC_THROW ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Generator", JS_PROP_CONFIGURABLE),
};
