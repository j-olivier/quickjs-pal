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
void js_pal_mutex_lazy_init(JSPal *pal, pthread_mutex_t *mutex, uint32_t *state)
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

static pthread_mutex_t js_class_id_mutex;
static uint32_t js_class_id_mutex_state;
#endif

/* a new class ID is allocated if *pclass_id != 0 */
JSClassID JS_NewClassID(JSClassID *pclass_id, JSPal *pal)
{
    JSClassID class_id;
#ifdef CONFIG_ATOMICS
    js_pal_mutex_lazy_init(pal, &js_class_id_mutex, &js_class_id_mutex_state);
    pthread_mutex_lock(&js_class_id_mutex);
#endif
    class_id = *pclass_id;
    if (class_id == 0) {
        class_id = js_class_id_alloc++;
        *pclass_id = class_id;
    }
#ifdef CONFIG_ATOMICS
    pthread_mutex_unlock(&js_class_id_mutex);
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
    JSRuntime *rt = this;
    return (class_id < rt->class_count &&
            rt->class_array[class_id].class_id != 0);
}

/* create a new object internal class. Return -1 if error, 0 if
   OK. The finalizer can be NULL if none is needed. */
int JSRuntime::NewClass1(JSClassID class_id, const JSClassDef *class_def, JSAtom name)
{
    JSRuntime *rt = this;
    int new_size, i;
    JSClass *cl, *new_class_array;
    struct list_head *el;

    if (class_id >= (1 << 16))
        return -1;
    if (class_id < rt->class_count &&
        rt->class_array[class_id].class_id != 0)
        return -1;

    if (class_id >= rt->class_count) {
        new_size = max_int(JS_CLASS_INIT_COUNT,
                           max_int(class_id + 1, rt->class_count * 3 / 2));

        /* reallocate the context class prototype array, if any */
        list_for_each(el, &rt->context_list) {
            JSContext *ctx = list_entry(el, JSContext, link);
            JSValue *new_tab;
            new_tab = (JSValue *)rt->Realloc(ctx->class_proto,
                                    js_array_size(new_size, sizeof(ctx->class_proto[0])));
            if (!new_tab)
                return -1;
            for(i = rt->class_count; i < new_size; i++)
                new_tab[i] = JS_NULL;
            ctx->class_proto = new_tab;
        }
        /* reallocate the class array */
        new_class_array = (JSClass *)rt->Realloc(rt->class_array,
                                        js_array_size(new_size, sizeof(JSClass)));
        if (!new_class_array)
            return -1;
        memset(new_class_array + rt->class_count, 0,
               (new_size - rt->class_count) * sizeof(JSClass));
        rt->class_array = new_class_array;
        rt->class_count = new_size;
    }
    cl = &rt->class_array[class_id];
    cl->class_id = class_id;
    cl->class_name = rt->DupAtom(name);
    cl->finalizer = class_def->finalizer;
    cl->gc_mark = class_def->gc_mark;
    cl->call = class_def->call;
    cl->exotic = class_def->exotic;
    return 0;
}

int JSRuntime::NewClass(JSClassID class_id, const JSClassDef *class_def)
{
    JSRuntime *rt = this;
    int ret, len;
    JSAtom name;

    len = strlen(class_def->class_name);
    name = __JS_FindAtom(rt, class_def->class_name, len, JS_ATOM_TYPE_STRING);
    if (name == JS_ATOM_NULL) {
        name = __JS_NewAtomInit(rt, class_def->class_name, len, JS_ATOM_TYPE_STRING);
        if (name == JS_ATOM_NULL)
            return -1;
    }
    ret = rt->NewClass1(class_id, class_def, name);
    rt->FreeAtom(name);
    return ret;
}
