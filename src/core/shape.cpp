/*
 * QuickJS Javascript Engine
 *
 * shapes and objects
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* Shape support */



static int initializeShapeHash(JSRuntime *runtime)
{
    runtime->shapeHashBits = 4;   /* 16 shapes */
    runtime->shapeHashSize = 1 << runtime->shapeHashBits;
    runtime->shapeHashCount = 0;
    runtime->shapeHash = (JSShape **)runtime->Mallocz(jsArraySize(runtime->shapeHashSize, sizeof(runtime->shapeHash[0])));
    if (!runtime->shapeHash)
        return -1;
    return 0;
}

/* same magic hash multiplier as the Linux kernel */
uint32_t shapeHash(uint32_t h, uint32_t value)
{
    return (h + value) * 0x9e370001;
}

/* truncate the shape hash to 'hash_bits' bits */
static uint32_t getShapeHash(uint32_t h, int hashBits)
{
    return h >> (32 - hashBits);
}

static uint32_t shapeInitialHash(JSObject *prototype)
{
    uint32_t h;
    h = shapeHash(1, (uintptr_t)prototype);
    if (sizeof(prototype) > 4)
        h = shapeHash(h, (uint64_t)(uintptr_t)prototype >> 32);
    return h;
}

static int resizeShapeHash(JSRuntime *runtime, int newShapeHashBits)
{
    int newShapeHashSize, i;
    uint32_t h;
    JSShape **newShapeHash, *shape, *shapeNext;

    newShapeHashSize = 1 << newShapeHashBits;
    newShapeHash = (JSShape **)runtime->Mallocz(jsArraySize(newShapeHashSize, sizeof(runtime->shapeHash[0])));
    if (!newShapeHash)
        return -1;
    for(i = 0; i < runtime->shapeHashSize; i++) {
        for(shape = runtime->shapeHash[i]; shape != NULL; shape = shapeNext) {
            shapeNext = shape->shapeHashNext;
            h = getShapeHash(shape->hash, newShapeHashBits);
            shape->shapeHashNext = newShapeHash[h];
            newShapeHash[h] = shape;
        }
    }
    runtime->Free(runtime->shapeHash);
    runtime->shapeHashBits = newShapeHashBits;
    runtime->shapeHashSize = newShapeHashSize;
    runtime->shapeHash = newShapeHash;
    return 0;
}

void JSRuntime::ShapeHashLink(JSShape *shape)
{
    JSRuntime *runtime = this;
    uint32_t h;
    h = getShapeHash(shape->hash, runtime->shapeHashBits);
    shape->shapeHashNext = runtime->shapeHash[h];
    runtime->shapeHash[h] = shape;
    runtime->shapeHashCount++;
}

void JSRuntime::ShapeHashUnlink(JSShape *shape)
{
    JSRuntime *runtime = this;
    uint32_t h;
    JSShape **psh;

    h = getShapeHash(shape->hash, runtime->shapeHashBits);
    psh = &runtime->shapeHash[h];
    while (*psh != shape)
        psh = &(*psh)->shapeHashNext;
    *psh = shape->shapeHashNext;
    runtime->shapeHashCount--;
}

/* create a new empty shape with prototype 'proto'. It is not hashed */
static inline JSShape *jsNewShapeNohash(JSContext *context, JSObject *prototype,
                                           int hashSize, int propertySize)
{
    JSRuntime *runtime = context->runtime;
    JSShape *shape;

    shape = (JSShape *)context->Malloc(getShapeSize(hashSize, propertySize));
    if (!shape)
        return NULL;
    jsRegisterCode(shape)->ref_count = 1;
    addGcObject(runtime, &shape->header, JS_GC_OBJ_TYPE_SHAPE);
    if (prototype)
        context->DupValue(JS_MKPTR(JS_TAG_OBJECT, prototype));
    shape->prototype = prototype;
    memset(shape->hash_table, 0, sizeof(shape->hash_table[0]) * hashSize);
    shape->propertyHashMask = hashSize - 1;
    shape->propertySize = propertySize;
    shape->prop_count = 0;
    shape->deletedPropertyCount = 0;
    shape->isHashed = FALSE;
    return shape;
}

/* create a new empty shape with prototype 'proto' */
noInline JSShape *jsNewShape2(JSContext *context, JSObject *prototype,
                                        int hashSize, int propertySize)
{
    JSRuntime *runtime = context->runtime;
    JSShape *shape;

    /* resize the shape hash table if necessary */
    if (2 * (runtime->shapeHashCount + 1) > runtime->shapeHashSize) {
        resizeShapeHash(runtime, runtime->shapeHashBits + 1);
    }

    shape = jsNewShapeNohash(context, prototype, hashSize, propertySize);
    if (!shape)
        return NULL;
    
    /* insert in the hash table */
    shape->hash = shapeInitialHash(prototype);
    shape->isHashed = TRUE;
    context->runtime->ShapeHashLink(shape);
    return shape;
}

static JSShape *jsNewShape(JSContext *context, JSObject *prototype)
{
    return jsNewShape2(context, prototype, JS_PROP_INITIAL_HASH_SIZE,
                         JS_PROP_INITIAL_SIZE);
}

/* The shape is cloned. The new shape is not inserted in the shape
   hash table */
static JSShape *jsCloneShape(JSContext *context, JSShape *sh1)
{
    JSShape *shape;
    size_t size;
    JSShapeProperty *propertySlot;
    uint32_t i, hashSize;

    hashSize = sh1->propertyHashMask + 1;
    size = getShapeSize(hashSize, sh1->propertySize);
    shape = (JSShape *)context->Malloc(size);
    if (!shape)
        return NULL;
    memcpy(&shape->header + 1, &sh1->header + 1,
           size - sizeof(JSGCObjectHeader));
    jsRegisterCode(shape)->ref_count = 1;
    addGcObject(context->runtime, &shape->header, JS_GC_OBJ_TYPE_SHAPE);
    shape->isHashed = FALSE;
    if (shape->prototype) {
        context->DupValue(JS_MKPTR(JS_TAG_OBJECT, shape->prototype));
    }
    for(i = 0, propertySlot = getShapeProperty(shape); i < shape->prop_count; i++, propertySlot++) {
        context->DupAtom(propertySlot->atom);
    }
    return shape;
}

