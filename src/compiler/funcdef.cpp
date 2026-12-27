/*
 * QuickJS Javascript Engine
 *
 * function definitions
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

static JSFunctionDef *jsNewFunctionDefinition(JSContext *context,
                                          JSFunctionDef *parent,
                                          BOOL isEval,
                                          BOOL isFunctionExpression,
                                          const char *filename,
                                          const uint8_t *sourcePointer,
                                          GetLineColCache *getLineColCache)
{
    JSFunctionDef *functionDefinition;

    functionDefinition = (JSFunctionDef *)context->Mallocz(sizeof(*functionDefinition));
    if (!functionDefinition)
        return NULL;

    functionDefinition->context = context;
    initializeListHead(&functionDefinition->childList);

    /* insert in parent list */
    functionDefinition->parent = parent;
    functionDefinition->parentConstantPoolIndex = -1;
    if (parent) {
        listAddTail(&functionDefinition->link, &parent->childList);
        functionDefinition->jsMode = parent->jsMode;
        functionDefinition->parentScopeLevel = parent->scopeLevel;
    }
    functionDefinition->stripDebug = ((context->runtime->stripFlags & JS_STRIP_DEBUG) != 0);
    functionDefinition->stripSource = ((context->runtime->stripFlags & (JS_STRIP_DEBUG | JS_STRIP_SOURCE)) != 0);

    functionDefinition->isEval = isEval;
    functionDefinition->isFunctionExpression = isFunctionExpression;
    jsDynamicBufferBytecodeInitialize(context, &functionDefinition->byte_code);
    functionDefinition->lastOperation = -1;
    functionDefinition->scratchNatoms = 0;
    functionDefinition->func_name = JS_ATOM_NULL;
    functionDefinition->variableObjectIndex = -1;
    functionDefinition->argumentVariableObjectIndex = -1;
    functionDefinition->argumentsVariableIndex = -1;
    functionDefinition->argumentsArgumentIndex = -1;
    functionDefinition->functionVariableIndex = -1;
    functionDefinition->evalReturnValueIndex = -1;
    functionDefinition->thisVariableIndex = -1;
    functionDefinition->newTargetVariableIndex = -1;
    functionDefinition->thisActiveFunctionVariableIndex = -1;
    functionDefinition->homeObjectVariableIndex = -1;

    /* XXX: should distinguish arg, var and var object and body scopes */
    functionDefinition->scopes = functionDefinition->definitionScopeArray;
    functionDefinition->scopeSize = countof(functionDefinition->definitionScopeArray);
    functionDefinition->scopeCount = 1;
    functionDefinition->scopes[0].first = -1;
    functionDefinition->scopes[0].parent = -1;
    functionDefinition->scopeLevel = 0;  /* 0: var/arg scope */
    functionDefinition->scopeFirst = -1;
    functionDefinition->bodyScope = -1;

    functionDefinition->filename = context->NewAtom(CString::FromNul(filename, CSTRING_MAX_LEN));
    functionDefinition->sourcePosition = sourcePointer - getLineColCache->buf_start;
    functionDefinition->getLineColCache = getLineColCache;
    
    jsDynamicBufferInitialize(context, &functionDefinition->pc2line);
    //fd->pc2line_last_line_num = line_num;
    //fd->pc2line_last_pc = 0;
    functionDefinition->lastOpcodeSourcePointer = sourcePointer;
    return functionDefinition;
}

static void jsCodegenFree(JSContext *context, struct JSCodegen *D, bool keepAtoms);

static void jsFreeFunctionDefinition(JSContext *context, JSFunctionDef *functionDefinition)
{
    int i;
    struct listHead *el, *el1;

    jsCodegenFree(context, functionDefinition->codegen, false);
    functionDefinition->codegen = NULL;

    /* free the child functions */
    listForEachSafe(el, el1, &functionDefinition->childList) {
        JSFunctionDef *fd1;
        fd1 = listEntry(el, JSFunctionDef, link);
        jsFreeFunctionDefinition(context, fd1);
    }

    jsFreeScratchAtoms(context, functionDefinition);
    dynamicBufferFree(&functionDefinition->byte_code);
    for(i = 0; i < functionDefinition->fieldMarkCount; i++)
    {
        context->FreeAtom(functionDefinition->fieldMarks[i].var_name);
        context->FreeAtom(functionDefinition->fieldMarks[i].name);
        context->FreeAtom(functionDefinition->fieldMarks[i].decContext);
    }
    context->Free(functionDefinition->fieldMarks);
    for (int i = 0; i < functionDefinition->enumRegisterCount; i++) {
        context->FreeAtom(functionDefinition->enumRegister[i].name);
        context->FreeAtom(functionDefinition->enumRegister[i].member);
    }
    context->Free(functionDefinition->enumRegister);
    for (int i = 0; i < functionDefinition->hidCount; i++)
        context->FreeAtom(functionDefinition->hid[i]);
    context->Free(functionDefinition->hid);
    context->Free(functionDefinition->nanosecondsRanges);
    context->Free(functionDefinition->jumpSlots);
    context->Free(functionDefinition->labelSlots);
    context->Free(functionDefinition->lineNumberSlots);

    for(i = 0; i < functionDefinition->constantPoolCount; i++) {
        context->FreeValue(functionDefinition->constantPool[i]);
    }
    context->Free(functionDefinition->constantPool);

    context->FreeAtom(functionDefinition->func_name);

    for(i = 0; i < functionDefinition->variableCount; i++) {
        context->FreeAtom(functionDefinition->variables[i].var_name);
    }
    context->Free(functionDefinition->variables);
    for(i = 0; i < functionDefinition->arg_count; i++) {
        context->FreeAtom(functionDefinition->arguments[i].var_name);
    }
    context->Free(functionDefinition->arguments);

    for(i = 0; i < functionDefinition->globalVariableCount; i++) {
        context->FreeAtom(functionDefinition->globalVariables[i].var_name);
    }
    context->Free(functionDefinition->globalVariables);
    for(i = 0; i < functionDefinition->gsigCount; i++)
        context->FreeAtom(functionDefinition->gsigName[i]);
    context->Free(functionDefinition->gsigName);
    context->Free(functionDefinition->gsig);

    for(i = 0; i < functionDefinition->closureVariableCount; i++) {
        JSClosureVar *closureVariableEntry = &functionDefinition->closureVariable[i];
        context->FreeAtom(closureVariableEntry->var_name);
    }
    context->Free(functionDefinition->closureVariable);

    if (functionDefinition->scopes != functionDefinition->definitionScopeArray)
        context->Free(functionDefinition->scopes);

    context->FreeAtom(functionDefinition->filename);
    dynamicBufferFree(&functionDefinition->pc2line);

    context->Free(functionDefinition->source);

    if (functionDefinition->parent) {
        /* remove in parent list */
        listDel(&functionDefinition->link);
    }
    context->Free(functionDefinition);
}

