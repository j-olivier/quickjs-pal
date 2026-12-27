/*
 * QuickJS Javascript Engine
 *
 * modules
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* 'name' is freed. The module is referenced by 'ctx->loaded_modules' */
static JSModuleDef *jsNewModuleDefinition(JSContext *context, JSAtom name)
{
    JSModuleDef *m;
    m = (JSModuleDef *)context->Mallocz(sizeof(*m));
    if (!m) {
        context->FreeAtom(name);
        return NULL;
    }
    jsRegisterCode(m)->ref_count = 1;
    addGcObject(context->runtime, &m->header, JS_GC_OBJ_TYPE_MODULE);
    m->module_name = name;
    m->moduleNanoseconds = JS_UNDEFINED;
    m->functionObject = JS_UNDEFINED;
    m->evalException = JS_UNDEFINED;
    m->metaObject = JS_UNDEFINED;
    m->promise = JS_UNDEFINED;
    m->resolvingFunctions[0] = JS_UNDEFINED;
    m->resolvingFunctions[1] = JS_UNDEFINED;
    m->privateValue = JS_UNDEFINED;
    m->attributes = JS_UNDEFINED;
    listAddTail(&m->link, &context->loadedModules);
    return m;
}

void JSRuntime::MarkModuleDef(JSModuleDef *m, JS_MarkFunc *markFunction)
{
    JSRuntime *runtime = this;
    int i;

    for(i = 0; i < m->reqModuleEntriesCount; i++) {
        JSReqModuleEntry *rme = &m->reqModuleEntries[i];
        runtime->MarkValue(rme->attributes, markFunction);
    }
    
    for(i = 0; i < m->exportEntriesCount; i++) {
        JSExportEntry *me = &m->exportEntries[i];
        if (me->exportType == JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL &&
            me->u.local.variableReference) {
            markFunction(runtime, &me->u.local.variableReference->header);
        }
    }

    runtime->MarkValue(m->moduleNanoseconds, markFunction);
    runtime->MarkValue(m->functionObject, markFunction);
    runtime->MarkValue(m->evalException, markFunction);
    runtime->MarkValue(m->metaObject, markFunction);
    runtime->MarkValue(m->promise, markFunction);
    runtime->MarkValue(m->resolvingFunctions[0], markFunction);
    runtime->MarkValue(m->resolvingFunctions[1], markFunction);
    runtime->MarkValue(m->privateValue, markFunction);
    runtime->MarkValue(m->attributes, markFunction);
}

void JSRuntime::FreeModuleDef(JSModuleDef *m)
{
    JSRuntime *runtime = this;
    int i;

    runtime->FreeAtom(m->module_name);

    for(i = 0; i < m->reqModuleEntriesCount; i++) {
        JSReqModuleEntry *rme = &m->reqModuleEntries[i];
        runtime->FreeAtom(rme->module_name);
        runtime->FreeValue(rme->attributes);
    }
    runtime->Free(m->reqModuleEntries);

    for(i = 0; i < m->exportEntriesCount; i++) {
        JSExportEntry *me = &m->exportEntries[i];
        if (me->exportType == JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL)
            freeVariableReference(runtime, me->u.local.variableReference);
        runtime->FreeAtom(me->export_name);
        runtime->FreeAtom(me->local_name);
    }
    runtime->Free(m->exportEntries);

    runtime->Free(m->starExportEntries);

    for(i = 0; i < m->importEntriesCount; i++) {
        JSImportEntry *mi = &m->importEntries[i];
        runtime->FreeAtom(mi->importName);
    }
    runtime->Free(m->importEntries);
    runtime->Free(m->asyncParentModules);

    runtime->FreeValue(m->moduleNanoseconds);
    runtime->FreeValue(m->functionObject);
    runtime->FreeValue(m->evalException);
    runtime->FreeValue(m->metaObject);
    runtime->FreeValue(m->promise);
    runtime->FreeValue(m->resolvingFunctions[0]);
    runtime->FreeValue(m->resolvingFunctions[1]);
    runtime->FreeValue(m->privateValue);
    runtime->FreeValue(m->attributes);
    /* during the GC the finalizers are called in an arbitrary
       order so the module may no longer be referenced by the JSContext list */
    if (m->link.next) {
        listDel(&m->link);
    }
    removeGcObject(&m->header);
    if (runtime->gcPhase == JSGCPhaseEnum::JS_GC_PHASE_REMOVE_CYCLES && jsRegisterCode(m)->ref_count != 0) {
        listAddTail(&m->header.link, &runtime->gcZeroReferenceCountList);
    } else {
        runtime->Free(m);
    }
}

static int addReqModuleEntry(JSContext *context, JSModuleDef *m,
                                JSAtom module_name, JSValueConst attributes)
{
    JSReqModuleEntry *rme;

    if (jsExpandArray(context, &m->reqModuleEntries,
                        &m->reqModuleEntriesSize,
                        m->reqModuleEntriesCount + 1))
        return -1;
    rme = &m->reqModuleEntries[m->reqModuleEntriesCount++];
    rme->module_name = context->DupAtom(module_name);
    rme->module = NULL;
    rme->attributes = context->DupValue(attributes);
    return m->reqModuleEntriesCount - 1;
}

static JSExportEntry *findExportEntry(JSContext *context, JSModuleDef *m,
                                        JSAtom export_name)
{
    JSExportEntry *me;
    int i;
    for(i = 0; i < m->exportEntriesCount; i++) {
        me = &m->exportEntries[i];
        if (me->export_name == export_name)
            return me;
    }
    return NULL;
}

static JSExportEntry *addExportEntry2(JSContext *context,
                                        JSParseState *s, JSModuleDef *m,
                                       JSAtom local_name, JSAtom export_name,
                                       JSExportTypeEnum exportType)
{
    JSExportEntry *me;

    if (findExportEntry(context, m, export_name)) {
        char buf1[ATOM_GET_STR_BUF_SIZE];
        if (s) {
            jsParseError(s, "duplicate exported name '%s'",
                           JS_AtomGetStr(context, buf1, sizeof(buf1), export_name));
        } else {
            context->ThrowSyntaxErrorAtom("duplicate exported name '%s'", export_name);
        }
        return NULL;
    }

    if (jsExpandArray(context, &m->exportEntries,
                        &m->exportEntriesSize,
                        m->exportEntriesCount + 1))
        return NULL;
    me = &m->exportEntries[m->exportEntriesCount++];
    memset(me, 0, sizeof(*me));
    me->local_name = context->DupAtom(local_name);
    me->export_name = context->DupAtom(export_name);
    me->exportType = exportType;
    return me;
}

static JSExportEntry *addExportEntry(JSParseState *s, JSModuleDef *m,
                                       JSAtom local_name, JSAtom export_name,
                                       JSExportTypeEnum exportType)
{
    return addExportEntry2(s->context, s, m, local_name, export_name,
                             exportType);
}

static int addStarExportEntry(JSContext *context, JSModuleDef *m,
                                 int reqModuleIndex)
{
    JSStarExportEntry *se;

    if (jsExpandArray(context, &m->starExportEntries,
                        &m->starExportEntriesSize,
                        m->starExportEntriesCount + 1))
        return -1;
    se = &m->starExportEntries[m->starExportEntriesCount++];
    se->reqModuleIndex = reqModuleIndex;
    return 0;
}

/* create a C module */
JSModuleDef *JSContext::NewCModule(CString nameString, JSModuleInitFunc *func)
{
    JSContext *context = this;
    JSModuleDef *m;
    JSAtom name;
    name = context->NewAtom(nameString);
    if (name == JS_ATOM_NULL)
        return NULL;
    m = jsNewModuleDefinition(context, name);
    if (!m)
        return NULL;
    m->initializeFunction = func;
    return m;
}

int JSContext::AddModuleExport(JSModuleDef *m, CString export_name)
{
    JSContext *context = this;
    JSExportEntry *me;
    JSAtom name;
    name = context->NewAtom(export_name);
    if (name == JS_ATOM_NULL)
        return -1;
    me = addExportEntry2(context, NULL, m, JS_ATOM_NULL, name,
                           JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL);
    context->FreeAtom(name);
    if (!me)
        return -1;
    else
        return 0;
}

int JSContext::SetModuleExport(JSModuleDef *m, CString export_name, JSValue value)
{
    JSContext *context = this;
    JSExportEntry *me;
    JSAtom name;
    name = context->NewAtom(export_name);
    if (name == JS_ATOM_NULL)
        goto fail;
    me = findExportEntry(context, m, name);
    context->FreeAtom(name);
    if (!me)
        goto fail;
    set_value(context, me->u.local.variableReference->pvalue, value);
    return 0;
 fail:
    context->FreeValue(value);
    return -1;
}

int JSContext::SetModulePrivateValue(JSModuleDef *m, JSValue value)
{
    JSContext *context = this;
    set_value(context, &m->privateValue, value);
    return 0;
}

JSValue JSContext::GetModulePrivateValue(JSModuleDef *m)
{
    JSContext *context = this;
    return context->DupValue(m->privateValue);
}

void JSRuntime::SetModuleLoaderFunc(JSModuleNormalizeFunc *moduleNormalize, JSModuleLoaderFunc *moduleLoader, void *opaque)
{
    JSRuntime *runtime = this;
    runtime->moduleNormalizeFunction = moduleNormalize;
    runtime->moduleLoaderHasAttribute = FALSE;
    runtime->u.moduleLoaderFunction = moduleLoader;
    runtime->moduleCheckAttrs = NULL;
    runtime->moduleLoaderOpaque = opaque;
}

