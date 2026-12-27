/*
 * QuickJS Javascript Engine
 *
 * WeakRef and FinalizationRegistry
 *
 * See quickjs.c for the license.
 */

#include "../internal.h"

/* WeakRef */

typedef struct JSWeakRefData {
    JSWeakRefHeader weakrefHeader;
    JSValue target;
} JSWeakRefData;

static void jsWeakrefFinalizer(JSRuntime *runtime, JSValue value)
{
    JSWeakRefData *wrd = (JSWeakRefData *)JS_GetOpaque(value, JS_CLASS_WEAK_REF);
    if (!wrd)
        return;
    runtime->WeakrefFree(wrd->target);
    listDel(&wrd->weakrefHeader.link);
    runtime->Free(wrd);
}

void weakrefDeleteWeakref(JSRuntime *runtime, JSWeakRefHeader *wh)
{
    JSWeakRefData *wrd = containerOf(wh, JSWeakRefData, weakrefHeader);

    if (!jsWeakrefIsLive(wrd->target)) {
        runtime->WeakrefFree(wrd->target);
        wrd->target = JS_UNDEFINED;
    }
}

static JSValue jsWeakrefConstructor(JSContext *context, JSValueConst new_target,
                                      int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst argument;
    JSValue object;

    if (JS_IsUndefined(new_target))
        return context->ThrowTypeError("constructor requires 'new'");
    argument = argumentValues[0];
    if (!jsWeakrefIsTarget(argument))
        return context->ThrowTypeError("invalid target");
    object = context->CreateFromConstructor(new_target, JS_CLASS_WEAK_REF);
    if (JS_IsException(object))
        return JS_EXCEPTION;
    JSWeakRefData *wrd = (JSWeakRefData *)context->Mallocz(sizeof(*wrd));
    if (!wrd) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    wrd->target = jsWeakrefNew(context, argument);
    wrd->weakrefHeader.weakrefType = JSWeakRefHeaderTypeEnum::JS_WEAKREF_TYPE_WEAKREF;
    listAddTail(&wrd->weakrefHeader.link, &context->runtime->weakrefList);
    JS_SetOpaque(object, wrd);
    return object;
}

static JSValue jsWeakrefDeref(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues)
{
    JSWeakRefData *wrd = (JSWeakRefData *)context->GetOpaque2(thisValue, JS_CLASS_WEAK_REF);
    if (!wrd)
        return JS_EXCEPTION;
    if (jsWeakrefIsLive(wrd->target)) 
        return context->DupValue(wrd->target);
    else
        return JS_UNDEFINED;
}

static const JSCFunctionListEntry jsWeakrefPrototypeFunctions[] = {
    JS_CFUNC_DEF("deref", 0, jsWeakrefDeref ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "WeakRef", JS_PROP_CONFIGURABLE ),
};

static const JSClassShortDef jsWeakrefClassDefinition[] = {
    { JS_ATOM_WeakRef, jsWeakrefFinalizer, NULL }, /* JS_CLASS_WEAK_REF */
};

typedef struct JSFinRecEntry {
    struct listHead link;
    JSValue target;
    JSValue heldValue;
    JSValue token;
} JSFinRecEntry;

typedef struct JSFinalizationRegistryData {
    JSWeakRefHeader weakrefHeader;
    struct listHead entries; /* list of JSFinRecEntry.link */
    JSContext *realm;
    JSValue cb;
} JSFinalizationRegistryData;

static void jsFinrecFinalizer(JSRuntime *runtime, JSValue value)
{
    JSFinalizationRegistryData *frd = (JSFinalizationRegistryData *)JS_GetOpaque(value, JS_CLASS_FINALIZATION_REGISTRY);
    if (frd) {
        struct listHead *el, *el1;
        listForEachSafe(el, el1, &frd->entries) {
            JSFinRecEntry *fre = listEntry(el, JSFinRecEntry, link);
            runtime->WeakrefFree(fre->target);
            runtime->WeakrefFree(fre->token);
            runtime->FreeValue(fre->heldValue);
            runtime->Free(fre);
        }
        runtime->FreeValue(frd->cb);
        JS_FreeContext(frd->realm);
        listDel(&frd->weakrefHeader.link);
        runtime->Free(frd);
    }
}