JSShape *jsDuplicateShape(JSShape *shape)
{
    jsRegisterCode(shape)->ref_count++;
    return shape;
}

void JSRuntime::FreeShape0(JSShape *shape)
{
    JSRuntime *runtime = this;
    uint32_t i;
    JSShapeProperty *propertySlot;

    assert(jsRegisterCode(shape)->ref_count == 0);
    if (shape->isHashed)
        runtime->ShapeHashUnlink(shape);
    if (shape->prototype != NULL) {
        runtime->FreeValue(JS_MKPTR(JS_TAG_OBJECT, shape->prototype));
    }
    propertySlot = getShapeProperty(shape);
    for(i = 0; i < shape->prop_count; i++) {
        runtime->FreeAtom(propertySlot->atom);
        propertySlot++;
    }
    removeGcObject(&shape->header);
    runtime->Free(shape);
}

void JSRuntime::FreeShape(JSShape *shape)
{
    JSRuntime *runtime = this;
    if (unlikely(--jsRegisterCode(shape)->ref_count <= 0)) {
        runtime->FreeShape0(shape);
    }
}

void JSRuntime::FreeShapeNull(JSShape *shape)
{
    JSRuntime *runtime = this;
    if (shape)
        runtime->FreeShape(shape);
}

/* make space to hold at least 'count' properties */
static noInline int resizeProperties(JSContext *context, JSShape **psh,
                                       JSObject *p, uint32_t count)
{
    JSShape *shape;
    uint32_t new_size, newHashSize, newHashMask, i;
    JSShapeProperty *propertySlot;
    intptr_t h;
    JSShape *oldShape;

    shape = *psh;
    new_size = maximumInt(count, shape->propertySize * 3 / 2);
    /* Reallocate prop array first to avoid crash or size inconsistency
       in case of memory allocation failure */
    if (p) {
        JSProperty *newProperty;
        newProperty = (JSProperty *)context->Realloc(p->property, jsArraySize(new_size, sizeof(newProperty[0])));
        if (unlikely(!newProperty))
            return -1;
        p->property = newProperty;
    }
    newHashSize = shape->propertyHashMask + 1;
    while (newHashSize < new_size)
        newHashSize = 2 * newHashSize;
    /* resize the property shapes. Using js_realloc() is not possible in
       case the GC runs during the allocation */
    oldShape = shape;
    shape = (JSShape *)context->Malloc(getShapeSize(newHashSize, new_size));
    if (!shape)
        return -1;
    removeGcObject(&oldShape->header);

    jsRegisterCode(shape)->ref_count = 1;
    addGcObject(context->runtime, &shape->header, JS_GC_OBJ_TYPE_SHAPE);

    memcpy(&shape->header + 1, &oldShape->header + 1,
           sizeof(JSShape) - sizeof(JSGCObjectHeader));
    
    if (newHashSize != (shape->propertyHashMask + 1)) {
        /* resize the hash table and the properties */
        newHashMask = newHashSize - 1;
        shape->propertyHashMask = newHashMask;
        memset(shape->hash_table, 0,
               sizeof(shape->hash_table[0]) * newHashSize);
        memcpy(getShapeProperty(shape), getShapeProperty(oldShape),
               sizeof(JSShapeProperty) * oldShape->prop_count);
        for(i = 0, propertySlot = getShapeProperty(shape); i < shape->prop_count; i++, propertySlot++) {
            if (propertySlot->atom != JS_ATOM_NULL) {
                h = ((uintptr_t)propertySlot->atom & newHashMask);
                propertySlot->hashNext = shape->hash_table[h];
                shape->hash_table[h] = i + 1;
            }
        }
    } else {
        /* just copy the previous hash table and the properties */
        memcpy(shape->hash_table, oldShape->hash_table,
               sizeof(shape->hash_table[0]) * newHashSize);

        memcpy(getShapeProperty(shape), getShapeProperty(oldShape),
               sizeof(JSShapeProperty) * oldShape->prop_count);
    }
    context->Free(oldShape);
    *psh = shape;
    shape->propertySize = new_size;
    return 0;
}

/* remove the deleted properties. */
static int compactProperties(JSContext *context, JSObject *p)
{
    JSShape *shape, *oldShape;
    intptr_t h;
    uint32_t newHashSize, i, j, newHashMask, new_size;
    JSShapeProperty *oldPropertySlot, *propertySlot;
    JSProperty *property, *newProperty;

    shape = p->shape;
    assert(!shape->isHashed);

    new_size = maximumInt(JS_PROP_INITIAL_SIZE,
                       shape->prop_count - shape->deletedPropertyCount);
    assert(new_size <= shape->propertySize);

    newHashSize = shape->propertyHashMask + 1;
    while ((newHashSize / 2) >= new_size)
        newHashSize = newHashSize / 2;
    newHashMask = newHashSize - 1;

    /* resize the hash table and the properties */
    oldShape = shape;
    shape = (JSShape *)context->Malloc(getShapeSize(newHashSize, new_size));
    if (!shape)
        return -1;
    removeGcObject(&oldShape->header);

    jsRegisterCode(shape)->ref_count = 1;
    addGcObject(context->runtime, &shape->header, JS_GC_OBJ_TYPE_SHAPE);

    memcpy(&shape->header + 1, &oldShape->header + 1,
           sizeof(JSShape) - sizeof(JSGCObjectHeader));

    memset(shape->hash_table, 0, sizeof(shape->hash_table[0]) * newHashSize);
    shape->propertyHashMask = newHashMask;

    j = 0;
    oldPropertySlot = getShapeProperty(oldShape);
    propertySlot = getShapeProperty(shape);
    property = p->property;
    for(i = 0; i < shape->prop_count; i++) {
        if (oldPropertySlot->atom != JS_ATOM_NULL) {
            propertySlot->atom = oldPropertySlot->atom;
            propertySlot->flags = oldPropertySlot->flags;
            h = ((uintptr_t)oldPropertySlot->atom & newHashMask);
            propertySlot->hashNext = shape->hash_table[h];
            shape->hash_table[h] = j + 1;
            property[j] = property[i];
            j++;
            propertySlot++;
        }
        oldPropertySlot++;
    }
    assert(j == (shape->prop_count - shape->deletedPropertyCount));
    shape->propertySize = new_size;
    shape->deletedPropertyCount = 0;
    shape->prop_count = j;

    p->shape = shape;
    context->Free(oldShape);

    /* reduce the size of the object properties */
    newProperty = (JSProperty *)context->Realloc(p->property, sizeof(newProperty[0]) * new_size);
    if (newProperty)
        p->property = newProperty;
    return 0;
}