void JSRuntime::SetModuleLoaderFunc2(JSModuleNormalizeFunc *moduleNormalize, JSModuleLoaderFunc2 *moduleLoader, JSModuleCheckSupportedImportAttributes *moduleCheckAttrs, void *opaque)
{
    JSRuntime *runtime = this;
    runtime->moduleNormalizeFunction = moduleNormalize;
    runtime->moduleLoaderHasAttribute = TRUE;
    runtime->u.moduleLoaderFunc2 = moduleLoader;
    runtime->moduleCheckAttrs = moduleCheckAttrs;
    runtime->moduleLoaderOpaque = opaque;
}

/* default module filename normalizer */
static char *jsDefaultModuleNormalizeName(JSContext *context,
                                              const char *base_name,
                                              const char *name)
{
    char *filename, *p;
    const char *r;
    int cap;
    int length;

    if (name[0] != '.') {
        /* if no initial dot, the module name is not modified */
        return context->Strdup(CString::FromNul(name, CSTRING_MAX_LEN));
    }

    r = strrchr(base_name, '/');
    if (r)
        length = r - base_name;
    else
        length = 0;

    cap = length + strlen(name) + 1 + 1;
    filename = (char *)context->Malloc(cap);
    if (!filename)
        return NULL;
    memcpy(filename, base_name, length);
    filename[length] = '\0';

    /* we only normalize the leading '..' or '.' */
    r = name;
    for(;;) {
        if (r[0] == '.' && r[1] == '/') {
            r += 2;
        } else if (r[0] == '.' && r[1] == '.' && r[2] == '/') {
            /* remove the last path element of filename, except if "."
               or ".." */
            if (filename[0] == '\0')
                break;
            p = strrchr(filename, '/');
            if (!p)
                p = filename;
            else
                p++;
            if (!strcmp(p, ".") || !strcmp(p, ".."))
                break;
            if (p > filename)
                p--;
            *p = '\0';
            r += 3;
        } else {
            break;
        }
    }
    if (filename[0] != '\0')
        pstrcat(filename, cap, "/");
    pstrcat(filename, cap, r);
    //    printf("normalize: %s %s -> %s\n", base_name, name, filename);
    return filename;
}

/* the objects are assumed to be normal objects with string properties */
static BOOL jsModuleAttributesEqual(JSContext *context, JSValueConst attr1,
                                       JSValueConst attr2)
{
    JSObject *p1, *p2;
    int len1, len2, i;
    JSShapeProperty *prs1, *prs2;
    JSProperty *pr1, *pr2;
    JSShape *shape;
    
    if (JS_IsObject(attr1)) {
        p1 = JS_VALUE_GET_OBJ(attr1);
        len1 = p1->shape->prop_count - p1->shape->deletedPropertyCount;
    } else {
        p1 = NULL;
        len1 = 0;
    }

    if (JS_IsObject(attr2)) {
        p2 = JS_VALUE_GET_OBJ(attr2);
        len2 = p2->shape->prop_count - p2->shape->deletedPropertyCount;
    } else {
        p2 = NULL;
        len2 = 0;
    }
    
    if (len1 != len2)
        return FALSE;
    if (len1 == 0)
        return TRUE;
    shape = p1->shape;
    for(i = 0, prs1 = getShapeProperty(shape); i < shape->prop_count;
        i++, prs1++) {
        if (prs1->atom != JS_ATOM_NULL) {
            assert((prs1->flags & JS_PROP_TMASK) == 0);
            prs2 = findOwnProperty(&pr2, p2, prs1->atom);
            if (!prs2)
                return FALSE;
            assert((prs2->flags & JS_PROP_TMASK) == 0);
            pr1 = &p1->property[i];
            if (!jsSameValue(context, pr1->u.value, pr2->u.value))
                return FALSE;
        }
    }
    return TRUE;
}

static JSModuleDef *jsFindLoadedModule(JSContext *context, JSAtom name, JSValueConst attributes)
{
    struct listHead *el;
    JSModuleDef *m;

    /* first look at the loaded modules */
    listForEach(el, &context->loadedModules) {
        m = listEntry(el, JSModuleDef, link);
        if (m->module_name == name && jsModuleAttributesEqual(context, m->attributes, attributes))
            return m;
    }
    return NULL;
}

static JSModuleDef *jsFindLoadedModuleByName(JSContext *context, JSAtom name)
{
    struct listHead *el;
    JSModuleDef *m;

    /* first look at the loaded modules */
    listForEach(el, &context->loadedModules) {
        m = listEntry(el, JSModuleDef, link);
        if (m->module_name == name)
            return m;
    }
    return NULL;
}

/* return NULL in case of exception (e.g. module could not be loaded) */
static JSModuleDef *jsHostResolveImportedModule(JSContext *context,
                                                    const char *baseCname,
                                                    const char *cname1,
                                                    JSValueConst attributes)
{
    JSRuntime *runtime = context->runtime;
    JSModuleDef *m;
    char *cname;
    JSAtom module_name;

    if (!runtime->moduleNormalizeFunction) {
        cname = jsDefaultModuleNormalizeName(context, baseCname, cname1);
    } else {
        cname = runtime->moduleNormalizeFunction(context, baseCname, cname1,
                                          runtime->moduleLoaderOpaque);
    }
    if (!cname)
        return NULL;

    module_name = context->NewAtom(CString::FromNul(cname, CSTRING_MAX_LEN));
    if (module_name == JS_ATOM_NULL) {
        context->Free(cname);
        return NULL;
    }

    /* first look at the loaded modules */
    m = jsFindLoadedModule(context, module_name, attributes);
    if (m) {
        context->Free(cname);
        context->FreeAtom(module_name);
        return m;
    }

    context->FreeAtom(module_name);

    /* load the module */
    if (!runtime->u.moduleLoaderFunction) {
        /* XXX: use a syntax error ? */
        context->ThrowReferenceError("could not load module '%s'",
                               cname);
        context->Free(cname);
        return NULL;
    }
    if (runtime->moduleLoaderHasAttribute) {
        m = runtime->u.moduleLoaderFunc2(context, cname, runtime->moduleLoaderOpaque, attributes);
    } else {
        m = runtime->u.moduleLoaderFunction(context, cname, runtime->moduleLoaderOpaque);
    }
    if (m) {
        assert(JS_IsUndefined(m->attributes));
        m->attributes = context->DupValue(attributes);
    }
    context->Free(cname);
    return m;
}

static JSModuleDef *jsHostResolveImportedModuleAtom(JSContext *context,
                                                         JSAtom baseModuleName,
                                                         JSAtom moduleName1,
                                                         JSValueConst attributes)
{
    const char *baseCname, *cname;
    JSModuleDef *m;

    baseCname = context->AtomToCString(baseModuleName);
    if (!baseCname)
        return NULL;
    cname = context->AtomToCString(moduleName1);
    if (!cname) {
        context->FreeCString(baseCname);
        return NULL;
    }
    m = jsHostResolveImportedModule(context, baseCname, cname, attributes);
    context->FreeCString(baseCname);
    context->FreeCString(cname);
    return m;
}

typedef struct JSResolveEntry {
    JSModuleDef *module;
    JSAtom name;
} JSResolveEntry;

typedef struct JSResolveState {
    JSResolveEntry *array;
    int size;
    int count;
} JSResolveState;

static int findResolveEntry(JSResolveState *s,
                              JSModuleDef *m, JSAtom name)
{
    int i;
    for(i = 0; i < s->count; i++) {
        JSResolveEntry *re = &s->array[i];
        if (re->module == m && re->name == name)
            return i;
    }
    return -1;
}

static int addResolveEntry(JSContext *context, JSResolveState *s,
                             JSModuleDef *m, JSAtom name)
{
    JSResolveEntry *re;

    if (jsExpandArray(context, &s->array,
                        &s->size, s->count + 1))
        return -1;
    re = &s->array[s->count++];
    re->module = m;
    re->name = context->DupAtom(name);
    return 0;
}

enum class JSResolveResultEnum {
    JS_RESOLVE_RES_EXCEPTION = -1, /* memory alloc error */
    JS_RESOLVE_RES_FOUND = 0,
    JS_RESOLVE_RES_NOT_FOUND,
    JS_RESOLVE_RES_CIRCULAR,
    JS_RESOLVE_RES_AMBIGUOUS,
};