static void jsFinrecMark(JSRuntime *runtime, JSValueConst value,
                           JS_MarkFunc *markFunction)
{
    JSFinalizationRegistryData *frd = (JSFinalizationRegistryData *)JS_GetOpaque(value, JS_CLASS_FINALIZATION_REGISTRY);
    struct listHead *el;
    if (frd) {
        listForEach(el, &frd->entries) {
            JSFinRecEntry *fre = listEntry(el, JSFinRecEntry, link);
            runtime->MarkValue(fre->heldValue, markFunction);
        }
        runtime->MarkValue(frd->cb, markFunction);
        markFunction(runtime, &frd->realm->header);
    }
}

static JSValue jsFinrecJob(JSContext *context, int argumentCount, JSValueConst *argumentValues)
{
    return context->Call(argumentValues[0], JS_UNDEFINED, 1, &argumentValues[1]);
}

void finrecDeleteWeakref(JSRuntime *runtime, JSWeakRefHeader *wh)
{
    JSFinalizationRegistryData *frd = containerOf(wh, JSFinalizationRegistryData, weakrefHeader);
    struct listHead *el, *el1;

    listForEachSafe(el, el1, &frd->entries) {
        JSFinRecEntry *fre = listEntry(el, JSFinRecEntry, link);

        if (!jsWeakrefIsLive(fre->token)) {
            runtime->WeakrefFree(fre->token);
            fre->token = JS_UNDEFINED;
        }

        if (!jsWeakrefIsLive(fre->target)) {
            JSValueConst arguments[2];
            arguments[0] = frd->cb;
            arguments[1] = fre->heldValue;
            /* no exception is raised to avoid recursing into the GC */
            JS_EnqueueJob2(frd->realm, jsFinrecJob, 2, arguments, TRUE);
                
            runtime->WeakrefFree(fre->target);
            runtime->WeakrefFree(fre->token);
            runtime->FreeValue(fre->heldValue);
            listDel(&fre->link);
            runtime->Free(fre);
        }
    }
}

static JSValue jsFinrecConstructor(JSContext *context, JSValueConst new_target,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst cb;
    JSValue object;
    JSFinalizationRegistryData *frd;
    
    if (JS_IsUndefined(new_target))
        return context->ThrowTypeError("constructor requires 'new'");
    cb = argumentValues[0];
    if (!JS_IsFunction(context, cb))
        return context->ThrowTypeError("argument must be a function");

    object = context->CreateFromConstructor(new_target, JS_CLASS_FINALIZATION_REGISTRY);
    if (JS_IsException(object))
        return JS_EXCEPTION;
    frd = (JSFinalizationRegistryData *)context->Mallocz(sizeof(*frd));
    if (!frd) {
        context->FreeValue(object);
        return JS_EXCEPTION;
    }
    frd->weakrefHeader.weakrefType = JSWeakRefHeaderTypeEnum::JS_WEAKREF_TYPE_FINREC;
    listAddTail(&frd->weakrefHeader.link, &context->runtime->weakrefList);
    initializeListHead(&frd->entries);
    frd->realm = context->DupContext();
    frd->cb = context->DupValue(cb);
    JS_SetOpaque(object, frd);
    return object;
}