int addShapeProperty(JSContext *context, JSShape **psh,
                              JSObject *p, JSAtom atom, int propertyFlags)
{
    JSRuntime *runtime = context->runtime;
    JSShape *shape = *psh;
    JSShapeProperty *propertySlot, *property;
    uint32_t hashMask, newShapeHash = 0;
    intptr_t h;

    /* update the shape hash */
    if (shape->isHashed) {
        runtime->ShapeHashUnlink(shape);
        newShapeHash = shapeHash(shapeHash(shape->hash, atom), propertyFlags);
    }

    if (unlikely(shape->prop_count >= shape->propertySize)) {
        if (resizeProperties(context, psh, p, shape->prop_count + 1)) {
            /* in case of error, reinsert in the hash table.
               sh is still valid if resize_properties() failed */
            if (shape->isHashed)
                runtime->ShapeHashLink(shape);
            return -1;
        }
        shape = *psh;
    }
    if (shape->isHashed) {
        shape->hash = newShapeHash;
        runtime->ShapeHashLink(shape);
    }
    /* Initialize the new shape property.
       The object property at p->prop[sh->prop_count] is uninitialized */
    property = getShapeProperty(shape);
    propertySlot = &property[shape->prop_count++];
    propertySlot->atom = context->DupAtom(atom);
    propertySlot->flags = propertyFlags;
    /* add in hash table */
    hashMask = shape->propertyHashMask;
    h = atom & hashMask;
    propertySlot->hashNext = shape->hash_table[h];
    shape->hash_table[h] = shape->prop_count;
    return 0;
}

/* find a hashed empty shape matching the prototype. Return NULL if
   not found */
static JSShape *findHashedShapePrototype(JSRuntime *runtime, JSObject *prototype)
{
    JSShape *sh1;
    uint32_t h, h1;

    h = shapeInitialHash(prototype);
    h1 = getShapeHash(h, runtime->shapeHashBits);
    for(sh1 = runtime->shapeHash[h1]; sh1 != NULL; sh1 = sh1->shapeHashNext) {
        if (sh1->hash == h &&
            sh1->prototype == prototype &&
            sh1->prop_count == 0) {
            return sh1;
        }
    }
    return NULL;
}

/* find a hashed shape matching sh + (prop, prop_flags). Return NULL if
   not found */
static JSShape *findHashedShapeProperty(JSRuntime *runtime, JSShape *shape,
                                       JSAtom atom, int propertyFlags)
{
    JSShape *sh1;
    uint32_t h, h1, i, n;

    h = shape->hash;
    h = shapeHash(h, atom);
    h = shapeHash(h, propertyFlags);
    h1 = getShapeHash(h, runtime->shapeHashBits);
    for(sh1 = runtime->shapeHash[h1]; sh1 != NULL; sh1 = sh1->shapeHashNext) {
        /* we test the hash first so that the rest is done only if the
           shapes really match */
        if (sh1->hash == h &&
            sh1->prototype == shape->prototype &&
            sh1->prop_count == ((n = shape->prop_count) + 1)) {
            JSShapeProperty *property = getShapeProperty(shape);
            JSShapeProperty *prop1 = getShapeProperty(sh1);
            for(i = 0; i < n; i++) {
                if (unlikely(prop1[i].atom != property[i].atom) ||
                    unlikely(prop1[i].flags != property[i].flags))
                    goto next;
            }
            if (unlikely(prop1[n].atom != atom) ||
                unlikely(prop1[n].flags != propertyFlags))
                goto next;
            return sh1;
        }
    next: ;
    }
    return NULL;
}

/* 'props[]' is used to initialized the object properties. The number
   of elements depends on the shape. */
