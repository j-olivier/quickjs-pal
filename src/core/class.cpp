/*
 * QuickJS Javascript Engine
 *
 * class registration
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* JSClass support */

#ifdef CONFIG_ATOMICS
void jsPalMutexLazyInitialize(JSPal *pal, pthread_mutex_t *mutex, uint32_t *state)
{
    uint32_t expected;
    for (;;) {
        expected = jspal_atomic_load_32(state);
        if (expected == 2)
            return;
        if (expected == 0 &&
            jspal_atomic_compare_exchange_32(state, &expected, 1)) {
            jspal_mutex_init(pal, mutex);
            jspal_atomic_store_32(state, 2);
            return;
        }
    }
}

static pthread_mutex_t jsClassIdMutex;
static uint32_t jsClassIdMutexState;
#endif

/* a new class ID is allocated if *pclass_id != 0 */
JSClassID JS_NewClassID(JSClassID *pclassId, JSPal *pal)
{
    JSClassID class_id;
#ifdef CONFIG_ATOMICS
    jsPalMutexLazyInitialize(pal, &jsClassIdMutex, &jsClassIdMutexState);
    pthread_mutex_lock(&jsClassIdMutex);
#endif
    class_id = *pclassId;
    if (class_id == 0) {
        class_id = jsClassIdAllocate++;
        *pclassId = class_id;
    }
#ifdef CONFIG_ATOMICS
    pthread_mutex_unlock(&jsClassIdMutex);
#endif
    return class_id;
}

JSClassID JS_GetClassID(JSValueConst v)
{
    JSObject *p;
    if (v.tag() != JS_TAG_OBJECT)
        return JS_INVALID_CLASS_ID;
    p = JS_VALUE_GET_OBJ(v);
    return p->class_id;
}

BOOL JSRuntime::IsRegisteredClass(JSClassID class_id)
{
    JSRuntime *runtime = this;
    return (class_id < runtime->class_count &&
            runtime->classArray[class_id].class_id != 0);
}

/* create a new object internal class. Return -1 if error, 0 if
   OK. The finalizer can be NULL if none is needed. */
int JSRuntime::NewClass1(JSClassID class_id, const JSClassDef *classDefinition, JSAtom name)
{
    JSRuntime *runtime = this;
    int new_size, i;
    JSClass *cl, *newClassArray;
    struct listHead *el;

    if (class_id >= (1 << 16))
        return -1;
    if (class_id < runtime->class_count &&
        runtime->classArray[class_id].class_id != 0)
        return -1;

    if (class_id >= runtime->class_count) {
        new_size = maximumInt(JS_CLASS_INIT_COUNT,
                           maximumInt(class_id + 1, runtime->class_count * 3 / 2));

        /* reallocate the context class prototype array, if any */
        listForEach(el, &runtime->contextList) {
            JSContext *context = listEntry(el, JSContext, link);
            JSValue *newTable;
            newTable = (JSValue *)runtime->Realloc(context->classPrototype,
                                    jsArraySize(new_size, sizeof(context->classPrototype[0])));
            if (!newTable)
                return -1;
            for(i = runtime->class_count; i < new_size; i++)
                newTable[i] = JS_NULL;
            context->classPrototype = newTable;
        }
        /* reallocate the class array */
        newClassArray = (JSClass *)runtime->Realloc(runtime->classArray,
                                        jsArraySize(new_size, sizeof(JSClass)));
        if (!newClassArray)
            return -1;
        memset(newClassArray + runtime->class_count, 0,
               (new_size - runtime->class_count) * sizeof(JSClass));
        runtime->classArray = newClassArray;
        runtime->class_count = new_size;
    }
    cl = &runtime->classArray[class_id];
    cl->class_id = class_id;
    cl->class_name = runtime->DupAtom(name);
    cl->finalizer = classDefinition->finalizer;
    cl->gc_mark = classDefinition->gc_mark;
    cl->call = classDefinition->call;
    cl->exotic = classDefinition->exotic;
    return 0;
}

int JSRuntime::NewClass(JSClassID class_id, const JSClassDef *classDefinition)
{
    JSRuntime *runtime = this;
    int returnValue, length;
    JSAtom name;

    length = strlen(classDefinition->class_name);
    name = __JS_FindAtom(runtime, classDefinition->class_name, length, JS_ATOM_TYPE_STRING);
    if (name == JS_ATOM_NULL) {
        name = __JS_NewAtomInit(runtime, classDefinition->class_name, length, JS_ATOM_TYPE_STRING);
        if (name == JS_ATOM_NULL)
            return -1;
    }
    returnValue = runtime->NewClass1(class_id, classDefinition, name);
    runtime->FreeAtom(name);
    return returnValue;
}