static JSValue jsFinrecRegister(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst target, heldValue, token;
    JSFinalizationRegistryData *frd;
    JSFinRecEntry *fre;

    frd = (JSFinalizationRegistryData *)context->GetOpaque2(thisValue, JS_CLASS_FINALIZATION_REGISTRY);
    if (!frd)
        return JS_EXCEPTION;
    target = argumentValues[0];
    heldValue = argumentValues[1];
    token = argumentCount > 2 ? argumentValues[2] : JS_UNDEFINED;

    if (!jsWeakrefIsTarget(target))
        return context->ThrowTypeError("invalid target");
    if (jsSameValue(context, target, heldValue))
        return context->ThrowTypeError("held value cannot be the target");
    if (!JS_IsUndefined(token) && !jsWeakrefIsTarget(token))
        return context->ThrowTypeError("invalid unregister token");
    fre = (JSFinRecEntry *)context->Malloc(sizeof(*fre));
    if (!fre)
        return JS_EXCEPTION;
    fre->target = jsWeakrefNew(context, target);
    fre->heldValue = context->DupValue(heldValue);
    fre->token = jsWeakrefNew(context, token);
    listAddTail(&fre->link, &frd->entries);
    return JS_UNDEFINED;
}

static JSValue jsFinrecUnregister(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues)
{
    JSFinalizationRegistryData *frd = (JSFinalizationRegistryData *)context->GetOpaque2(thisValue, JS_CLASS_FINALIZATION_REGISTRY);
    JSValueConst token;
    BOOL removed;
    struct listHead *el, *el1;

    if (!frd)
        return JS_EXCEPTION;
    token = argumentValues[0];
    if (!jsWeakrefIsTarget(token))
        return context->ThrowTypeError("invalid unregister token");

    removed = FALSE;
    listForEachSafe(el, el1, &frd->entries) {
        JSFinRecEntry *fre = listEntry(el, JSFinRecEntry, link);
        if (jsWeakrefIsLive(fre->token) && jsSameValue(context, fre->token, token)) {
            context->runtime->WeakrefFree(fre->target);
            context->runtime->WeakrefFree(fre->token);
            context->FreeValue(fre->heldValue);
            listDel(&fre->link);
            context->Free(fre);
            removed = TRUE;
        }
    }
    return context->NewBool(removed);
}

static const JSCFunctionListEntry jsFinrecPrototypeFunctions[] = {
    JS_CFUNC_DEF("register", 2, jsFinrecRegister ),
    JS_CFUNC_DEF("unregister", 1, jsFinrecUnregister ),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "FinalizationRegistry", JS_PROP_CONFIGURABLE ),
};

static const JSClassShortDef jsFinrecClassDefinition[] = {
    { JS_ATOM_FinalizationRegistry, jsFinrecFinalizer, jsFinrecMark }, /* JS_CLASS_FINALIZATION_REGISTRY */
};

int JSContext::AddIntrinsicWeakRef()
{
    JSContext *context = this;
    JSRuntime *runtime = context->runtime;
    JSValue object;
    
    /* WeakRef */
    if (!runtime->IsRegisteredClass(JS_CLASS_WEAK_REF)) {
        if (initializeClassRange(runtime, jsWeakrefClassDefinition, JS_CLASS_WEAK_REF,
                             countof(jsWeakrefClassDefinition)))
            return -1;
    }
    object = context->NewCConstructor(JS_CLASS_WEAK_REF, CSTR("WeakRef"),
                             jsWeakrefConstructor, 1, JS_CFUNC_constructor_or_func, 0,
                             JS_UNDEFINED,
                             NULL, 0,
                             jsWeakrefPrototypeFunctions, countof(jsWeakrefPrototypeFunctions),
                             0);
    if (JS_IsException(object))
        return -1;
    context->FreeValue(object);

    /* FinalizationRegistry */
    if (!runtime->IsRegisteredClass(JS_CLASS_FINALIZATION_REGISTRY)) {
        if (initializeClassRange(runtime, jsFinrecClassDefinition, JS_CLASS_FINALIZATION_REGISTRY,
                             countof(jsFinrecClassDefinition)))
            return -1;
    }

    object = context->NewCConstructor(JS_CLASS_FINALIZATION_REGISTRY, CSTR("FinalizationRegistry"),
                             jsFinrecConstructor, 1, JS_CFUNC_constructor_or_func, 0,
                             JS_UNDEFINED,
                             NULL, 0,
                             jsFinrecPrototypeFunctions, countof(jsFinrecPrototypeFunctions),
                             0);
    if (JS_IsException(object))
        return -1;
    context->FreeValue(object);
    return 0;
}