JSValue JS_NewObjectFromShape(JSContext *context, JSShape *shape, JSClassID class_id,
                                     JSProperty *props)
{
    JSObject *p;
    int i;
    
    context->runtime->TriggerGC(sizeof(JSObject));
    p = (JSObject *)context->Malloc(sizeof(JSObject));
    if (unlikely(!p))
        goto fail;
    p->class_id = class_id;
    p->isStdArrayPrototype = 0;
    p->extensible = TRUE;
    p->freeMark = 0;
    p->isExotic = 0;
    p->fastArray = 0;
    p->is_constructor = 0;
    p->hasImmutablePrototype = 0;
    p->temporaryMark = 0;
    p->is_HTMLDDA = 0;
    p->weakrefCount = 0;
    p->u.opaque = NULL;
    p->shape = shape;
    p->property = (JSProperty *)context->MallocArray(shape->propertySize, sizeof(JSProperty));
    if (unlikely(!p->property)) {
        context->Free(p);
    fail:
        if (props) {
            JSShapeProperty *shapeProperty = getShapeProperty(shape);
            for(i = 0; i < shape->prop_count; i++) {
                freeProperty(context->runtime, &props[i], shapeProperty->flags);
                shapeProperty++;
            }
        }
        context->runtime->FreeShape(shape);
        return JS_EXCEPTION;
    }

    switch(class_id) {
    case JS_CLASS_OBJECT:
        break;
    case JS_CLASS_ARRAY:
        {
            JSProperty *propertySlot;
            p->isExotic = 1;
            p->fastArray = 1;
            p->u.array.u.values = NULL;
            p->u.array.count = 0;
            p->u.array.u1.size = 0;
            if (!props) {
                /* XXX: remove */
                /* the length property is always the first one */
                if (likely(shape == context->arrayShape)) {
                    propertySlot = &p->property[0];
                } else {
                    /* only used for the first array */
                    /* cannot fail */
                    propertySlot = addProperty(context, p, JS_ATOM_length,
                                      JS_PROP_WRITABLE | JS_PROP_LENGTH);
                }
                propertySlot->u.value = context->NewInt32(0);
            }
        }
        break;
    case JS_CLASS_C_FUNCTION:
        p->property[0].u.value = JS_UNDEFINED;
        break;
    case JS_CLASS_ARGUMENTS:
    case JS_CLASS_MAPPED_ARGUMENTS:
    case JS_CLASS_UINT8C_ARRAY:
    case JS_CLASS_INT8_ARRAY:
    case JS_CLASS_UINT8_ARRAY:
    case JS_CLASS_INT16_ARRAY:
    case JS_CLASS_UINT16_ARRAY:
    case JS_CLASS_INT32_ARRAY:
    case JS_CLASS_UINT32_ARRAY:
    case JS_CLASS_BIG_INT64_ARRAY:
    case JS_CLASS_BIG_UINT64_ARRAY:
    case JS_CLASS_FLOAT16_ARRAY:
    case JS_CLASS_FLOAT32_ARRAY:
    case JS_CLASS_FLOAT64_ARRAY:
        p->isExotic = 1;
        p->fastArray = 1;
        p->u.array.u.pointer = NULL;
        p->u.array.count = 0;
        break;
    case JS_CLASS_DATAVIEW:
        p->u.array.u.pointer = NULL;
        p->u.array.count = 0;
        break;
    case JS_CLASS_ERROR:
    case JS_CLASS_NUMBER:
    case JS_CLASS_STRING:
    case JS_CLASS_BOOLEAN:
    case JS_CLASS_SYMBOL:
    case JS_CLASS_DATE:
    case JS_CLASS_BIG_INT:
        p->u.objectData = JS_UNDEFINED;
        goto setExotic;
    case JS_CLASS_REGEXP:
        p->u.regexp.pattern = NULL;
        p->u.regexp.bytecode = NULL;
        break;
    case JS_CLASS_GLOBAL_OBJECT:
        p->u.globalObject.uninitializedVariables = JS_UNDEFINED;
        break;
    default:
    setExotic:
        if (context->runtime->classArray[class_id].exotic) {
            p->isExotic = 1;
        }
        break;
    }
    jsRegisterCode(p)->ref_count = 1;
    addGcObject(context->runtime, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
    if (props) {
        for(i = 0; i < shape->prop_count; i++)
            p->property[i] = props[i];
    }
    return JS_MKPTR(JS_TAG_OBJECT, p);
}

JSObject *getPrototypeObject(JSValueConst prototypeValue)
{
    if (prototypeValue.tag() != JS_TAG_OBJECT)
        return NULL;
    else
        return JS_VALUE_GET_OBJ(prototypeValue);
}

/* WARNING: proto must be an object or JS_NULL */
JSValue JSContext::NewObjectProtoClass(JSValueConst prototypeValue, JSClassID class_id)
{
    JSContext *context = this;
    JSShape *shape;
    JSObject *prototype;

    prototype = getPrototypeObject(prototypeValue);
    shape = findHashedShapePrototype(context->runtime, prototype);
    if (likely(shape)) {
        shape = jsDuplicateShape(shape);
    } else {
        shape = jsNewShape(context, prototype);
        if (!shape)
            return JS_EXCEPTION;
    }
    return JS_NewObjectFromShape(context, shape, class_id, NULL);
}

/* WARNING: the shape is not hashed. It is used for objects where
   factorizing the shape is not relevant (prototypes, constructors) */
JSValue JS_NewObjectProtoClassAlloc(JSContext *context, JSValueConst prototypeValue,
                                           JSClassID class_id, int nAllocateProperties)
{
    JSShape *shape;
    JSObject *prototype;
    int hashSize, hashBits;
    
    if (nAllocateProperties <= JS_PROP_INITIAL_SIZE) {
        nAllocateProperties = JS_PROP_INITIAL_SIZE;
        hashSize = JS_PROP_INITIAL_HASH_SIZE;
    } else {
        hashBits = 32 - clz32(nAllocateProperties - 1); /* ceil(log2(radix)) */
        hashSize = 1 << hashBits;
    }
    prototype = getPrototypeObject(prototypeValue);
    shape = jsNewShapeNohash(context, prototype, hashSize, nAllocateProperties);
    if (!shape)
        return JS_EXCEPTION;
    return JS_NewObjectFromShape(context, shape, class_id, NULL);
}

#if 0
static JSValue JS_GetObjectData(JSContext *context, JSValueConst object)
{
    JSObject *p;

    if (object.tag() == JS_TAG_OBJECT) {
        p = JS_VALUE_GET_OBJ(object);
        switch(p->class_id) {
        case JS_CLASS_NUMBER:
        case JS_CLASS_STRING:
        case JS_CLASS_BOOLEAN:
        case JS_CLASS_SYMBOL:
        case JS_CLASS_DATE:
        case JS_CLASS_BIG_INT:
            return context->DupValue(p->u.objectData);
        }
    }
    return JS_UNDEFINED;
}
#endif

int JS_SetObjectData(JSContext *context, JSValueConst object, JSValue value)
{
    JSObject *p;

    if (object.tag() == JS_TAG_OBJECT) {
        p = JS_VALUE_GET_OBJ(object);
        switch(p->class_id) {
        case JS_CLASS_NUMBER:
        case JS_CLASS_STRING:
        case JS_CLASS_BOOLEAN:
        case JS_CLASS_SYMBOL:
        case JS_CLASS_DATE:
        case JS_CLASS_BIG_INT:
            context->FreeValue(p->u.objectData);
            p->u.objectData = value; /* for JS_CLASS_STRING, 'val' must
                                       be JS_TAG_STRING (and not a
                                       rope) */
            return 0;
        }
    }
    context->FreeValue(value);
    if (!JS_IsException(object))
        context->ThrowTypeError("invalid object type");
    return -1;
}

JSValue JSContext::NewObjectClass(int class_id)
{
    JSContext *context = this;
    return context->NewObjectProtoClass(context->classPrototype[class_id], class_id);
}

JSValue JSContext::NewObjectProto(JSValueConst prototype)
{
    JSContext *context = this;
    return context->NewObjectProtoClass(prototype, JS_CLASS_OBJECT);
}

JSValue JSContext::NewArray()
{
    JSContext *context = this;
    return JS_NewObjectFromShape(context, jsDuplicateShape(context->arrayShape),
                                 JS_CLASS_ARRAY, NULL);
}

JSValue JSContext::NewObject()
{
    JSContext *context = this;
    /* inline ctx->NewObjectClass(JS_CLASS_OBJECT); */
    return context->NewObjectProtoClass(context->classPrototype[JS_CLASS_OBJECT], JS_CLASS_OBJECT);
}

void jsFunctionSetProperties(JSContext *context, JSValueConst functionObject,
                                       JSAtom name, int length)
{
    JSObject *fp = JS_VALUE_GET_OBJ(functionObject);
    if (fp->shape->prop_count == 0 && fp->extensible && !fp->isExotic) {
        /* fresh function object: append the properties without the generic define path */
        JSProperty *propertySlot = addProperty(context, fp, JS_ATOM_length, JS_PROP_CONFIGURABLE);
        if (!propertySlot)
            return;
        propertySlot->u.value = context->NewInt32(length);
        JSValue n = context->AtomToString(name);
        if (JS_IsException(n))
            return;
        propertySlot = addProperty(context, fp, JS_ATOM_name, JS_PROP_CONFIGURABLE);
        if (!propertySlot) {
            context->FreeValue(n);
            return;
        }
        propertySlot->u.value = n;
        return;
    }
    /* ES6 feature non compatible with ES5.1: length is configurable */
    context->DefinePropertyValue(functionObject, JS_ATOM_length, context->NewInt32(length),
                           JS_PROP_CONFIGURABLE);
    context->DefinePropertyValue(functionObject, JS_ATOM_name,
                           context->AtomToString(name), JS_PROP_CONFIGURABLE);
}

BOOL jsClassHasBytecode(JSClassID class_id)
{
    return (class_id == JS_CLASS_BYTECODE_FUNCTION ||
            class_id == JS_CLASS_GENERATOR_FUNCTION ||
            class_id == JS_CLASS_ASYNC_FUNCTION ||
            class_id == JS_CLASS_ASYNC_GENERATOR_FUNCTION);
}

/* return NULL without exception if not a function or no bytecode */
static JSFunctionBytecode *JS_GetFunctionBytecode(JSValueConst value)
{
    JSObject *p;
    if (value.tag() != JS_TAG_OBJECT)
        return NULL;
    p = JS_VALUE_GET_OBJ(value);
    if (!jsClassHasBytecode(p->class_id))
        return NULL;
    return p->u.func.functionBytecode;
}

static void jsMethodSetHomeObject(JSContext *context, JSValueConst functionObject,
                                      JSValueConst homeObject)
{
    JSObject *p, *p1;
    JSFunctionBytecode *b;

    if (functionObject.tag() != JS_TAG_OBJECT)
        return;
    p = JS_VALUE_GET_OBJ(functionObject);
    if (!jsClassHasBytecode(p->class_id))
        return;
    b = p->u.func.functionBytecode;
    if (b->needHomeObject) {
        p1 = p->u.func.home_object;
        if (p1) {
            context->FreeValue(JS_MKPTR(JS_TAG_OBJECT, p1));
        }
        if (homeObject.tag() == JS_TAG_OBJECT)
            p1 = JS_VALUE_GET_OBJ(context->DupValue(homeObject));
        else
            p1 = NULL;
        p->u.func.home_object = p1;
    }
}

static JSValue jsGetFunctionName(JSContext *context, JSAtom name)
{
    JSValue nameString;

    nameString = context->AtomToString(name);
    if (JS_AtomSymbolHasDescription(context, name)) {
        nameString = JS_ConcatString3(context, CSTR("["), nameString, CSTR("]"));
    }
    return nameString;
}

/* Modify the name of a method according to the atom and
   'flags'. 'flags' is a bitmask of JS_PROP_HAS_GET and
   JS_PROP_HAS_SET. Also set the home object of the method.
   Return < 0 if exception. */
static int jsMethodSetProperties(JSContext *context, JSValueConst functionObject,
                                    JSAtom name, int flags, JSValueConst homeObject)
{
    JSValue nameString;

    nameString = jsGetFunctionName(context, name);
    if (flags & JS_PROP_HAS_GET) {
        nameString = JS_ConcatString3(context, CSTR("get "), nameString, CSTR(""));
    } else if (flags & JS_PROP_HAS_SET) {
        nameString = JS_ConcatString3(context, CSTR("set "), nameString, CSTR(""));
    }
    if (JS_IsException(nameString))
        return -1;
    if (context->DefinePropertyValue(functionObject, JS_ATOM_name, nameString,
                               JS_PROP_CONFIGURABLE) < 0)
        return -1;
    jsMethodSetHomeObject(context, functionObject, homeObject);
    return 0;
}

/* Note: at least 'length' arguments will be readable in 'argv' */
JSValue JS_NewCFunction3(JSContext *context, JSCFunction *func,
                                CString name,
                                int length, JSCFunctionEnum cproto, int magic,
                                JSValueConst prototypeValue, int nFields)
{
    JSValue functionObject;
    JSObject *p;
    JSAtom nameAtom;

    if (nFields > 0) {
        functionObject = JS_NewObjectProtoClassAlloc(context, prototypeValue, JS_CLASS_C_FUNCTION, nFields);
    } else {
        functionObject = context->NewObjectProtoClass(prototypeValue, JS_CLASS_C_FUNCTION);
    }
    if (JS_IsException(functionObject))
        return functionObject;
    p = JS_VALUE_GET_OBJ(functionObject);
    p->u.cfunc.realm = context->DupContext();
    p->u.cfunc.cFunction.generic = func;
    p->u.cfunc.length = length;
    p->u.cfunc.cproto = cproto;
    p->u.cfunc.magic = magic;
    p->is_constructor = (cproto == JS_CFUNC_constructor ||
                         cproto == JS_CFUNC_constructor_magic ||
                         cproto == JS_CFUNC_constructor_or_func ||
                         cproto == JS_CFUNC_constructor_or_func_magic ||
                         cproto == JS_CFUNC_constructor_or_func_flags);
    if (!name.p)
        name = CSTR("");
    nameAtom = context->NewAtom(name);
    if (nameAtom == JS_ATOM_NULL) {
        context->FreeValue(functionObject);
        return JS_EXCEPTION;
    }
    jsFunctionSetProperties(context, functionObject, nameAtom, length);
    context->FreeAtom(nameAtom);
    return functionObject;
}

/* Note: at least 'length' arguments will be readable in 'argv' */
JSValue JSContext::NewCFunction2(JSCFunction *func, CString name, int length, JSCFunctionEnum cproto, int magic)
{
    JSContext *context = this;
    return JS_NewCFunction3(context, func, name, length, cproto, magic,
                            context->functionPrototype, 0);
}

static void jsCFunctionDataFinalizer(JSRuntime *runtime, JSValue value)
{
    JSCFunctionDataRecord *s = (JSCFunctionDataRecord *)JS_GetOpaque(value, JS_CLASS_C_FUNCTION_DATA);
    int i;

    if (s) {
        for(i = 0; i < s->data_len; i++) {
            runtime->FreeValue(s->data[i]);
        }
        runtime->Free(s);
    }
}

static void jsCFunctionDataMark(JSRuntime *runtime, JSValueConst value,
                                    JS_MarkFunc *markFunction)
{
    JSCFunctionDataRecord *s = (JSCFunctionDataRecord *)JS_GetOpaque(value, JS_CLASS_C_FUNCTION_DATA);
    int i;

    if (s) {
        for(i = 0; i < s->data_len; i++) {
            runtime->MarkValue(s->data[i], markFunction);
        }
    }
}

static JSValue jsCFunctionDataCall(JSContext *context, JSValueConst functionObject,
                                       JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues, int flags)
{
    JSCFunctionDataRecord *s = (JSCFunctionDataRecord *)JS_GetOpaque(functionObject, JS_CLASS_C_FUNCTION_DATA);
    JSRuntime *runtime = context->runtime;
    JSValueConst *argumentBuffer;
    uint8_t *stackMark = runtime->callStackTop;
    JSValue ret_val;
    int i;

    /* XXX: could add the function on the stack for debug */
    if (unlikely(argumentCount < s->length)) {
        argumentBuffer = (JSValueConst *)runtime->CallStackAlloc(sizeof(argumentBuffer[0]) * s->length);
        if (!argumentBuffer)
            return context->ThrowStackOverflow();
        for(i = 0; i < argumentCount; i++)
            argumentBuffer[i] = argumentValues[i];
        for(i = argumentCount; i < s->length; i++)
            argumentBuffer[i] = JS_UNDEFINED;
    } else {
        argumentBuffer = argumentValues;
    }

    ret_val = s->func(context, thisValue, argumentCount, argumentBuffer, s->magic, s->data);
    runtime->callStackTop = stackMark;
    return ret_val;
}

JSValue JSContext::NewCFunctionData(JSCFunctionData *func, int length, int magic, int data_len, JSValueConst *data)
{
    JSContext *context = this;
    JSCFunctionDataRecord *s;
    JSValue functionObject;
    int i;

    functionObject = context->NewObjectProtoClass(context->functionPrototype,
                                      JS_CLASS_C_FUNCTION_DATA);
    if (JS_IsException(functionObject))
        return functionObject;
    s = (JSCFunctionDataRecord *)context->Malloc(sizeof(*s) + data_len * sizeof(JSValue));
    if (!s) {
        context->FreeValue(functionObject);
        return JS_EXCEPTION;
    }
    s->func = func;
    s->length = length;
    s->data_len = data_len;
    s->magic = magic;
    for(i = 0; i < data_len; i++)
        s->data[i] = context->DupValue(data[i]);
    JS_SetOpaque(functionObject, s);
    jsFunctionSetProperties(context, functionObject,
                               JS_ATOM_empty_string, length);
    return functionObject;
}

static JSContext *jsAutoinitGetRealm(JSProperty *propertySlot)
{
    return (JSContext *)(propertySlot->u.initialize->realmAndId & ~3);
}

static JSAutoInitIDEnum jsAutoinitGetId(JSProperty *propertySlot)
{
    return (JSAutoInitIDEnum)(propertySlot->u.initialize->realmAndId & 3);
}

void JSRuntime::AutoinitFree(JSProperty *propertySlot)
{
    JSRuntime *runtime = this;
    JS_FreeContext(jsAutoinitGetRealm(propertySlot));
    runtime->Free(propertySlot->u.initialize);
}

void JSRuntime::AutoinitMark(JSProperty *propertySlot, JS_MarkFunc *markFunction)
{
    JSRuntime *runtime = this;
    markFunction(runtime, &jsAutoinitGetRealm(propertySlot)->header);
}

static void freeProperty(JSRuntime *runtime, JSProperty *propertySlot, int propertyFlags)
{
    if (unlikely(propertyFlags & JS_PROP_TMASK)) {
        if ((propertyFlags & JS_PROP_TMASK) == JS_PROP_GETSET) {
            JSPropertyGetSet *getset = propertySlot->u.getset;
            if (getset->getter)
                runtime->FreeValue(JS_MKPTR(JS_TAG_OBJECT, propertySlot->u.getset->getter));
            if (getset->setter)
                runtime->FreeValue(JS_MKPTR(JS_TAG_OBJECT, propertySlot->u.getset->setter));
            runtime->Free(getset);
        } else if ((propertyFlags & JS_PROP_TMASK) == JS_PROP_VARREF) {
            freeVariableReference(runtime, propertySlot->u.variableReference);
        } else if ((propertyFlags & JS_PROP_TMASK) == JS_PROP_AUTOINIT) {
            runtime->AutoinitFree(propertySlot);
        }
    } else {
        runtime->FreeValue(propertySlot->u.value);
    }
}

static forceInline JSShapeProperty *findOwnProperty1(JSObject *p,
                                                        JSAtom atom)
{
    JSShape *shape;
    JSShapeProperty *propertySlot, *property;
    intptr_t h;
    shape = p->shape;
    h = (uintptr_t)atom & shape->propertyHashMask;
    h = shape->hash_table[h];
    property = getShapeProperty(shape);
    while (h) {
        propertySlot = &property[h - 1];
        if (likely(propertySlot->atom == atom)) {
            return propertySlot;
        }
        h = propertySlot->hashNext;
    }
    return NULL;
}


/* indicate that the object may be part of a function prototype cycle */
static void setCycleFlag(JSContext *context, JSValueConst object)
{
}

static void freeVariableReference(JSRuntime *runtime, JSVarRef *variableReference)
{
    if (variableReference) {
        assert(jsRegisterCode(variableReference)->ref_count > 0);
        if (--jsRegisterCode(variableReference)->ref_count == 0) {
            if (variableReference->isDetached) {
                runtime->FreeValue(variableReference->value);
            } else {
                JSStackFrame *frame = variableReference->stackFrame;
                assert(frame->variableReferences[variableReference->variableReferenceIndex] == variableReference);
                frame->variableReferences[variableReference->variableReferenceIndex] = NULL;
                if (frame->jsMode & JS_MODE_ASYNC) {
                    JSAsyncFunctionState *asyncFunction = containerOf(frame, JSAsyncFunctionState, frame);
                    asyncFunctionFree(runtime, asyncFunction);
                }
            }
            removeGcObject(&variableReference->header);
            runtime->Free(variableReference);
        }
    }
}

static void jsArrayFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    int i;

    for(i = 0; i < p->u.array.count; i++) {
        runtime->FreeValue(p->u.array.u.values[i]);
    }
    runtime->Free(p->u.array.u.values);
}

