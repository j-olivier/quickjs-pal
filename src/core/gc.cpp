/*
 * QuickJS Javascript Engine
 *
 * garbage collection
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* garbage collection */

static void gcRemoveWeakObjects(JSRuntime *runtime)
{
    struct listHead *el;

    /* add the freed objects to rt->gc_zero_ref_count_list so that
       rt->weakref_list is not modified while we traverse it */
    runtime->gcPhase = JSGCPhaseEnum::JS_GC_PHASE_DECREF; 
        
    listForEach(el, &runtime->weakrefList) {
        JSWeakRefHeader *wh = listEntry(el, JSWeakRefHeader, link);
        switch(wh->weakrefType) {
        case JSWeakRefHeaderTypeEnum::JS_WEAKREF_TYPE_MAP:
            mapDeleteWeakrefs(runtime, wh);
            break;
        case JSWeakRefHeaderTypeEnum::JS_WEAKREF_TYPE_WEAKREF:
            weakrefDeleteWeakref(runtime, wh);
            break;
        case JSWeakRefHeaderTypeEnum::JS_WEAKREF_TYPE_FINREC:
            finrecDeleteWeakref(runtime, wh);
            break;
        default:
            runtime->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "gc_remove_weak_objects: unhandled weakref_type");
            break;
        }
    }

    runtime->gcPhase = JSGCPhaseEnum::JS_GC_PHASE_NONE;
    /* free the freed objects here. */
    freeZeroRefcount(runtime);
}

static void addGcObject(JSRuntime *runtime, JSGCObjectHeader *h,
                          JSGCObjectTypeEnum type)
{
    jsRegisterCode(h)->mark = 0;
    jsRegisterCode(h)->gcObjectType = type;
    listAddTail(&h->link, &runtime->gcObjectList);
}

static void removeGcObject(JSGCObjectHeader *h)
{
    listDel(&h->link);
}

void JSRuntime::MarkValue(JSValueConst value, JS_MarkFunc *markFunction)
{
    JSRuntime *runtime = this;
    if (value.hasReferenceCount()) {
        switch(value.tag()) {
        case JS_TAG_OBJECT:
        case JS_TAG_FUNCTION_BYTECODE:
        case JS_TAG_MODULE:
            markFunction(runtime, (JSGCObjectHeader *)value.asPointer());
            break;
        default:
            break;
        }
    }
}