static JSResolveResultEnum jsResolveExport1(JSContext *context,
                                              JSModuleDef **pmodule,
                                              JSExportEntry **pme,
                                              JSModuleDef *m,
                                              JSAtom export_name,
                                              JSResolveState *s)
{
    JSExportEntry *me;

    *pmodule = NULL;
    *pme = NULL;
    if (findResolveEntry(s, m, export_name) >= 0)
        return JSResolveResultEnum::JS_RESOLVE_RES_CIRCULAR;
    if (addResolveEntry(context, s, m, export_name) < 0)
        return JSResolveResultEnum::JS_RESOLVE_RES_EXCEPTION;
    me = findExportEntry(context, m, export_name);
    if (me) {
        if (me->exportType == JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL) {
            /* local export */
            *pmodule = m;
            *pme = me;
            return JSResolveResultEnum::JS_RESOLVE_RES_FOUND;
        } else {
            /* indirect export */
            JSModuleDef *m1;
            m1 = m->reqModuleEntries[me->u.reqModuleIndex].module;
            if (me->local_name == JS_ATOM__star_) {
                /* export ns from */
                *pmodule = m;
                *pme = me;
                return JSResolveResultEnum::JS_RESOLVE_RES_FOUND;
            } else {
                return jsResolveExport1(context, pmodule, pme, m1,
                                          me->local_name, s);
            }
        }
    } else {
        if (export_name != JS_ATOM_default) {
            /* not found in direct or indirect exports: try star exports */
            int i;

            for(i = 0; i < m->starExportEntriesCount; i++) {
                JSStarExportEntry *se = &m->starExportEntries[i];
                JSModuleDef *m1, *resultM;
                JSExportEntry *resultMe;
                JSResolveResultEnum returnValue;

                m1 = m->reqModuleEntries[se->reqModuleIndex].module;
                returnValue = jsResolveExport1(context, &resultM, &resultMe, m1,
                                         export_name, s);
                if (returnValue == JSResolveResultEnum::JS_RESOLVE_RES_AMBIGUOUS ||
                    returnValue == JSResolveResultEnum::JS_RESOLVE_RES_EXCEPTION) {
                    return returnValue;
                } else if (returnValue == JSResolveResultEnum::JS_RESOLVE_RES_FOUND) {
                    if (*pme != NULL) {
                        if (resultMe->local_name != (*pme)->local_name)
                            goto ambiguousResult;
                        if ((*pme)->local_name == JS_ATOM__star_) {
                            /* namespace exports: compare target modules */
                            JSModuleDef *targetM1 = (*pmodule)->reqModuleEntries[(*pme)->u.reqModuleIndex].module;
                            JSModuleDef *targetM2 = resultM->reqModuleEntries[resultMe->u.reqModuleIndex].module;
                            if (targetM1 != targetM2)
                                goto ambiguousResult;
                        } else if (*pmodule != resultM) {
                        ambiguousResult:
                            *pmodule = NULL;
                            *pme = NULL;
                            return JSResolveResultEnum::JS_RESOLVE_RES_AMBIGUOUS;
                        }
                    } else {
                        *pmodule = resultM;
                        *pme = resultMe;
                    }
                }
            }
            if (*pme != NULL)
                return JSResolveResultEnum::JS_RESOLVE_RES_FOUND;
        }
        return JSResolveResultEnum::JS_RESOLVE_RES_NOT_FOUND;
    }
}

/* If the return value is JSResolveResultEnum::JS_RESOLVE_RES_FOUND, return the module
  (*pmodule) and the corresponding local export entry
  (*pme). Otherwise return (NULL, NULL) */
static JSResolveResultEnum jsResolveExport(JSContext *context,
                                             JSModuleDef **pmodule,
                                             JSExportEntry **pme,
                                             JSModuleDef *m,
                                             JSAtom export_name)
{
    JSResolveState ss, *s = &ss;
    int i;
    JSResolveResultEnum returnValue;

    s->array = NULL;
    s->size = 0;
    s->count = 0;

    returnValue = jsResolveExport1(context, pmodule, pme, m, export_name, s);

    for(i = 0; i < s->count; i++)
        context->FreeAtom(s->array[i].name);
    context->Free(s->array);

    return returnValue;
}

static void jsResolveExportThrowError(JSContext *context,
                                          JSResolveResultEnum result,
                                          JSModuleDef *m, JSAtom export_name)
{
    char buf1[ATOM_GET_STR_BUF_SIZE];
    char buf2[ATOM_GET_STR_BUF_SIZE];
    switch(result) {
    case JSResolveResultEnum::JS_RESOLVE_RES_EXCEPTION:
        break;
    default:
    case JSResolveResultEnum::JS_RESOLVE_RES_NOT_FOUND:
        context->ThrowSyntaxError("Could not find export '%s' in module '%s'",
                            JS_AtomGetStr(context, buf1, sizeof(buf1), export_name),
                            JS_AtomGetStr(context, buf2, sizeof(buf2), m->module_name));
        break;
    case JSResolveResultEnum::JS_RESOLVE_RES_CIRCULAR:
        context->ThrowSyntaxError("circular reference when looking for export '%s' in module '%s'",
                            JS_AtomGetStr(context, buf1, sizeof(buf1), export_name),
                            JS_AtomGetStr(context, buf2, sizeof(buf2), m->module_name));
        break;
    case JSResolveResultEnum::JS_RESOLVE_RES_AMBIGUOUS:
        context->ThrowSyntaxError("export '%s' in module '%s' is ambiguous",
                            JS_AtomGetStr(context, buf1, sizeof(buf1), export_name),
                            JS_AtomGetStr(context, buf2, sizeof(buf2), m->module_name));
        break;
    }
}


enum class ExportedNameEntryEnum {
    EXPORTED_NAME_AMBIGUOUS,
    EXPORTED_NAME_NORMAL,
    EXPORTED_NAME_DELAYED,
};

typedef struct ExportedNameEntry {
    JSAtom export_name;
    ExportedNameEntryEnum exportType;
    union {
        JSExportEntry *me; /* using when the list is built */
        JSVarRef *variableReference; /* ExportedNameEntryEnum::EXPORTED_NAME_NORMAL */
    } u;
} ExportedNameEntry;

typedef struct GetExportNamesState {
    JSModuleDef **modules;
    int modulesSize;
    int modulesCount;

    ExportedNameEntry *exportedNames;
    int exportedNamesSize;
    int exportedNamesCount;
} GetExportNamesState;

static int findExportedName(GetExportNamesState *s, JSAtom name)
{
    int i;
    for(i = 0; i < s->exportedNamesCount; i++) {
        if (s->exportedNames[i].export_name == name)
            return i;
    }
    return -1;
}

static __exception int getExportedNames(JSContext *context,
                                          GetExportNamesState *s,
                                          JSModuleDef *m, BOOL fromStar)
{
    ExportedNameEntry *en;
    int i, j;

    /* check circular reference */
    for(i = 0; i < s->modulesCount; i++) {
        if (s->modules[i] == m)
            return 0;
    }
    if (jsExpandArray(context, &s->modules,
                        &s->modulesSize, s->modulesCount + 1))
        return -1;
    s->modules[s->modulesCount++] = m;

    for(i = 0; i < m->exportEntriesCount; i++) {
        JSExportEntry *me = &m->exportEntries[i];
        if (fromStar && me->export_name == JS_ATOM_default)
            continue;
        j = findExportedName(s, me->export_name);
        if (j < 0) {
            if (jsExpandArray(context, &s->exportedNames,
                                &s->exportedNamesSize,
                                s->exportedNamesCount + 1))
                return -1;
            en = &s->exportedNames[s->exportedNamesCount++];
            en->export_name = me->export_name;
            /* avoid a second lookup for simple module exports */
            if (fromStar || me->exportType != JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL)
                en->u.me = NULL;
            else
                en->u.me = me;
        } else {
            en = &s->exportedNames[j];
            en->u.me = NULL;
        }
    }
    for(i = 0; i < m->starExportEntriesCount; i++) {
        JSStarExportEntry *se = &m->starExportEntries[i];
        JSModuleDef *m1;
        m1 = m->reqModuleEntries[se->reqModuleIndex].module;
        if (getExportedNames(context, s, m1, TRUE))
            return -1;
    }
    return 0;
}

/* Unfortunately, the spec gives a different behavior from GetOwnProperty ! */
static int jsModuleNanosecondsHas(JSContext *context, JSValueConst object, JSAtom atom)
{
    return (findOwnProperty1(JS_VALUE_GET_OBJ(object), atom) != NULL);
}

JS_FWD_STATIC_CONST JSClassExoticMethods jsModuleNanosecondsExoticMethods = {
    .hasProperty = jsModuleNanosecondsHas,
};

static int exportedNamesCompare(const void *p1, const void *p2, void *opaque)
{
    JSContext *context = (JSContext *)opaque;
    const ExportedNameEntry *me1 = (const ExportedNameEntry *)p1;
    const ExportedNameEntry *me2 = (const ExportedNameEntry *)p2;
    JSValue str1, str2;
    int returnValue;

    /* XXX: should avoid allocation memory in atom comparison */
    str1 = context->AtomToString(me1->export_name);
    str2 = context->AtomToString(me2->export_name);
    if (JS_IsException(str1) || JS_IsException(str2)) {
        /* XXX: raise an error ? */
        returnValue = 0;
    } else {
        returnValue = jsStringCompare(context, JS_VALUE_GET_STRING(str1),
                                JS_VALUE_GET_STRING(str2));
    }
    context->FreeValue(str1);
    context->FreeValue(str2);
    return returnValue;
}

static JSValue jsModuleNanosecondsAutoinit(JSContext *context, JSObject *p, JSAtom atom,
                                     void *opaque)
{
    JSModuleDef *m = (JSModuleDef *)opaque;
    JSResolveResultEnum result;
    JSExportEntry *resultMe;
    JSModuleDef *resultM;
    JSVarRef *variableReference;

    result = jsResolveExport(context, &resultM, &resultMe, m, atom);
    if (result != JSResolveResultEnum::JS_RESOLVE_RES_FOUND) {
        /* fail safe: normally no error should happen here except for memory */
        jsResolveExportThrowError(context, result, m, atom);
        return JS_EXCEPTION;
    }
    if (resultMe->local_name == JS_ATOM__star_) {
        return context->GetModuleNamespace(resultM->reqModuleEntries[resultMe->u.reqModuleIndex].module);
    } else {
        if (resultMe->u.local.variableReference) {
            variableReference = resultMe->u.local.variableReference;
        } else {
            JSObject *p1 = JS_VALUE_GET_OBJ(resultM->functionObject);
            variableReference = p1->u.func.variableReferences[resultMe->u.local.variableIndex];
        }
        /* WARNING: a varref is returned as a string ! */
        return JS_MKPTR(JS_TAG_STRING, variableReference);
    }
}