static void jsArrayMark(JSRuntime *runtime, JSValueConst value,
                          JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    int i;

    for(i = 0; i < p->u.array.count; i++) {
        runtime->MarkValue(p->u.array.u.values[i], markFunction);
    }
}

static void jsObjectDataFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    runtime->FreeValue(p->u.objectData);
    p->u.objectData = JS_UNDEFINED;
}

static void jsObjectDataMark(JSRuntime *runtime, JSValueConst value,
                                JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    runtime->MarkValue(p->u.objectData, markFunction);
}

static void jsCFunctionFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);

    if (p->u.cfunc.realm)
        JS_FreeContext(p->u.cfunc.realm);
}

static void jsCFunctionMark(JSRuntime *runtime, JSValueConst value,
                               JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);

    if (p->u.cfunc.realm)
        markFunction(runtime, &p->u.cfunc.realm->header);
}

void jsBytecodeFunctionFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p1, *p = JS_VALUE_GET_OBJ(value);
    JSFunctionBytecode *b;
    JSVarRef **variableReferences;
    int i;

    p1 = p->u.func.home_object;
    if (p1) {
        runtime->FreeValue(JS_MKPTR(JS_TAG_OBJECT, p1));
    }
    b = p->u.func.functionBytecode;
    if (b) {
        variableReferences = p->u.func.variableReferences;
        if (variableReferences) {
            for(i = 0; i < b->closureVariableCount; i++)
                freeVariableReference(runtime, variableReferences[i]);
            runtime->Free(variableReferences);
        }
        runtime->FreeValue(JS_MKPTR(JS_TAG_FUNCTION_BYTECODE, b));
    }
}