static void markChildren(JSRuntime *runtime, JSGCObjectHeader *gp,
                          JS_MarkFunc *markFunction)
{
    switch(jsRegisterCode(gp)->gcObjectType) {
    case JS_GC_OBJ_TYPE_JS_OBJECT:
        {
            JSObject *p = (JSObject *)gp;
            JSShapeProperty *shapeProperty;
            JSShape *shape;
            int i;
            shape = p->shape;
            markFunction(runtime, &shape->header);
            /* mark all the fields */
            shapeProperty = getShapeProperty(shape);
            for(i = 0; i < shape->prop_count; i++) {
                JSProperty *propertySlot = &p->property[i];
                if (shapeProperty->atom != JS_ATOM_NULL) {
                    if (shapeProperty->flags & JS_PROP_TMASK) {
                        if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_GETSET) {
                            if (propertySlot->u.getset->getter)
                                markFunction(runtime, &propertySlot->u.getset->getter->header);
                            if (propertySlot->u.getset->setter)
                                markFunction(runtime, &propertySlot->u.getset->setter->header);
                        } else if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_VARREF) {
                            /* Note: the tag does not matter
                               provided it is a GC object */
                            markFunction(runtime, &propertySlot->u.variableReference->header);
                        } else if ((shapeProperty->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT) {
                            runtime->AutoinitMark(propertySlot, markFunction);
                        }
                    } else {
                        runtime->MarkValue(propertySlot->u.value, markFunction);
                    }
                }
                shapeProperty++;
            }

            if (p->class_id != JS_CLASS_OBJECT) {
                JSClassGCMark *gc_mark;
                gc_mark = runtime->classArray[p->class_id].gc_mark;
                if (gc_mark)
                    gc_mark(runtime, JS_MKPTR(JS_TAG_OBJECT, p), markFunction);
            }
        }
        break;
    case JS_GC_OBJ_TYPE_FUNCTION_BYTECODE:
        /* the template objects can be part of a cycle */
        {
            JSFunctionBytecode *b = (JSFunctionBytecode *)gp;
            int i;
            jsVmMark(runtime, b, markFunction);
            for(i = 0; i < b->constantPoolCount; i++) {
                runtime->MarkValue(b->constantPool[i], markFunction);
            }
            if (b->realm)
                markFunction(runtime, &b->realm->header);
        }
        break;
    case JS_GC_OBJ_TYPE_VAR_REF:
        {
            JSVarRef *variableReference = (JSVarRef *)gp;
            if (variableReference->isDetached) {
                runtime->MarkValue(*variableReference->pvalue, markFunction);
            } else {
                JSStackFrame *frame = variableReference->stackFrame;
                if (frame->jsMode & JS_MODE_ASYNC) {
                    JSAsyncFunctionState *asyncFunction = containerOf(frame, JSAsyncFunctionState, frame);
                    markFunction(runtime, &asyncFunction->header);
                }
            }
        }
        break;
    case JS_GC_OBJ_TYPE_ASYNC_FUNCTION:
        {
            JSAsyncFunctionState *s = (JSAsyncFunctionState *)gp;
            JSStackFrame *frame = &s->frame;
            JSValue *stackPointer;

            if (!s->isCompleted) {
                runtime->MarkValue(frame->currentFunction, markFunction);
                runtime->MarkValue(s->thisValue, markFunction);
                /* sf->cur_sp = NULL if the function is running */
                if (frame->currentStackPointer) {
                    /* if the function is running, cur_sp is not known so we
                       cannot mark the stack. Marking the variables is not needed
                       because a running function cannot be part of a removable
                       cycle */
                    for(stackPointer = frame->argumentBuffer; stackPointer < frame->currentStackPointer; stackPointer++)
                        runtime->MarkValue(*stackPointer, markFunction);
                }
            }
            runtime->MarkValue(s->resolvingFunctions[0], markFunction);
            runtime->MarkValue(s->resolvingFunctions[1], markFunction);
        }
        break;
    case JS_GC_OBJ_TYPE_SHAPE:
        {
            JSShape *shape = (JSShape *)gp;
            if (shape->prototype != NULL) {
                markFunction(runtime, &shape->prototype->header);
            }
        }
        break;
    case JS_GC_OBJ_TYPE_JS_CONTEXT:
        {
            JSContext *context = (JSContext *)gp;
            runtime->MarkContext(context, markFunction);
        }
        break;
    case JS_GC_OBJ_TYPE_MODULE:
        {
            JSModuleDef *m = (JSModuleDef *)gp;
            runtime->MarkModuleDef(m, markFunction);
        }
        break;
    default:
        runtime->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "mark_children: unhandled gc_obj_type");
        break;
    }
}

static void gcDecrefChild(JSRuntime *runtime, JSGCObjectHeader *p)
{
    assert(jsRegisterCode(p)->ref_count > 0);
    jsRegisterCode(p)->ref_count--;
    if (jsRegisterCode(p)->ref_count == 0 && jsRegisterCode(p)->mark == 1) {
        listDel(&p->link);
        listAddTail(&p->link, &runtime->temporaryObjectList);
    }
}

static void gcDecref(JSRuntime *runtime)
{
    struct listHead *el, *el1;
    JSGCObjectHeader *p;

    initializeListHead(&runtime->temporaryObjectList);

    /* decrement the refcount of all the children of all the GC
       objects and move the GC objects with zero refcount to
       tmp_obj_list */
    listForEachSafe(el, el1, &runtime->gcObjectList) {
        p = listEntry(el, JSGCObjectHeader, link);
        assert(jsRegisterCode(p)->mark == 0);
        markChildren(runtime, p, gcDecrefChild);
        jsRegisterCode(p)->mark = 1;
        if (jsRegisterCode(p)->ref_count == 0) {
            listDel(&p->link);
            listAddTail(&p->link, &runtime->temporaryObjectList);
        }
    }
}

static void gcScanIncrefChild(JSRuntime *runtime, JSGCObjectHeader *p)
{
    jsRegisterCode(p)->ref_count++;
    if (jsRegisterCode(p)->ref_count == 1) {
        /* ref_count was 0: remove from tmp_obj_list and add at the
           end of gc_obj_list */
        listDel(&p->link);
        listAddTail(&p->link, &runtime->gcObjectList);
        jsRegisterCode(p)->mark = 0; /* reset the mark for the next GC call */
    }
}

static void gcScanIncrefChild2(JSRuntime *runtime, JSGCObjectHeader *p)
{
    jsRegisterCode(p)->ref_count++;
}