static JSValue jsBuildModuleNanoseconds(JSContext *context, JSModuleDef *m)
{
    JSValue object;
    JSObject *p;
    GetExportNamesState sS, *s = &sS;
    int i, returnValue;
    JSProperty *propertySlot;

    object = context->NewObjectClass(JS_CLASS_MODULE_NS);
    if (JS_IsException(object))
        return object;
    p = JS_VALUE_GET_OBJ(object);

    memset(s, 0, sizeof(*s));
    returnValue = getExportedNames(context, s, m, FALSE);
    context->Free(s->modules);
    if (returnValue)
        goto fail;

    /* Resolve the exported names. The ambiguous exports are removed */
    for(i = 0; i < s->exportedNamesCount; i++) {
        ExportedNameEntry *en = &s->exportedNames[i];
        JSResolveResultEnum result;
        JSExportEntry *resultMe;
        JSModuleDef *resultM;

        if (en->u.me) {
            resultMe = en->u.me; /* fast case: no resolution needed */
            resultM = m;
            result = JSResolveResultEnum::JS_RESOLVE_RES_FOUND;
        } else {
            result = jsResolveExport(context, &resultM, &resultMe, m,
                                    en->export_name);
        }
        if (result != JSResolveResultEnum::JS_RESOLVE_RES_FOUND) {
            if (result != JSResolveResultEnum::JS_RESOLVE_RES_AMBIGUOUS) {
                jsResolveExportThrowError(context, result, m, en->export_name);
                goto fail;
            }
            en->exportType = ExportedNameEntryEnum::EXPORTED_NAME_AMBIGUOUS;
        } else {
            if (resultMe->local_name == JS_ATOM__star_) {
                en->exportType = ExportedNameEntryEnum::EXPORTED_NAME_DELAYED;
            } else {
                if (resultMe->u.local.variableReference) {
                    en->u.variableReference = resultMe->u.local.variableReference;
                } else {
                    JSObject *p1 = JS_VALUE_GET_OBJ(resultM->functionObject);
                    en->u.variableReference = p1->u.func.variableReferences[resultMe->u.local.variableIndex];
                }
                if (en->u.variableReference == NULL)
                    en->exportType = ExportedNameEntryEnum::EXPORTED_NAME_DELAYED;
                else
                    en->exportType = ExportedNameEntryEnum::EXPORTED_NAME_NORMAL;
            }
        }
    }

    /* sort the exported names */
    rqsort(s->exportedNames, s->exportedNamesCount,
           sizeof(s->exportedNames[0]), exportedNamesCompare, context);

    for(i = 0; i < s->exportedNamesCount; i++) {
        ExportedNameEntry *en = &s->exportedNames[i];
        switch(en->exportType) {
        case ExportedNameEntryEnum::EXPORTED_NAME_NORMAL:
            {
                JSVarRef *variableReference = en->u.variableReference;
                propertySlot = addProperty(context, p, en->export_name,
                                  JS_PROP_ENUMERABLE | JS_PROP_WRITABLE |
                                  JS_PROP_VARREF);
                if (!propertySlot)
                    goto fail;
                jsRegisterCode(variableReference)->ref_count++;
                propertySlot->u.variableReference = variableReference;
            }
            break;
        case ExportedNameEntryEnum::EXPORTED_NAME_DELAYED:
            /* the exported namespace or reference may depend on
               circular references, so we resolve it lazily */
            if (JS_DefineAutoInitProperty(context, object,
                                          en->export_name,
                                          JSAutoInitIDEnum::JS_AUTOINIT_ID_MODULE_NS,
                                          m, JS_PROP_ENUMERABLE | JS_PROP_WRITABLE) < 0)
                goto fail;
            break;
        default:
            break;
        }
    }

    context->Free(s->exportedNames);

    context->DefinePropertyValue(object, JS_ATOM_Symbol_toStringTag,
                           context->AtomToString(JS_ATOM_Module),
                           0);

    p->extensible = FALSE;
    return object;
 fail:
    context->Free(s->exportedNames);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

JSValue JSContext::GetModuleNamespace(JSModuleDef *m)
{
    JSContext *context = this;
    if (JS_IsUndefined(m->moduleNanoseconds)) {
        JSValue value;
        value = jsBuildModuleNanoseconds(context, m);
        if (JS_IsException(value))
            return JS_EXCEPTION;
        m->moduleNanoseconds = value;
    }
    return context->DupValue(m->moduleNanoseconds);
}

/* Load all the required modules for module 'm' */
static int jsResolveModule(JSContext *context, JSModuleDef *m)
{
    int i;
    JSModuleDef *m1;

    if (m->resolved)
        return 0;
#ifdef DUMP_MODULE_RESOLVE
    {
        char buf1[ATOM_GET_STR_BUF_SIZE];
        printf("resolving module '%s':\n", JS_AtomGetStr(context, buf1, sizeof(buf1), m->module_name));
    }
#endif
    m->resolved = TRUE;
    /* resolve each requested module */
    for(i = 0; i < m->reqModuleEntriesCount; i++) {
        JSReqModuleEntry *rme = &m->reqModuleEntries[i];
        m1 = jsHostResolveImportedModuleAtom(context, m->module_name,
                                                  rme->module_name,
                                                  rme->attributes);
        if (!m1)
            return -1;
        rme->module = m1;
        /* already done in js_host_resolve_imported_module() except if
           the module was loaded with JS_EvalBinary() */
        if (jsResolveModule(context, m1) < 0)
            return -1;
    }
    return 0;
}

/* Create the <eval> function associated with the module */
static int jsCreateModuleBytecodeFunction(JSContext *context, JSModuleDef *m)
{
    JSFunctionBytecode *b;
    JSValue functionObject, bfunc;

    bfunc = m->functionObject;
    functionObject = context->NewObjectProtoClass(context->functionPrototype,
                                      JS_CLASS_BYTECODE_FUNCTION);

    if (JS_IsException(functionObject))
        return -1;
    m->functionObject = functionObject;
    b = (JSFunctionBytecode *)bfunc.asPointer();
    functionObject = jsClosure2(context, functionObject, b, NULL, NULL, TRUE, m);
    if (JS_IsException(functionObject)) {
        m->functionObject = JS_UNDEFINED; /* XXX: keep it ? */
        context->FreeValue(functionObject);
        return -1;
    }
    return 0;
}

/* must be done before js_link_module() because of cyclic references */
static int jsCreateModuleFunction(JSContext *context, JSModuleDef *m)
{
    BOOL isCModule;
    int i;
    JSVarRef *variableReference;

    if (m->functionCreated)
        return 0;

    isCModule = (m->initializeFunction != NULL);

    if (isCModule) {
        /* initialize the exported variables */
        for(i = 0; i < m->exportEntriesCount; i++) {
            JSExportEntry *me = &m->exportEntries[i];
            if (me->exportType == JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL) {
                variableReference = jsCreateVariableReference(context, FALSE);
                if (!variableReference)
                    return -1;
                me->u.local.variableReference = variableReference;
            }
        }
    } else {
        if (jsCreateModuleBytecodeFunction(context, m))
            return -1;
    }
    m->functionCreated = TRUE;

    /* do it on the dependencies */

    for(i = 0; i < m->reqModuleEntriesCount; i++) {
        JSReqModuleEntry *rme = &m->reqModuleEntries[i];
        if (jsCreateModuleFunction(context, rme->module) < 0)
            return -1;
    }

    return 0;
}


/* Prepare a module to be executed by resolving all the imported
   variables. */
static int jsInnerModuleLinking(JSContext *context, JSModuleDef *m,
                                   JSModuleDef **pstackTop, int index)
{
    int i;
    JSImportEntry *mi;
    JSModuleDef *m1;
    JSVarRef **variableReferences, *variableReference;
    JSObject *p;
    BOOL isCModule;
    JSValue ret_val;

    if (context->runtime->CheckStackOverflow(0)) {
        context->ThrowStackOverflow();
        return -1;
    }

#ifdef DUMP_MODULE_RESOLVE
    {
        char buf1[ATOM_GET_STR_BUF_SIZE];
        printf("js_inner_module_linking '%s':\n", JS_AtomGetStr(context, buf1, sizeof(buf1), m->module_name));
    }
#endif

    if (m->status == JSModuleStatus::JS_MODULE_STATUS_LINKING ||
        m->status == JSModuleStatus::JS_MODULE_STATUS_LINKED ||
        m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING_ASYNC ||
        m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED)
        return index;

    assert(m->status == JSModuleStatus::JS_MODULE_STATUS_UNLINKED);
    m->status = JSModuleStatus::JS_MODULE_STATUS_LINKING;
    m->dfsIndex = index;
    m->dfsAncestorIndex = index;
    index++;
    /* push 'm' on stack */
    m->stackPrevious = *pstackTop;
    *pstackTop = m;

    for(i = 0; i < m->reqModuleEntriesCount; i++) {
        JSReqModuleEntry *rme = &m->reqModuleEntries[i];
        m1 = rme->module;
        index = jsInnerModuleLinking(context, m1, pstackTop, index);
        if (index < 0)
            goto fail;
        assert(m1->status == JSModuleStatus::JS_MODULE_STATUS_LINKING ||
               m1->status == JSModuleStatus::JS_MODULE_STATUS_LINKED ||
               m1->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING_ASYNC ||
               m1->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED);
        if (m1->status == JSModuleStatus::JS_MODULE_STATUS_LINKING) {
            m->dfsAncestorIndex = minimumInt(m->dfsAncestorIndex,
                                            m1->dfsAncestorIndex);
        }
    }

#ifdef DUMP_MODULE_RESOLVE
    {
        char buf1[ATOM_GET_STR_BUF_SIZE];
        printf("instantiating module '%s':\n", JS_AtomGetStr(context, buf1, sizeof(buf1), m->module_name));
    }
#endif
    /* check the indirect exports */
    for(i = 0; i < m->exportEntriesCount; i++) {
        JSExportEntry *me = &m->exportEntries[i];
        if (me->exportType == JSExportTypeEnum::JS_EXPORT_TYPE_INDIRECT &&
            me->local_name != JS_ATOM__star_) {
            JSResolveResultEnum returnValue;
            JSExportEntry *resultMe;
            JSModuleDef *resultM, *m1;
            m1 = m->reqModuleEntries[me->u.reqModuleIndex].module;
            returnValue = jsResolveExport(context, &resultM, &resultMe, m1, me->local_name);
            if (returnValue != JSResolveResultEnum::JS_RESOLVE_RES_FOUND) {
                jsResolveExportThrowError(context, returnValue, m, me->export_name);
                goto fail;
            }
        }
    }

#ifdef DUMP_MODULE_RESOLVE
    {
        printf("exported bindings:\n");
        for(i = 0; i < m->exportEntriesCount; i++) {
            JSExportEntry *me = &m->exportEntries[i];
            printf(" name="); printAtom(context, me->export_name);
            printf(" local="); printAtom(context, me->local_name);
            printf(" type=%d idx=%d\n", me->exportType, me->u.local.variableIndex);
        }
    }
#endif

    isCModule = (m->initializeFunction != NULL);

    if (!isCModule) {
        p = JS_VALUE_GET_OBJ(m->functionObject);
        variableReferences = p->u.func.variableReferences;

        for(i = 0; i < m->importEntriesCount; i++) {
            mi = &m->importEntries[i];
#ifdef DUMP_MODULE_RESOLVE
            printf("import var_idx=%d name=", mi->variableIndex);
            printAtom(context, mi->importName);
            printf(": ");
#endif
            m1 = m->reqModuleEntries[mi->reqModuleIndex].module;
            if (mi->isStar) {
                JSValue value;
                /* name space import */
                value = context->GetModuleNamespace(m1);
                if (JS_IsException(value))
                    goto fail;
                set_value(context, &variableReferences[mi->variableIndex]->value, value);
#ifdef DUMP_MODULE_RESOLVE
                printf("namespace\n");
#endif
            } else {
                JSResolveResultEnum returnValue;
                JSExportEntry *resultMe;
                JSModuleDef *resultM;
                JSObject *p1;

                returnValue = jsResolveExport(context, &resultM,
                                        &resultMe, m1, mi->importName);
                if (returnValue != JSResolveResultEnum::JS_RESOLVE_RES_FOUND) {
                    jsResolveExportThrowError(context, returnValue, m1, mi->importName);
                    goto fail;
                }
                if (resultMe->local_name == JS_ATOM__star_) {
                    JSValue value;
                    JSModuleDef *m2;
                    /* name space import from */
                    m2 = resultM->reqModuleEntries[resultMe->u.reqModuleIndex].module;
                    value = context->GetModuleNamespace(m2);
                    if (JS_IsException(value))
                        goto fail;
                    variableReference = jsCreateVariableReference(context, TRUE);
                    if (!variableReference) {
                        context->FreeValue(value);
                        goto fail;
                    }
                    set_value(context, &variableReference->value, value);
                    variableReferences[mi->variableIndex] = variableReference;
#ifdef DUMP_MODULE_RESOLVE
                    printf("namespace from\n");
#endif
                } else {
                    variableReference = resultMe->u.local.variableReference;
                    if (!variableReference) {
                        p1 = JS_VALUE_GET_OBJ(resultM->functionObject);
                        variableReference = p1->u.func.variableReferences[resultMe->u.local.variableIndex];
                    }
                    jsRegisterCode(variableReference)->ref_count++;
                    variableReferences[mi->variableIndex] = variableReference;
#ifdef DUMP_MODULE_RESOLVE
                    printf("local export (var_ref=%p)\n", variableReference);
#endif
                }
            }
        }

        /* keep the exported variables in the module export entries (they
           are used when the eval function is deleted and cannot be
           initialized before in case imports are exported) */
        for(i = 0; i < m->exportEntriesCount; i++) {
            JSExportEntry *me = &m->exportEntries[i];
            if (me->exportType == JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL) {
                variableReference = variableReferences[me->u.local.variableIndex];
                jsRegisterCode(variableReference)->ref_count++;
                me->u.local.variableReference = variableReference;
            }
        }

        /* initialize the global variables */
        ret_val = jsModuleInitializeCall(context, m->functionObject);
        if (JS_IsException(ret_val))
            goto fail;
        context->FreeValue(ret_val);
    }

    assert(m->dfsAncestorIndex <= m->dfsIndex);
    if (m->dfsIndex == m->dfsAncestorIndex) {
        for(;;) {
            /* pop m1 from stack */
            m1 = *pstackTop;
            *pstackTop = m1->stackPrevious;
            m1->status = JSModuleStatus::JS_MODULE_STATUS_LINKED;
            if (m1 == m)
                break;
        }
    }

#ifdef DUMP_MODULE_RESOLVE
    printf("js_inner_module_linking done\n");
#endif
    return index;
 fail:
    return -1;
}

/* Prepare a module to be executed by resolving all the imported
   variables. */
static int jsLinkModule(JSContext *context, JSModuleDef *m)
{
    JSModuleDef *stack_top, *m1;

#ifdef DUMP_MODULE_RESOLVE
    {
        char buf1[ATOM_GET_STR_BUF_SIZE];
        printf("js_link_module '%s':\n", JS_AtomGetStr(context, buf1, sizeof(buf1), m->module_name));
    }
#endif
    assert(m->status == JSModuleStatus::JS_MODULE_STATUS_UNLINKED ||
           m->status == JSModuleStatus::JS_MODULE_STATUS_LINKED ||
           m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING_ASYNC ||
           m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED);
    stack_top = NULL;
    if (jsInnerModuleLinking(context, m, &stack_top, 0) < 0) {
        while (stack_top != NULL) {
            m1 = stack_top;
            assert(m1->status == JSModuleStatus::JS_MODULE_STATUS_LINKING);
            m1->status = JSModuleStatus::JS_MODULE_STATUS_UNLINKED;
            stack_top = m1->stackPrevious;
        }
        return -1;
    }
    assert(stack_top == NULL);
    assert(m->status == JSModuleStatus::JS_MODULE_STATUS_LINKED ||
           m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING_ASYNC ||
           m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED);
    return 0;
}

/* return JS_ATOM_NULL if the name cannot be found. Only works with
   not striped bytecode functions. */
JSAtom JSContext::GetScriptOrModuleName(int nStackLevels)
{
    JSContext *context = this;
    JSStackFrame *frame;
    JSFunctionBytecode *b;
    JSObject *p;
    /* XXX: currently we just use the filename of the englobing
       function from the debug info. May need to add a ScriptOrModule
       info in JSFunctionBytecode. */
    frame = context->runtime->currentStackFrame;
    if (!frame)
        return JS_ATOM_NULL;
    while (nStackLevels-- > 0) {
        frame = frame->previousFrame;
        if (!frame)
            return JS_ATOM_NULL;
    }
    for(;;) {
        if (frame->currentFunction.tag() != JS_TAG_OBJECT)
            return JS_ATOM_NULL;
        p = JS_VALUE_GET_OBJ(frame->currentFunction);
        if (!jsClassHasBytecode(p->class_id))
            return JS_ATOM_NULL;
        b = p->u.func.functionBytecode;
        if (!b->isDirectOrIndirectEval) {
            if (!b->hasDebug)
                return JS_ATOM_NULL;
            return context->DupAtom(b->debug.filename);
        } else {
            frame = frame->previousFrame;
            if (!frame)
                return JS_ATOM_NULL;
        }
    }
}

JSAtom JSContext::GetModuleName(JSModuleDef *m)
{
    JSContext *context = this;
    return context->DupAtom(m->module_name);
}

JSValue JSContext::GetImportMeta(JSModuleDef *m)
{
    JSContext *context = this;
    JSValue object;
    /* allocate meta_obj only if requested to save memory */
    object = m->metaObject;
    if (JS_IsUndefined(object)) {
        object = context->NewObjectProto(JS_NULL);
        if (JS_IsException(object))
            return JS_EXCEPTION;
        m->metaObject = object;
    }
    return context->DupValue(object);
}

static JSValue jsImportMeta(JSContext *context)
{
    JSAtom filename;
    JSModuleDef *m;

    filename = context->GetScriptOrModuleName(0);
    if (filename == JS_ATOM_NULL)
        goto fail;

    /* XXX: inefficient, need to add a module or script pointer in
       JSFunctionBytecode */
    m = jsFindLoadedModuleByName(context, filename);
    context->FreeAtom(filename);
    if (!m) {
    fail:
        context->ThrowTypeError("import.meta not supported in this context");
        return JS_EXCEPTION;
    }
    return context->GetImportMeta(m);
}

static JSValue JS_NewModuleValue(JSContext *context, JSModuleDef *m)
{
    return context->DupValue(JS_MKPTR(JS_TAG_MODULE, m));
}

static JSValue jsLoadModuleRejected(JSContext *context, JSValueConst thisValue,
                                       int argumentCount, JSValueConst *argumentValues, int magic, JSValue *functionData)
{
    JSValueConst *resolvingFunctions = (JSValueConst *)functionData;
    JSValueConst error;
    JSValue returnValue;

    /* XXX: check if the test is necessary */
    if (argumentCount >= 1)
        error = argumentValues[0];
    else
        error = JS_UNDEFINED;
    returnValue = context->Call(resolvingFunctions[1], JS_UNDEFINED,
                  1, &error);
    context->FreeValue(returnValue);
    return JS_UNDEFINED;
}

static JSValue jsLoadModuleFulfilled(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues, int magic, JSValue *functionData)
{
    JSValueConst *resolvingFunctions = (JSValueConst *)functionData;
    JSModuleDef *m = (JSModuleDef *)functionData[2].asPointer();
    JSValue returnValue, ns;

    /* return the module namespace */
    ns = context->GetModuleNamespace(m);
    if (JS_IsException(ns)) {
        JSValue error = context->GetException();
        jsLoadModuleRejected(context, JS_UNDEFINED, 1, (JSValueConst *)&error, 0, functionData);
        return JS_UNDEFINED;
    }
    returnValue = context->Call(resolvingFunctions[0], JS_UNDEFINED,
                   1, (JSValueConst *)&ns);
    context->FreeValue(returnValue);
    context->FreeValue(ns);
    return JS_UNDEFINED;
}

static void JS_LoadModuleInternal(JSContext *context, const char *basename,
                                  const char *filename,
                                  JSValueConst *resolvingFunctions,
                                  JSValueConst attributes)
{
    JSValue evaluatePromise;
    JSModuleDef *m;
    JSValue returnValue, error, functionObject, evaluateResolvingFunctions[2];
    JSValueConst functionData[3];

    m = jsHostResolveImportedModule(context, basename, filename, attributes);
    if (!m)
        goto fail;

    if (jsResolveModule(context, m) < 0) {
        jsFreeModules(context, JSFreeModuleEnum::JS_FREE_MODULE_NOT_RESOLVED);
        goto fail;
    }

    /* Evaluate the module code */
    functionObject = JS_NewModuleValue(context, m);
    evaluatePromise = context->EvalFunction(functionObject);
    if (JS_IsException(evaluatePromise)) {
    fail:
        error = context->GetException();
        returnValue = context->Call(resolvingFunctions[1], JS_UNDEFINED,
                      1, (JSValueConst *)&error);
        context->FreeValue(returnValue); /* XXX: what to do if exception ? */
        context->FreeValue(error);
        return;
    }

    functionObject = JS_NewModuleValue(context, m);
    functionData[0] = resolvingFunctions[0];
    functionData[1] = resolvingFunctions[1];
    functionData[2] = functionObject;
    evaluateResolvingFunctions[0] = context->NewCFunctionData(jsLoadModuleFulfilled, 0, 0, 3, functionData);
    evaluateResolvingFunctions[1] = context->NewCFunctionData(jsLoadModuleRejected, 0, 0, 3, functionData);
    context->FreeValue(functionObject);
    returnValue = jsPromiseThen(context, evaluatePromise, 2, (JSValueConst *)evaluateResolvingFunctions);
    context->FreeValue(returnValue);
    context->FreeValue(evaluateResolvingFunctions[0]);
    context->FreeValue(evaluateResolvingFunctions[1]);
    context->FreeValue(evaluatePromise);
}

/* Return a promise or an exception in case of memory error. Used by
   os.Worker() */
JSValue JSContext::LoadModule(const char *basename, const char *filename)
{
    JSContext *context = this;
    JSValue promise, resolvingFunctions[2];

    promise = context->NewPromiseCapability(resolvingFunctions);
    if (JS_IsException(promise))
        return JS_EXCEPTION;
    JS_LoadModuleInternal(context, basename, filename,
                          (JSValueConst *)resolvingFunctions, JS_UNDEFINED);
    context->FreeValue(resolvingFunctions[0]);
    context->FreeValue(resolvingFunctions[1]);
    return promise;
}

static JSValue jsDynamicImportJob(JSContext *context,
                                     int argumentCount, JSValueConst *argumentValues)
{
    JSValueConst *resolvingFunctions = argumentValues;
    JSValueConst basenameValue = argumentValues[2];
    JSValueConst specifier = argumentValues[3];
    JSValueConst attributes = argumentValues[4];
    const char *basename = NULL, *filename;
    JSValue returnValue, error;

    if (!JS_IsString(basenameValue)) {
        context->ThrowTypeError("no function filename for import()");
        goto exception;
    }
    basename = context->ToCString(basenameValue);
    if (!basename)
        goto exception;

    filename = context->ToCString(specifier);
    if (!filename)
        goto exception;

    JS_LoadModuleInternal(context, basename, filename,
                          resolvingFunctions, attributes);
    context->FreeCString(filename);
    context->FreeCString(basename);
    return JS_UNDEFINED;
 exception:
    error = context->GetException();
    returnValue = context->Call(resolvingFunctions[1], JS_UNDEFINED,
                   1, (JSValueConst *)&error);
    context->FreeValue(returnValue); /* XXX: what to do if exception ? */
    context->FreeValue(error);
    context->FreeCString(basename);
    return JS_UNDEFINED;
}

static JSValue jsDynamicImport(JSContext *context, JSValueConst specifier, JSValueConst options)
{
    JSAtom basename;
    JSValue promise, resolvingFunctions[2], basenameValue, error, returnValue;
    JSValue specifierString = JS_UNDEFINED, attributes = JS_UNDEFINED, attributesObject = JS_UNDEFINED;
    JSValueConst arguments[5];

    basename = context->GetScriptOrModuleName(0);
    if (basename == JS_ATOM_NULL)
        basenameValue = JS_NULL;
    else
        basenameValue = context->AtomToValue(basename);
    context->FreeAtom(basename);
    if (JS_IsException(basenameValue))
        return basenameValue;

    promise = context->NewPromiseCapability(resolvingFunctions);
    if (JS_IsException(promise)) {
        context->FreeValue(basenameValue);
        return promise;
    }

    /* the string conversion must occur here */
    specifierString = context->ToString(specifier);
    if (JS_IsException(specifierString))
        goto exception;
    
    if (!JS_IsUndefined(options)) {
        if (!JS_IsObject(options)) {
            context->ThrowTypeError("options must be an object");
            goto exception;
        }
        attributesObject = context->GetProperty(options, JS_ATOM_with);
        if (JS_IsException(attributesObject))
            goto exception;
        if (!JS_IsUndefined(attributesObject)) {
            JSPropertyEnum *atoms;
            uint32_t atomsLength, i;
            JSValue value;
            
            if (!JS_IsObject(attributesObject)) {
                context->ThrowTypeError("options.with must be an object");
                goto exception;
            }
            attributes = context->NewObjectProto(JS_NULL);
            if (JS_GetOwnPropertyNamesInternal(context, &atoms, &atomsLength, JS_VALUE_GET_OBJ(attributesObject),
                                               JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY)) {
                goto exception;
            }
            for(i = 0; i < atomsLength; i++) {
                value = context->GetProperty(attributesObject, atoms[i].atom);
                if (JS_IsException(value))
                    goto exception1;
                if (!JS_IsString(value)) {
                    context->FreeValue(value);
                    context->ThrowTypeError("module attribute values must be strings");
                    goto exception1;
                }
                if (context->DefinePropertyValue(attributes,  atoms[i].atom, value,
                                           JS_PROP_C_W_E) < 0) {
                exception1:
                    context->FreePropertyEnum(atoms, atomsLength);
                    goto exception;
                }
            }
            context->FreePropertyEnum(atoms, atomsLength);
            if (context->runtime->moduleCheckAttrs &&
                context->runtime->moduleCheckAttrs(context, context->runtime->moduleLoaderOpaque, attributes) < 0) {
                goto exception;
            }
            context->FreeValue(attributesObject);
        }
    }

    arguments[0] = resolvingFunctions[0];
    arguments[1] = resolvingFunctions[1];
    arguments[2] = basenameValue;
    arguments[3] = specifierString;
    arguments[4] = attributes;
    
    /* cannot run JS_LoadModuleInternal synchronously because it would
       cause an unexpected recursion in js_evaluate_module() */
    JS_EnqueueJob(context, jsDynamicImportJob, 5, arguments);
 done:
    context->FreeValue(basenameValue);
    context->FreeValue(resolvingFunctions[0]);
    context->FreeValue(resolvingFunctions[1]);
    context->FreeValue(specifierString);
    context->FreeValue(attributes);
    return promise;
 exception:
    context->FreeValue(attributesObject);
    error = context->GetException();
    returnValue = context->Call(resolvingFunctions[1], JS_UNDEFINED,
                   1, (JSValueConst *)&error);
    context->FreeValue(returnValue);
    context->FreeValue(error);
    goto done;
}

static void jsSetModuleEvaluated(JSContext *context, JSModuleDef *m)
{
    m->status = JSModuleStatus::JS_MODULE_STATUS_EVALUATED;
    if (!JS_IsUndefined(m->promise)) {
        JSValue value, ret_val;
        assert(m->cycleRoot == m);
        value = JS_UNDEFINED;
        ret_val = context->Call(m->resolvingFunctions[0], JS_UNDEFINED,
                          1, (JSValueConst *)&value);
        context->FreeValue(ret_val);
    }
}

typedef struct {
    JSModuleDef **tab;
    int count;
    int size;
} ExecModuleList;

/* XXX: slow. Could use a linked list instead of ExecModuleList */
static BOOL findInExecModuleList(ExecModuleList *execList, JSModuleDef *m)
{
    int i;
    for(i = 0; i < execList->count; i++) {
        if (execList->tab[i] == m)
            return TRUE;
    }
    return FALSE;
}

static int gatherAvailableAncestors(JSContext *context, JSModuleDef *module,
                                      ExecModuleList *execList)
{
    int i;

    if (context->runtime->CheckStackOverflow(0)) {
        context->ThrowStackOverflow();
        return -1;
    }
    for(i = 0; i < module->asyncParentModulesCount; i++) {
        JSModuleDef *m = module->asyncParentModules[i];
        if (!findInExecModuleList(execList, m) &&
            !m->cycleRoot->evalHasException) {
            assert(m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING_ASYNC);
            assert(!m->evalHasException);
            assert(m->asyncEvaluation);
            assert(m->pendingAsyncDependencies > 0);
            m->pendingAsyncDependencies--;
            if (m->pendingAsyncDependencies == 0) {
                if (jsExpandArray(context, &execList->tab, &execList->size, execList->count + 1)) {
                    return -1;
                }
                execList->tab[execList->count++] = m;
                if (!m->hasTla) {
                    if (gatherAvailableAncestors(context, m, execList))
                        return -1;
                }
            }
        }
    }
    return 0;
}

static int execModuleListCompare(const void *p1, const void *p2, void *opaque)
{
    JSModuleDef *m1 = *(JSModuleDef **)p1;
    JSModuleDef *m2 = *(JSModuleDef **)p2;
    return (m1->asyncEvaluationTimestamp > m2->asyncEvaluationTimestamp) -
        (m1->asyncEvaluationTimestamp < m2->asyncEvaluationTimestamp);
}

static int jsExecuteAsyncModule(JSContext *context, JSModuleDef *m);
static int jsExecuteSyncModule(JSContext *context, JSModuleDef *m,
                                  JSValue *pvalue);
#ifdef DUMP_MODULE_EXEC
static void jsDumpModule(JSContext *context, const char *str, JSModuleDef *m)
{
    char buf1[ATOM_GET_STR_BUF_SIZE];
    static const char *moduleStatusString[] = { "unlinked", "linking", "linked", "evaluating", "evaluating_async", "evaluated" };
    printf("%s: %s status=%s\n", str, JS_AtomGetStr(context, buf1, sizeof(buf1), m->module_name), moduleStatusString[m->status]);
}
#endif

static JSValue jsAsyncModuleExecutionRejected(JSContext *context, JSValueConst thisValue,
                                                  int argumentCount, JSValueConst *argumentValues, int magic, JSValue *functionData)
{
    JSModuleDef *module = (JSModuleDef *)functionData[0].asPointer();
    JSValueConst error = argumentValues[0];
    int i;

#ifdef DUMP_MODULE_EXEC
    jsDumpModule(context, __func__, module);
#endif
    if (context->runtime->CheckStackOverflow(0))
        return context->ThrowStackOverflow();

    if (module->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED) {
        assert(module->evalHasException);
        return JS_UNDEFINED;
    }

    assert(module->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING_ASYNC);
    assert(!module->evalHasException);
    assert(module->asyncEvaluation);

    module->evalHasException = TRUE;
    module->evalException = context->DupValue(error);
    module->status = JSModuleStatus::JS_MODULE_STATUS_EVALUATED;
    module->asyncEvaluation = FALSE;

    if (!JS_IsUndefined(module->promise)) {
        JSValue ret_val;
        assert(module->cycleRoot == module);
        ret_val = context->Call(module->resolvingFunctions[1], JS_UNDEFINED,
                          1, &error);
        context->FreeValue(ret_val);
    }

    for(i = 0; i < module->asyncParentModulesCount; i++) {
        JSModuleDef *m = module->asyncParentModules[i];
        JSValue m_obj = JS_NewModuleValue(context, m);
        jsAsyncModuleExecutionRejected(context, JS_UNDEFINED, 1, &error, 0,
                                           &m_obj);
        context->FreeValue(m_obj);
    }
    return JS_UNDEFINED;
}

static JSValue jsAsyncModuleExecutionFulfilled(JSContext *context, JSValueConst thisValue,
                                                   int argumentCount, JSValueConst *argumentValues, int magic, JSValue *functionData)
{
    JSModuleDef *module = (JSModuleDef *)functionData[0].asPointer();
    ExecModuleList execListS, *execList = &execListS;
    int i;

#ifdef DUMP_MODULE_EXEC
    jsDumpModule(context, __func__, module);
#endif
    if (module->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED) {
        assert(module->evalHasException);
        return JS_UNDEFINED;
    }
    assert(module->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING_ASYNC);
    assert(!module->evalHasException);
    assert(module->asyncEvaluation);
    module->asyncEvaluation = FALSE;
    jsSetModuleEvaluated(context, module);

    execList->tab = NULL;
    execList->count = 0;
    execList->size = 0;

    if (gatherAvailableAncestors(context, module, execList) < 0) {
        context->Free(execList->tab);
        return JS_EXCEPTION;
    }

    /* sort by increasing async_evaluation timestamp */
    rqsort(execList->tab, execList->count, sizeof(execList->tab[0]),
           execModuleListCompare, NULL);

    for(i = 0; i < execList->count; i++) {
        JSModuleDef *m = execList->tab[i];
#ifdef DUMP_MODULE_EXEC
        printf("  %d/%d", i, execList->count); jsDumpModule(context, "", m);
#endif
        if (m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED) {
            assert(m->evalHasException);
        } else if (m->hasTla) {
            jsExecuteAsyncModule(context, m);
        } else {
            JSValue error;
            if (jsExecuteSyncModule(context, m, &error) < 0) {
                JSValue m_obj = JS_NewModuleValue(context, m);
                jsAsyncModuleExecutionRejected(context, JS_UNDEFINED,
                                                   1, (JSValueConst *)&error, 0,
                                                   &m_obj);
                context->FreeValue(m_obj);
                context->FreeValue(error);
            } else {
                m->asyncEvaluation = FALSE;
                jsSetModuleEvaluated(context, m);
            }
        }
    }
    context->Free(execList->tab);
    return JS_UNDEFINED;
}

static int jsExecuteAsyncModule(JSContext *context, JSModuleDef *m)
{
    JSValue promise, m_obj;
    JSValue resolveFunctions[2], ret_val;
#ifdef DUMP_MODULE_EXEC
    jsDumpModule(context, __func__, m);
#endif
    promise = jsAsyncFunctionCall(context, m->functionObject, JS_UNDEFINED, 0, NULL, 0);
    if (JS_IsException(promise))
        return -1;
    m_obj = JS_NewModuleValue(context, m);
    resolveFunctions[0] = context->NewCFunctionData(jsAsyncModuleExecutionFulfilled, 0, 0, 1, (JSValueConst *)&m_obj);
    resolveFunctions[1] = context->NewCFunctionData(jsAsyncModuleExecutionRejected, 0, 0, 1, (JSValueConst *)&m_obj);
    ret_val = jsPromiseThen(context, promise, 2, (JSValueConst *)resolveFunctions);
    context->FreeValue(ret_val);
    context->FreeValue(m_obj);
    context->FreeValue(resolveFunctions[0]);
    context->FreeValue(resolveFunctions[1]);
    context->FreeValue(promise);
    return 0;
}

/* return < 0 in case of exception. *pvalue contains the exception. */
static int jsExecuteSyncModule(JSContext *context, JSModuleDef *m,
                                  JSValue *pvalue)
{
#ifdef DUMP_MODULE_EXEC
    jsDumpModule(context, __func__, m);
#endif
    if (m->initializeFunction) {
        /* C module init : no asynchronous execution */
        if (m->initializeFunction(context, m) < 0)
            goto fail;
    } else {
        JSValue promise;
        JSPromiseStateEnum state;

        promise = jsAsyncFunctionCall(context, m->functionObject, JS_UNDEFINED, 0, NULL, 0);
        if (JS_IsException(promise))
            goto fail;
        state = context->PromiseState(promise);
        if (state == JS_PROMISE_FULFILLED) {
            context->FreeValue(promise);
        } else if (state == JS_PROMISE_REJECTED) {
            *pvalue = context->PromiseResult(promise);
            context->FreeValue(promise);
            return -1;
        } else {
            context->FreeValue(promise);
            context->ThrowTypeError("promise is pending");
        fail:
            *pvalue = context->GetException();
            return -1;
        }
    }
    *pvalue = JS_UNDEFINED;
    return 0;
}

/* spec: InnerModuleEvaluation. Return (index, JS_UNDEFINED) or (-1,
   exception) */
static int jsInnerModuleEvaluation(JSContext *context, JSModuleDef *m,
                                      int index, JSModuleDef **pstackTop,
                                      JSValue *pvalue)
{
    JSModuleDef *m1;
    int i;

#ifdef DUMP_MODULE_EXEC
    jsDumpModule(context, __func__, m);
#endif

    if (context->runtime->CheckStackOverflow(0)) {
        context->ThrowStackOverflow();
        *pvalue = context->GetException();
        return -1;
    }

    if (m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING_ASYNC ||
        m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED) {
        if (m->evalHasException) {
            *pvalue = context->DupValue(m->evalException);
            return -1;
        } else {
            *pvalue = JS_UNDEFINED;
            return index;
        }
    }
    if (m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING) {
        *pvalue = JS_UNDEFINED;
        return index;
    }
    assert(m->status == JSModuleStatus::JS_MODULE_STATUS_LINKED);

    m->status = JSModuleStatus::JS_MODULE_STATUS_EVALUATING;
    m->dfsIndex = index;
    m->dfsAncestorIndex = index;
    m->pendingAsyncDependencies = 0;
    index++;
    /* push 'm' on stack */
    m->stackPrevious = *pstackTop;
    *pstackTop = m;

    for(i = 0; i < m->reqModuleEntriesCount; i++) {
        JSReqModuleEntry *rme = &m->reqModuleEntries[i];
        m1 = rme->module;
        index = jsInnerModuleEvaluation(context, m1, index, pstackTop, pvalue);
        if (index < 0)
            return -1;
        assert(m1->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING ||
               m1->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING_ASYNC ||
               m1->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED);
        if (m1->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING) {
            m->dfsAncestorIndex = minimumInt(m->dfsAncestorIndex,
                                            m1->dfsAncestorIndex);
        } else {
            m1 = m1->cycleRoot;
            assert(m1->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING_ASYNC ||
                   m1->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED);
            if (m1->evalHasException) {
                *pvalue = context->DupValue(m1->evalException);
                return -1;
            }
        }
        if (m1->asyncEvaluation) {
            m->pendingAsyncDependencies++;
            if (jsExpandArray(context, &m1->asyncParentModules, &m1->asyncParentModulesSize, m1->asyncParentModulesCount + 1)) {
                *pvalue = context->GetException();
                return -1;
            }
            m1->asyncParentModules[m1->asyncParentModulesCount++] = m;
        }
    }

    if (m->pendingAsyncDependencies > 0) {
        assert(!m->asyncEvaluation);
        m->asyncEvaluation = TRUE;
        m->asyncEvaluationTimestamp =
            context->runtime->moduleAsyncEvaluationNextTimestamp++;
    } else if (m->hasTla) {
        assert(!m->asyncEvaluation);
        m->asyncEvaluation = TRUE;
        m->asyncEvaluationTimestamp =
            context->runtime->moduleAsyncEvaluationNextTimestamp++;
        jsExecuteAsyncModule(context, m);
    } else {
        if (jsExecuteSyncModule(context, m, pvalue) < 0)
            return -1;
    }

    assert(m->dfsAncestorIndex <= m->dfsIndex);
    if (m->dfsIndex == m->dfsAncestorIndex) {
        for(;;) {
            /* pop m1 from stack */
            m1 = *pstackTop;
            *pstackTop = m1->stackPrevious;
            if (!m1->asyncEvaluation) {
                m1->status = JSModuleStatus::JS_MODULE_STATUS_EVALUATED;
            } else {
                m1->status = JSModuleStatus::JS_MODULE_STATUS_EVALUATING_ASYNC;
            }
            /* spec bug: cycle_root must be assigned before the test */
            m1->cycleRoot = m;
            if (m1 == m)
                break;
        }
    }
    *pvalue = JS_UNDEFINED;
    return index;
}

/* Run the <eval> function of the module and of all its requested
   modules. Return a promise or an exception. */
static JSValue jsEvaluateModule(JSContext *context, JSModuleDef *m)
{
    JSModuleDef *m1, *stack_top;
    JSValue ret_val, result;

#ifdef DUMP_MODULE_EXEC
    jsDumpModule(context, __func__, m);
#endif
    assert(m->status == JSModuleStatus::JS_MODULE_STATUS_LINKED ||
           m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING_ASYNC ||
           m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED);
    if (m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING_ASYNC ||
        m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED) {
        m = m->cycleRoot;
    }
    /* a promise may be created only on the cycle_root of a cycle */
    if (!JS_IsUndefined(m->promise))
        return context->DupValue(m->promise);
    m->promise = context->NewPromiseCapability(m->resolvingFunctions);
    if (JS_IsException(m->promise))
        return JS_EXCEPTION;

    stack_top = NULL;
    if (jsInnerModuleEvaluation(context, m, 0, &stack_top, &result) < 0) {
        while (stack_top != NULL) {
            m1 = stack_top;
            assert(m1->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING);
            m1->status = JSModuleStatus::JS_MODULE_STATUS_EVALUATED;
            m1->evalHasException = TRUE;
            m1->evalException = context->DupValue(result);
            m1->cycleRoot = m; /* spec bug: should be present */
            stack_top = m1->stackPrevious;
        }
        context->FreeValue(result);
        assert(m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED);
        assert(m->evalHasException);
        ret_val = context->Call(m->resolvingFunctions[1], JS_UNDEFINED,
                          1, (JSValueConst *)&m->evalException);
        context->FreeValue(ret_val);
    } else {
#ifdef DUMP_MODULE_EXEC
        jsDumpModule(context, "  done", m);
#endif
        assert(m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATING_ASYNC ||
               m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED);
        assert(!m->evalHasException);
        if (!m->asyncEvaluation) {
            JSValue value;
            assert(m->status == JSModuleStatus::JS_MODULE_STATUS_EVALUATED);
            value = JS_UNDEFINED;
            ret_val = context->Call(m->resolvingFunctions[0], JS_UNDEFINED,
                              1, (JSValueConst *)&value);
            context->FreeValue(ret_val);
        }
        assert(stack_top == NULL);
    }
    return context->DupValue(m->promise);
}

static __exception JSValue jsParseWithClause(JSParseState *s)
{
    JSContext *context = s->context;
    JSAtom key;
    int returnValue;
    const uint8_t *keyTokenPointer;
    JSValue attributes = JS_UNDEFINED;
    
    if (nextToken(s))
        goto fail;
    if (jsParseExpect(s, '{'))
        goto fail;
    while (s->token.value != '}') {
        keyTokenPointer = s->token.pointer;
        if (s->token.value == TOK_STRING) {
            key = context->ValueToAtom(s->token.u.str.str);
            if (key == JS_ATOM_NULL)
                goto fail;
        } else {
            if (!tokenIsIdentifier(s->token.value)) {
                jsParseError(s, "identifier expected");
                goto fail;
            }
            key = context->DupAtom(s->token.u.identifier.atom);
        }
        if (nextToken(s))
            goto fail;
        if (jsParseExpect(s, ':')) {
            context->FreeAtom(key);
            goto fail;
        }
        if (s->token.value != TOK_STRING) {
            jsParseErrorPosition(s, keyTokenPointer, "string expected");
            goto fail;
        }
        if (JS_IsUndefined(attributes)) {
            attributes = context->NewObjectProto(JS_NULL);
            if (JS_IsException(attributes)) {
                context->FreeAtom(key);
                goto fail;
            }
        }
        returnValue = context->HasProperty(attributes, key);
        if (returnValue != 0) {
            context->FreeAtom(key);
            if (returnValue < 0) {
                goto fail;
            } else {
                jsParseError(s, "duplicate with key");
                goto fail;
            }
        }
        returnValue = JS_DefinePropertyValueC(context, attributes, key,
                                      s->token.u.str.str, JS_PROP_C_W_E);
        context->FreeAtom(key);
        if (returnValue < 0)
            goto fail;
        if (nextToken(s))
            goto fail;
        if (s->token.value != ',')
            break;
        if (nextToken(s))
            goto fail;
    }
    if (!JS_IsUndefined(attributes) &&
        context->runtime->moduleCheckAttrs &&
        context->runtime->moduleCheckAttrs(context, context->runtime->moduleLoaderOpaque, attributes) < 0) {
        goto fail;
    }
    if (jsParseExpect(s, '}'))
        goto fail;
    return attributes;
 fail:
    context->FreeValue(attributes);
    return JS_EXCEPTION;
}

/* return the module index in m->req_module_entries[] or < 0 if error */
static __exception int jsParseFromClause(JSParseState *s, JSModuleDef *m)
{
    JSAtom module_name;
    int index;
    JSValue attributes;
    
    if (!tokenIsPseudoKeyword(s, JS_ATOM_from)) {
        jsParseError(s, "from clause expected");
        return -1;
    }
    if (nextToken(s))
        return -1;
    if (s->token.value != TOK_STRING) {
        jsParseError(s, "string expected");
        return -1;
    }
    module_name = s->context->ValueToAtom(s->token.u.str.str);
    if (module_name == JS_ATOM_NULL)
        return -1;
    if (nextToken(s)) {
        s->context->FreeAtom(module_name);
        return -1;
    }
    attributes = JS_UNDEFINED;
    if (s->token.value == TOK_WITH) {
        attributes = jsParseWithClause(s);
        if (JS_IsException(attributes)) {
            s->context->FreeAtom(module_name);
            return -1;
        }
    }
    index = addReqModuleEntry(s->context, m, module_name, attributes);
    s->context->FreeAtom(module_name);
    s->context->FreeValue(attributes);
    if (index < 0)
        return -1;
    return index;
}