void jsBytecodeFunctionMark(JSRuntime *runtime, JSValueConst value,
                                      JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSVarRef **variableReferences = p->u.func.variableReferences;
    JSFunctionBytecode *b = p->u.func.functionBytecode;
    int i;

    if (p->u.func.home_object) {
        runtime->MarkValue(JS_MKPTR(JS_TAG_OBJECT, p->u.func.home_object),
                     markFunction);
    }
    if (b) {
        if (variableReferences) {
            for(i = 0; i < b->closureVariableCount; i++) {
                JSVarRef *variableReference = variableReferences[i];
                if (variableReference) {
                    markFunction(runtime, &variableReference->header);
                }
            }
        }
        /* must mark the function bytecode because template objects may be
           part of a cycle */
        runtime->MarkValue(JS_MKPTR(JS_TAG_FUNCTION_BYTECODE, b), markFunction);
    }
}

static void jsBoundFunctionFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSBoundFunction *bf = p->u.boundFunction;
    int i;

    runtime->FreeValue(bf->functionObject);
    runtime->FreeValue(bf->thisValue);
    for(i = 0; i < bf->argumentCount; i++) {
        runtime->FreeValue(bf->argumentValues[i]);
    }
    runtime->Free(bf);
}

static void jsBoundFunctionMark(JSRuntime *runtime, JSValueConst value,
                                JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSBoundFunction *bf = p->u.boundFunction;
    int i;

    runtime->MarkValue(bf->functionObject, markFunction);
    runtime->MarkValue(bf->thisValue, markFunction);
    for(i = 0; i < bf->argumentCount; i++)
        runtime->MarkValue(bf->argumentValues[i], markFunction);
}