static void gcScan(JSRuntime *runtime)
{
    struct listHead *el;
    JSGCObjectHeader *p;

    /* keep the objects with a refcount > 0 and their children. */
    listForEach(el, &runtime->gcObjectList) {
        p = listEntry(el, JSGCObjectHeader, link);
        assert(jsRegisterCode(p)->ref_count > 0);
        jsRegisterCode(p)->mark = 0; /* reset the mark for the next GC call */
        markChildren(runtime, p, gcScanIncrefChild);
    }

    /* restore the refcount of the objects to be deleted. */
    listForEach(el, &runtime->temporaryObjectList) {
        p = listEntry(el, JSGCObjectHeader, link);
        markChildren(runtime, p, gcScanIncrefChild2);
    }
}

static void gcFreeCycles(JSRuntime *runtime)
{
    struct listHead *el, *el1;
    JSGCObjectHeader *p;
#ifdef DUMP_GC_FREE
    BOOL headerDone = FALSE;
#endif

    runtime->gcPhase = JSGCPhaseEnum::JS_GC_PHASE_REMOVE_CYCLES;

    for(;;) {
        el = runtime->temporaryObjectList.next;
        if (el == &runtime->temporaryObjectList)
            break;
        p = listEntry(el, JSGCObjectHeader, link);
        /* Only need to free the GC object associated with JS values
           or async functions. The rest will be automatically removed
           because they must be referenced by them. */
        switch(jsRegisterCode(p)->gcObjectType) {
        case JS_GC_OBJ_TYPE_JS_OBJECT:
        case JS_GC_OBJ_TYPE_FUNCTION_BYTECODE:
        case JS_GC_OBJ_TYPE_ASYNC_FUNCTION:
        case JS_GC_OBJ_TYPE_MODULE:
#ifdef DUMP_GC_FREE
            if (!headerDone) {
                printf("Freeing cycles:\n");
                runtime->DumpObjectHeader();
                headerDone = TRUE;
            }
            runtime->DumpGCObject(p);
#endif
            freeGcObject(runtime, p);
            break;
        default:
            listDel(&p->link);
            listAddTail(&p->link, &runtime->gcZeroReferenceCountList);
            break;
        }
    }
    runtime->gcPhase = JSGCPhaseEnum::JS_GC_PHASE_NONE;

    listForEachSafe(el, el1, &runtime->gcZeroReferenceCountList) {
        p = listEntry(el, JSGCObjectHeader, link);
        assert(jsRegisterCode(p)->gcObjectType == JS_GC_OBJ_TYPE_JS_OBJECT ||
               jsRegisterCode(p)->gcObjectType == JS_GC_OBJ_TYPE_FUNCTION_BYTECODE ||
               jsRegisterCode(p)->gcObjectType == JS_GC_OBJ_TYPE_ASYNC_FUNCTION ||
               jsRegisterCode(p)->gcObjectType == JS_GC_OBJ_TYPE_MODULE);
        if (jsRegisterCode(p)->gcObjectType == JS_GC_OBJ_TYPE_JS_OBJECT &&
            ((JSObject *)p)->weakrefCount != 0) {
            /* keep the object because there are weak references to it */
            jsRegisterCode(p)->mark = 0;
        } else {
            runtime->Free(p);
        }
    }

    initializeListHead(&runtime->gcZeroReferenceCountList);
}

void JSRuntime::RunGCInternal(BOOL removeWeakObjects)
{
    JSRuntime *runtime = this;
    if (removeWeakObjects) {
        /* free the weakly referenced object or symbol structures, delete
           the associated Map/Set entries and queue the finalization
           registry callbacks. */
        gcRemoveWeakObjects(runtime);
    }
    
    /* decrement the reference of the children of each object. mark =
       1 after this pass. */
    gcDecref(runtime);

    /* keep the GC objects with a non zero refcount and their childs */
    gcScan(runtime);

    /* free the GC objects in a cycle */
    gcFreeCycles(runtime);
}

void JSRuntime::RunGC()
{
    JSRuntime *runtime = this;
    runtime->RunGCInternal(TRUE);
}

/* Return false if not an object or if the object has already been
   freed (zombie objects are visible in finalizers when freeing
   cycles). */
BOOL JSRuntime::IsLiveObject(JSValueConst object)
{
    JSObject *p;
    if (!JS_IsObject(object))
        return FALSE;
    p = JS_VALUE_GET_OBJ(object);
    return !p->freeMark;
}