static void jsForInIteratorFinalizer(JSRuntime *runtime, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSForInIterator *it = p->u.forInIterator;
    int i;

    runtime->FreeValue(it->object);
    if (!it->is_array) {
        for(i = 0; i < it->atomCount; i++) {
            runtime->FreeAtom(it->tableAtom[i].atom);
        }
        runtime->Free(it->tableAtom);
    }
    runtime->Free(it);
}

static void jsForInIteratorMark(JSRuntime *runtime, JSValueConst value,
                                JS_MarkFunc *markFunction)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSForInIterator *it = p->u.forInIterator;
    runtime->MarkValue(it->object, markFunction);
}

static void freeObject(JSRuntime *runtime, JSObject *p)
{
    int i;
    JSClassFinalizer *finalizer;
    JSShape *shape;
    JSShapeProperty *propertySlot;

    p->freeMark = 1; /* used to tell the object is invalid when
                         freeing cycles */
    /* free all the fields */
    shape = p->shape;
    propertySlot = getShapeProperty(shape);
    for(i = 0; i < shape->prop_count; i++) {
        freeProperty(runtime, &p->property[i], propertySlot->flags);
        propertySlot++;
    }
    runtime->Free(p->property);
    /* as an optimization we destroy the shape immediately without
       putting it in gc_zero_ref_count_list */
    runtime->FreeShape(shape);

    /* fail safe */
    p->shape = NULL;
    p->property = NULL;

    finalizer = runtime->classArray[p->class_id].finalizer;
    if (finalizer)
        (*finalizer)(runtime, JS_MKPTR(JS_TAG_OBJECT, p));

    /* fail safe */
    p->class_id = 0;
    p->u.opaque = NULL;
    p->u.func.variableReferences = NULL;
    p->u.func.home_object = NULL;

    removeGcObject(&p->header);
    if (runtime->gcPhase == JSGCPhaseEnum::JS_GC_PHASE_REMOVE_CYCLES) {
        if (jsRegisterCode(p)->ref_count == 0 && p->weakrefCount == 0) {
            runtime->Free(p);
        } else {
            /* keep the object structure because there are may be
               references to it */
            listAddTail(&p->header.link, &runtime->gcZeroReferenceCountList);
        }
    } else {
        /* keep the object structure in case there are weak references to it */
        if (p->weakrefCount == 0) {
            runtime->Free(p);
        } else {
            jsRegisterCode(p)->mark = 0; /* reset the mark so that the weakref can be freed */
        }
    }
}

static void freeGcObject(JSRuntime *runtime, JSGCObjectHeader *gp)
{
    switch(jsRegisterCode(gp)->gcObjectType) {
    case JS_GC_OBJ_TYPE_JS_OBJECT:
        freeObject(runtime, (JSObject *)gp);
        break;
    case JS_GC_OBJ_TYPE_FUNCTION_BYTECODE:
        freeFunctionBytecode(runtime, (JSFunctionBytecode *)gp);
        break;
    case JS_GC_OBJ_TYPE_ASYNC_FUNCTION:
        __async_func_free(runtime, (JSAsyncFunctionState *)gp);
        break;
    case JS_GC_OBJ_TYPE_MODULE:
        runtime->FreeModuleDef((JSModuleDef *)gp);
        break;
    default:
        runtime->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "free_gc_object: unhandled gc_obj_type");
        break;
    }
}

static void freeZeroRefcount(JSRuntime *runtime)
{
    struct listHead *el;
    JSGCObjectHeader *p;

    runtime->gcPhase = JSGCPhaseEnum::JS_GC_PHASE_DECREF;
    for(;;) {
        el = runtime->gcZeroReferenceCountList.next;
        if (el == &runtime->gcZeroReferenceCountList)
            break;
        p = listEntry(el, JSGCObjectHeader, link);
        assert(jsRegisterCode(p)->ref_count == 0);
        freeGcObject(runtime, p);
    }
    runtime->gcPhase = JSGCPhaseEnum::JS_GC_PHASE_NONE;
}

/* called with the ref_count of 'v' reaches zero. */
void __JS_FreeValueRT(JSRuntime *runtime, JSValue v)
{
    uint32_t tag = v.tag();

#ifdef DUMP_FREE
    {
        printf("Freeing ");
        if (tag == JS_TAG_OBJECT) {
            runtime->DumpObject(JS_VALUE_GET_OBJ(v));
        } else {
            JS_DumpValueShort(runtime, v);
            printf("\n");
        }
    }
#endif

    switch((int)(tag)) {
    case JS_TAG_STRING:
        {
            JSString *p = JS_VALUE_GET_STRING(v);
            if (p->atomType) {
                runtime->FreeAtomStruct(p);
            } else {
#ifdef DUMP_LEAKS
                listDel(&p->link);
#endif
                runtime->Free(p);
            }
        }
        break;
    case JS_TAG_STRING_ROPE:
        /* Note: recursion is acceptable because the rope depth is bounded */
        {
            JSStringRope *p = JS_VALUE_GET_STRING_ROPE(v);
            runtime->FreeValue(p->left);
            runtime->FreeValue(p->right);
            runtime->Free(p);
        }
        break;
    case JS_TAG_OBJECT:
    case JS_TAG_FUNCTION_BYTECODE:
    case JS_TAG_MODULE:
        {
            JSGCObjectHeader *p = (JSGCObjectHeader *)v.asPointer();
            if (runtime->gcPhase != JSGCPhaseEnum::JS_GC_PHASE_REMOVE_CYCLES) {
                listDel(&p->link);
                listAdd(&p->link, &runtime->gcZeroReferenceCountList);
                jsRegisterCode(p)->mark = 1; /* indicate that the object is about to be freed */
                if (runtime->gcPhase == JSGCPhaseEnum::JS_GC_PHASE_NONE) {
                    freeZeroRefcount(runtime);
                }
            }
        }
        break;
    case JS_TAG_BIG_INT:
        {
            JSBigInt *p = (JSBigInt *)v.asPointer();
            runtime->Free(p);
        }
        break;
    case JS_TAG_SYMBOL:
        {
            JSAtomStruct *p = (JSAtomStruct *)v.asPointer();
            runtime->FreeAtomStruct(p);
        }
        break;
    default:
        runtime->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "__JS_FreeValueRT: unhandled tag");
        break;
    }
}

void __JS_FreeValue(JSContext *context, JSValue v)
{
    __JS_FreeValueRT(context->runtime, v);
}
