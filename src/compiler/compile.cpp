/*
 * QuickJS Javascript Engine
 *
 * function creation, program parsing and eval
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* a function compiled by the direct pass needs none of the stack code passes: its line table
   is built from the positions of the register instructions (the index is the pc) */
static int jsCodegenFinish(JSContext *context, JSFunctionDef *functionDefinition)
{
    IRFunc *f = functionDefinition->codegen->ir;
    int n = 0;
    LineNumberSlot *sl = (LineNumberSlot *)context->Malloc(jsArraySize(f->ninsts + 1, sizeof(*sl)));
    if (!sl)
        return -1;
    for (uint32_t i = 0; i < f->ninsts; i++) {
        uint32_t position = f->instructions[i].sourceProgramCounter;
        if (position == 0)
            continue;
        sl[n].programCounter = i;
        sl[n].sourcePosition = position - 1;
        f->instructions[i].sourceProgramCounter = i;
        n++;
    }
    context->Free(functionDefinition->lineNumberSlots);
    functionDefinition->lineNumberSlots = sl;
    functionDefinition->lineNumberCount = n;
    context->Free(functionDefinition->labelSlots);
    functionDefinition->labelSlots = NULL;
    context->Free(functionDefinition->jumpSlots);
    functionDefinition->jumpSlots = NULL;
    computePc2lineInfo(functionDefinition);
    context->Free(functionDefinition->lineNumberSlots);
    functionDefinition->lineNumberSlots = NULL;
    dynamicBufferFree(&functionDefinition->byte_code);
    jsDynamicBufferInitialize(context, &functionDefinition->byte_code);
    /* the pc of an instruction is its index: the buffer only has to cover the indexes */
    for (uint32_t i = 0; i < f->ninsts + 2; i++)
        dynamicBufferPutc(&functionDefinition->byte_code, OP_return_undef);
    functionDefinition->useShortOpcodes = TRUE;
    return 0;
}

/* create a function object from a function definition. The function
   definition is freed. All the child functions are also created. It
   must be done this way to resolve all the variables. */
static JSValue jsCreateFunction(JSContext *context, JSFunctionDef *functionDefinition)
{
    JSValue functionObject;
    JSFunctionBytecode *b;
    struct listHead *el, *el1;
    int stackSize, scope, index;
    int functionSize, byteCodeOffset, constantPoolOffset;
    int closureVariableOffset, vardefsOffset;
    BOOL stripVariableDebug;
    
    /* recompute scope linkage */
    for (scope = 0; scope < functionDefinition->scopeCount; scope++) {
        functionDefinition->scopes[scope].first = -1;
    }
    if (functionDefinition->hasParameterExpressions) {
        /* special end of variable list marker for the argument scope */
        functionDefinition->scopes[ARG_SCOPE_INDEX].first = ARG_SCOPE_END;
    }
    for (index = 0; index < functionDefinition->variableCount; index++) {
        JSVarDef *variableDefinition = &functionDefinition->variables[index];
        variableDefinition->scopeNext = functionDefinition->scopes[variableDefinition->scopeLevel].first;
        functionDefinition->scopes[variableDefinition->scopeLevel].first = index;
    }
    for (scope = 2; scope < functionDefinition->scopeCount; scope++) {
        JSVarScope *sd = &functionDefinition->scopes[scope];
        if (sd->first < 0)
            sd->first = functionDefinition->scopes[sd->parent].first;
    }
    for (index = 0; index < functionDefinition->variableCount; index++) {
        JSVarDef *variableDefinition = &functionDefinition->variables[index];
        if (variableDefinition->scopeNext < 0 && variableDefinition->scopeLevel > 1) {
            scope = functionDefinition->scopes[variableDefinition->scopeLevel].parent;
            variableDefinition->scopeNext = functionDefinition->scopes[scope].first;
        }
    }

    /* if the function contains an eval call, the closure variables
       are used to compile the eval and they must be ordered by scope,
       so it is necessary to create the closure variables before any
       other variable lookup is done. */
    if (functionDefinition->hasEvalCall) {
        if (addEvalVariables(context, functionDefinition))
            goto fail;
    }

    /* add the module global variables in the closure */
    if (functionDefinition->isEval) {
        if (addGlobalVariables(context, functionDefinition))
            goto fail;
    } 

    /* first create all the child functions */
    listForEachSafe(el, el1, &functionDefinition->childList) {
        JSFunctionDef *fd1;
        int constantPoolIndex;

        fd1 = listEntry(el, JSFunctionDef, link);
        constantPoolIndex = fd1->parentConstantPoolIndex;
        functionObject = jsCreateFunction(context, fd1);
        if (JS_IsException(functionObject))
            goto fail;
        /* save it in the constant pool */
        assert(constantPoolIndex >= 0);
        functionDefinition->constantPool[constantPoolIndex] = functionObject;
    }

    if (jsCodegenBuild(context, functionDefinition) < 0)
        goto fail;

    if (!(functionDefinition->codegen && functionDefinition->codegen->ir && functionDefinition->variableCount == functionDefinition->codegen->nlocals && functionDefinition->arg_count == functionDefinition->codegen->parameterCount)) {
        /* there is no other code generator: a construct direct emission cannot compile is an error */
        context->ThrowSyntaxError("unsupported construct in direct emission (%s)", jsVmStats.lastWhy ? jsVmStats.lastWhy : "?");
        goto fail;
    }
    if (jsCodegenFinish(context, functionDefinition))
        goto fail;
    stackSize = 0;

    if (functionDefinition->stripDebug) {
        functionSize = offsetof(JSFunctionBytecode, debug);
    } else {
        functionSize = sizeof(*b);
    }
    constantPoolOffset = functionSize;
    functionSize += functionDefinition->constantPoolCount * sizeof(*functionDefinition->constantPool);
    vardefsOffset = functionSize;
    functionSize += (functionDefinition->arg_count + functionDefinition->variableCount) * sizeof(*b->vardefs);
    closureVariableOffset = functionSize;
    functionSize += functionDefinition->closureVariableCount * sizeof(*functionDefinition->closureVariable);
    byteCodeOffset = functionSize;
    functionSize += functionDefinition->byte_code.size;

    b = (JSFunctionBytecode *)context->Mallocz(functionSize);
    if (!b)
        goto fail;
    jsRegisterCode(b)->ref_count = 1;

    b->byteCodeBuffer = (uint8_t *)(void *)((uint8_t*)b + byteCodeOffset);
    b->byteCodeLength = functionDefinition->byte_code.size;
    memcpy(b->byteCodeBuffer, functionDefinition->byte_code.buffer, functionDefinition->byte_code.size);
    context->Free(functionDefinition->byte_code.buffer);
    functionDefinition->byte_code.buffer = NULL;

    stripVariableDebug = functionDefinition->stripDebug && !functionDefinition->hasEvalCall; /* XXX: check */
    b->func_name = functionDefinition->func_name;
    if (functionDefinition->arg_count + functionDefinition->variableCount > 0) {
        int i;
        b->vardefs = (JSBytecodeVarDef *)(void *)((uint8_t*)b + vardefsOffset);
        for(i = 0; i < functionDefinition->arg_count; i++) {
            JSVarDef *variableDefinition = &functionDefinition->arguments[i];
            JSBytecodeVarDef *vd1 = &b->vardefs[i];
            if (stripVariableDebug) {
                context->FreeAtom(variableDefinition->var_name);
                vd1->var_name = JS_ATOM_NULL;
            } else {
                vd1->var_name = variableDefinition->var_name;
            }
            vd1->hasScope = (variableDefinition->scopeLevel != 0);
            vd1->scopeNext = variableDefinition->scopeNext;
            vd1->is_const = variableDefinition->is_const;
            vd1->isLexical = variableDefinition->isLexical;
            vd1->isCaptured = variableDefinition->isCaptured;
            vd1->variableKind = variableDefinition->variableKind;
            vd1->var_type = variableDefinition->var_type;
            vd1->variableReferenceIndex = variableDefinition->variableReferenceIndex;
        }
        
        for(i = 0; i < functionDefinition->variableCount; i++) {
            JSVarDef *variableDefinition = &functionDefinition->variables[i];
            JSBytecodeVarDef *vd1 = &b->vardefs[i + functionDefinition->arg_count];
            if (stripVariableDebug) {
                context->FreeAtom(variableDefinition->var_name);
                vd1->var_name = JS_ATOM_NULL;
            } else {
                vd1->var_name = variableDefinition->var_name;
            }
            vd1->hasScope = (variableDefinition->scopeLevel != 0);
            vd1->scopeNext = variableDefinition->scopeNext;
            vd1->is_const = variableDefinition->is_const;
            vd1->isLexical = variableDefinition->isLexical;
            vd1->isCaptured = variableDefinition->isCaptured;
            vd1->variableKind = variableDefinition->variableKind;
            vd1->var_type = variableDefinition->var_type;
            vd1->variableReferenceIndex = variableDefinition->variableReferenceIndex;
        }
        b->variableCount = functionDefinition->variableCount;
        b->arg_count = functionDefinition->arg_count;
        b->definedArgumentCount = functionDefinition->definedArgumentCount;
        b->variableReferenceCount = functionDefinition->variableReferenceCount;
        context->Free(functionDefinition->arguments);
        context->Free(functionDefinition->variables);
    }
    b->constantPoolCount = functionDefinition->constantPoolCount;
    if (b->constantPoolCount) {
        b->constantPool = (JSValue *)(void *)((uint8_t*)b + constantPoolOffset);
        memcpy(b->constantPool, functionDefinition->constantPool, b->constantPoolCount * sizeof(*b->constantPool));
    }
    context->Free(functionDefinition->constantPool);
    functionDefinition->constantPool = NULL;

    b->stackSize = stackSize;

    if (functionDefinition->stripDebug) {
        context->FreeAtom(functionDefinition->filename);
        dynamicBufferFree(&functionDefinition->pc2line);    // probably useless
    } else {
        /* XXX: source and pc2line info should be packed at the end of the
           JSFunctionBytecode structure, avoiding allocation overhead
         */
        b->hasDebug = 1;
        b->debug.filename = functionDefinition->filename;

        //DynBuf pc2line;
        //compute_pc2line_info(fd, &pc2line);
        //ctx->Free(fd->line_number_slots)
        b->debug.pc2lineBuffer = (uint8_t *)context->Realloc(functionDefinition->pc2line.buffer, functionDefinition->pc2line.size);
        if (!b->debug.pc2lineBuffer)
            b->debug.pc2lineBuffer = functionDefinition->pc2line.buffer;
        b->debug.pc2lineLength = functionDefinition->pc2line.size;
        b->debug.source = functionDefinition->source;
        b->debug.sourceLength = functionDefinition->sourceLength;
    }
    if (functionDefinition->scopes != functionDefinition->definitionScopeArray)
        context->Free(functionDefinition->scopes);

    b->closureVariableCount = functionDefinition->closureVariableCount;
    if (b->closureVariableCount) {
        if (stripVariableDebug) {
            int i;
            for(i = 0; i < functionDefinition->closureVariableCount; i++) {
                JSClosureVar *closureVariableEntry = &functionDefinition->closureVariable[i];
                if (closureVariableEntry->closureType != JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF &&
                    closureVariableEntry->closureType != JSClosureTypeEnum::JS_CLOSURE_GLOBAL_DECL &&
                    closureVariableEntry->closureType != JSClosureTypeEnum::JS_CLOSURE_GLOBAL &&
                    closureVariableEntry->closureType != JSClosureTypeEnum::JS_CLOSURE_MODULE_DECL &&
                    closureVariableEntry->closureType != JSClosureTypeEnum::JS_CLOSURE_MODULE_IMPORT) {
                    context->FreeAtom(closureVariableEntry->var_name);
                    closureVariableEntry->var_name = JS_ATOM_NULL;
                }
            }
        }
        b->closureVariable = (JSClosureVar *)(void *)((uint8_t*)b + closureVariableOffset);
        memcpy(b->closureVariable, functionDefinition->closureVariable, b->closureVariableCount * sizeof(*b->closureVariable));
    }
    context->Free(functionDefinition->closureVariable);
    functionDefinition->closureVariable = NULL;

    if (functionDefinition->codegen) {
        JSCodegen *D = functionDefinition->codegen;
        if (D->ir && D->nlocals == functionDefinition->variableCount && D->parameterCount == functionDefinition->arg_count) {
            b->ir = D->ir;
            D->ir = NULL;
            b->irAtoms = (uint32_t *)D->atoms;
            b->irNatoms = (uint32_t)D->natoms;
            D->atoms = NULL;
            D->natoms = 0;
        }
        jsCodegenFree(context, D, false);
        functionDefinition->codegen = NULL;
    }

    if (!b->ir) {
        /* census of the functions that run from converted stack code */
        static const char *kn[] = { "stack: stmt", "stack: var", "stack: expr", "stack: arrow", "stack: getter", "stack: setter", "stack: method", "stack: static init", "stack: constructor", "stack: derived constructor" };
        jsVmNoteCodegen(NULL, functionDefinition->isEval ? "stack: eval code" : !functionDefinition->parent ? "stack: top level" : functionDefinition->parentConstantPoolIndex < 0 ? "stack: no parent slot" : kn[(int)functionDefinition->func_type]);
    }

    b->hasPrototype = functionDefinition->hasPrototype;
    b->hasSimpleParameterList = functionDefinition->hasSimpleParameterList;
    b->jsMode = functionDefinition->jsMode;
    b->isDerivedClassConstructor = functionDefinition->isDerivedClassConstructor;
    b->functionKind = functionDefinition->functionKind;
    b->needHomeObject = (functionDefinition->homeObjectVariableIndex >= 0 ||
                           functionDefinition->needHomeObject);
    b->newTargetAllowed = functionDefinition->newTargetAllowed;
    b->superCallAllowed = functionDefinition->superCallAllowed;
    b->superAllowed = functionDefinition->superAllowed;
    b->argumentsAllowed = functionDefinition->argumentsAllowed;
    b->isDirectOrIndirectEval = (functionDefinition->evalType == JS_EVAL_TYPE_DIRECT ||
                                     functionDefinition->evalType == JS_EVAL_TYPE_INDIRECT);
    b->realm = context->DupContext();

    addGcObject(context->runtime, &b->header, JS_GC_OBJ_TYPE_FUNCTION_BYTECODE);


    if (functionDefinition->parent) {
        /* remove from parent list */
        listDel(&functionDefinition->link);
    }

    context->Free(functionDefinition);
    return JS_MKPTR(JS_TAG_FUNCTION_BYTECODE, b);
 fail:
    jsFreeFunctionDefinition(context, functionDefinition);
    return JS_EXCEPTION;
}

static void freeFunctionBytecode(JSRuntime *runtime, JSFunctionBytecode *b)
{
    int i;

#if 0
    {
        char buffer[ATOM_GET_STR_BUF_SIZE];
        printf("freeing %s\n",
               runtime->AtomGetStr(buffer, sizeof(buffer), b->func_name));
    }
#endif
    jsVmFree(runtime, b);
    if (b->ir) {
        b->ir->destroy();
        runtime->Free(b->ir);
    }
    for (i = 0; i < (int)b->irNatoms; i++)
        runtime->FreeAtom(b->irAtoms[i]);
    runtime->Free(b->irAtoms);

    if (b->vardefs) {
        for(i = 0; i < b->arg_count + b->variableCount; i++) {
            runtime->FreeAtom(b->vardefs[i].var_name);
        }
    }
    for(i = 0; i < b->constantPoolCount; i++)
        runtime->FreeValue(b->constantPool[i]);

    for(i = 0; i < b->closureVariableCount; i++) {
        JSClosureVar *closureVariableEntry = &b->closureVariable[i];
        runtime->FreeAtom(closureVariableEntry->var_name);
    }
    if (b->realm)
        JS_FreeContext(b->realm);

    runtime->FreeAtom(b->func_name);
    if (b->hasDebug) {
        runtime->FreeAtom(b->debug.filename);
        runtime->Free(b->debug.pc2lineBuffer);
        runtime->Free(b->debug.source);
    }

    removeGcObject(&b->header);
    if (runtime->gcPhase == JSGCPhaseEnum::JS_GC_PHASE_REMOVE_CYCLES && jsRegisterCode(b)->ref_count != 0) {
        listAddTail(&b->header.link, &runtime->gcZeroReferenceCountList);
    } else {
        runtime->Free(b);
    }
}

static __exception int jsParseDirectives(JSParseState *s)
{
    char str[20];
    JSParsePos position;
    BOOL hasSemi;

    if (s->token.value != TOK_STRING)
        return 0;

    jsParseGetPosition(s, &position);

    while(s->token.value == TOK_STRING) {
        /* Copy actual source string representation */
        snprintf(str, sizeof str, "%.*s",
                 (int)(s->buf_ptr - s->token.pointer - 2), s->token.pointer + 1);

        if (nextToken(s))
            return -1;

        hasSemi = FALSE;
        switch (s->token.value) {
        case ';':
            if (nextToken(s))
                return -1;
            hasSemi = TRUE;
            break;
        case '}':
        case TOK_EOF:
            hasSemi = TRUE;
            break;
        case TOK_NUMBER:
        case TOK_STRING:
        case TOK_TEMPLATE:
        case TOK_IDENT:
        case TOK_REGEXP:
        case TOK_DEC:
        case TOK_INC:
        case TOK_NULL:
        case TOK_FALSE:
        case TOK_TRUE:
        case TOK_IF:
        case TOK_RETURN:
        case TOK_VAR:
        case TOK_THIS:
        case TOK_DELETE:
        case TOK_TYPEOF:
        case TOK_NEW:
        case TOK_DO:
        case TOK_WHILE:
        case TOK_FOR:
        case TOK_SWITCH:
        case TOK_THROW:
        case TOK_TRY:
        case TOK_FUNCTION:
        case TOK_DEBUGGER:
        case TOK_WITH:
        case TOK_CLASS:
        case TOK_CONST:
        case TOK_ENUM:
        case TOK_EXPORT:
        case TOK_IMPORT:
        case TOK_SUPER:
        case TOK_INTERFACE:
        case TOK_LET:
        case TOK_PACKAGE:
        case TOK_PRIVATE:
        case TOK_PROTECTED:
        case TOK_PUBLIC:
        case TOK_STATIC:
            /* automatic insertion of ';' */
            if (s->gotLf)
                hasSemi = TRUE;
            break;
        default:
            break;
        }
        if (!hasSemi)
            break;
        if (!strcmp(str, "use strict")) {
            s->currentFunction->hasUseStrict = TRUE;
            s->currentFunction->jsMode |= JS_MODE_STRICT;
        } else if (!strcmp(str, "use types")) {
            /* typed mode implies strict mode */
            s->currentFunction->hasUseStrict = TRUE;
            s->currentFunction->jsMode |= JS_MODE_STRICT | JS_MODE_TYPES;
        }
    }
    return jsParseSeekToken(s, &position);
}

/* return TRUE if the keyword is forbidden only in strict mode */
static BOOL isStrictFutureKeyword(JSAtom atom)
{
    return (atom >= JS_ATOM_LAST_KEYWORD + 1 && atom <= JS_ATOM_LAST_STRICT_KEYWORD);
}

static int jsParseFunctionCheckNames(JSParseState *s, JSFunctionDef *functionDefinition,
                                         JSAtom func_name)
{
    JSAtom name;
    int i, index;

    if (functionDefinition->jsMode & JS_MODE_STRICT) {
        if (!functionDefinition->hasSimpleParameterList && functionDefinition->hasUseStrict) {
            return jsParseError(s, "\"use strict\" not allowed in function with default or destructuring parameter");
        }
        if (func_name == JS_ATOM_eval || func_name == JS_ATOM_arguments ||
            isStrictFutureKeyword(func_name)) {
            return jsParseError(s, "invalid function name in strict code");
        }
        for (index = 0; index < functionDefinition->arg_count; index++) {
            name = functionDefinition->arguments[index].var_name;

            if (name == JS_ATOM_eval || name == JS_ATOM_arguments ||
                isStrictFutureKeyword(name)) {
                return jsParseError(s, "invalid argument name in strict code");
            }
        }
    }
    /* check async_generator case */
    if ((functionDefinition->jsMode & JS_MODE_STRICT)
    ||  !functionDefinition->hasSimpleParameterList
    ||  (functionDefinition->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_METHOD && functionDefinition->functionKind == JS_FUNC_ASYNC)
    ||  functionDefinition->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW
    ||  functionDefinition->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_METHOD) {
        for (index = 0; index < functionDefinition->arg_count; index++) {
            name = functionDefinition->arguments[index].var_name;
            if (name != JS_ATOM_NULL) {
                for (i = 0; i < index; i++) {
                    if (functionDefinition->arguments[i].var_name == name)
                        goto duplicate;
                }
                /* Check if argument name duplicates a destructuring parameter */
                /* XXX: should have a flag for such variables */
                for (i = 0; i < functionDefinition->variableCount; i++) {
                    if (functionDefinition->variables[i].var_name == name &&
                        functionDefinition->variables[i].scopeLevel == 0)
                        goto duplicate;
                }
            }
        }
    }
    return 0;

duplicate:
    return jsParseError(s, "duplicate argument names not allowed in this context");
}

/* create a function to initialize class fields */
static JSFunctionDef *jsParseFunctionClassFieldsInitialize(JSParseState *s)
{
    JSFunctionDef *functionDefinition;

    functionDefinition = jsNewFunctionDefinition(s->context, s->currentFunction, FALSE, FALSE,
                             s->filename, s->buf_start,
                             &s->getLineColCache);
    if (!functionDefinition)
        return NULL;
    functionDefinition->func_name = JS_ATOM_NULL;
    functionDefinition->hasPrototype = FALSE;
    functionDefinition->hasHomeObject = TRUE;

    functionDefinition->hasArgumentsBinding = FALSE;
    functionDefinition->hasThisBinding = TRUE;
    functionDefinition->isDerivedClassConstructor = FALSE;
    functionDefinition->newTargetAllowed = TRUE;
    functionDefinition->superCallAllowed = FALSE;
    functionDefinition->superAllowed = functionDefinition->hasHomeObject;
    functionDefinition->argumentsAllowed = FALSE;

    functionDefinition->functionKind = JS_FUNC_NORMAL;
    functionDefinition->func_type = JSParseFunctionEnum::JS_PARSE_FUNC_METHOD;
    functionDefinition->scopeCount0 = functionDefinition->scopeCount;
    return functionDefinition;
}

/* func_name must be JS_ATOM_NULL for JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT and
   JSParseFunctionEnum::JS_PARSE_FUNC_EXPR, JSParseFunctionEnum::JS_PARSE_FUNC_ARROW and JSParseFunctionEnum::JS_PARSE_FUNC_VAR */
static __exception int jsParseFunctionDecl2(JSParseState *s,
                                               JSParseFunctionEnum func_type,
                                               JSFunctionKindEnum functionKind,
                                               JSAtom func_name,
                                               const uint8_t *pointer,
                                               JSParseExportEnum exportFlag,
                                               JSFunctionDef **pfd)
{
    JSContext *context = s->context;
    JSFunctionDef *functionDefinition = s->currentFunction;
    BOOL isExpression;
    int func_idx, lexicalFunctionIndex = -1;
    BOOL hasOptArgument;
    JSParsePos codegenStart = {};
    JSParsePos codegenPstart = {};
    BOOL codegenHasPstart = FALSE;
    int codegenArgumentScope = 0;
    int directScope0 = 0;
    BOOL createFunctionVariable = FALSE;

    isExpression = (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT &&
               func_type != JSParseFunctionEnum::JS_PARSE_FUNC_VAR);

    if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT ||
        func_type == JSParseFunctionEnum::JS_PARSE_FUNC_VAR ||
        func_type == JSParseFunctionEnum::JS_PARSE_FUNC_EXPR) {
        if (functionKind == JS_FUNC_NORMAL &&
            tokenIsPseudoKeyword(s, JS_ATOM_async) &&
            peekToken(s, TRUE) != '\n') {
            if (nextToken(s))
                return -1;
            functionKind = JS_FUNC_ASYNC;
        }
        if (nextToken(s))
            return -1;
        if (s->token.value == '*') {
            if (nextToken(s))
                return -1;
            functionKind = (JSFunctionKindEnum)(functionKind | JS_FUNC_GENERATOR);
        }

        if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_EXPR) {
            /* in function expressions, the function name must be
               parsed in the function context */
            reparseIdentifierToken(s, functionKind);
        }
        
        if (s->token.value == TOK_IDENT) {
            if (s->token.u.identifier.isReserved)
                return jsParseErrorReservedIdentifier(s);
            func_name = context->DupAtom(s->token.u.identifier.atom);
            if (nextToken(s)) {
                context->FreeAtom(func_name);
                return -1;
            }
        } else {
            if (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_EXPR &&
                exportFlag != JSParseExportEnum::JS_PARSE_EXPORT_DEFAULT) {
                return jsParseError(s, "function name expected");
            }
        }
    } else if (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW) {
        func_name = context->DupAtom(func_name);
    }

    if (!isExpression && (functionDefinition->jsMode & JS_MODE_TYPES) &&
        (s->token.value == '(' || s->token.value == '<')) {
        /* TypeScript overload signature 'function f(a: T): U;': erased */
        int r = jsSignatureWithoutBody(s);
        if (r > 0) {
            JSStaticType t;
            if (s->token.value == '<' && jsSkipTypeParams(s))
                r = -1;
            else if (jsSkipTypeGroup(s, 0) ||
                     (s->token.value == ':' && jsParseType(s, &t)) ||
                     jsParseExpectSemi(s))
                r = -1;
            context->FreeAtom(func_name);
            if (pfd)
                *pfd = NULL;
            return r < 0 ? -1 : 0;
        }
        if (r < 0) {
            context->FreeAtom(func_name);
            return -1;
        }
    }

    if (functionDefinition->isEval && functionDefinition->evalType == JS_EVAL_TYPE_MODULE &&
        (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT || func_type == JSParseFunctionEnum::JS_PARSE_FUNC_VAR)) {
        JSGlobalVar *hf;
        hf = findGlobalVariable(functionDefinition, func_name);
        /* XXX: should check scope chain */
        if (hf && hf->scopeLevel == functionDefinition->scopeLevel) {
            jsParseError(s, "invalid redefinition of global identifier in module code");
            context->FreeAtom(func_name);
            return -1;
        }
    }

    if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_VAR) {
        if (!(functionDefinition->jsMode & JS_MODE_STRICT)
        && functionKind == JS_FUNC_NORMAL
        &&  findLexicalDeclaration(context, functionDefinition, func_name, functionDefinition->scopeFirst, FALSE) < 0
        &&  !((func_idx = findVariable(context, functionDefinition, func_name)) >= 0 && (func_idx & ARGUMENT_VAR_OFFSET))
        &&  !(func_name == JS_ATOM_arguments && functionDefinition->hasArgumentsBinding)) {
            createFunctionVariable = TRUE;
        }
        /* Create the lexical name here so that the function closure
           contains it */
        if (functionDefinition->isEval &&
            (functionDefinition->evalType == JS_EVAL_TYPE_GLOBAL ||
             functionDefinition->evalType == JS_EVAL_TYPE_MODULE) &&
            functionDefinition->scopeLevel == functionDefinition->bodyScope) {
            /* avoid creating a lexical variable in the global
               scope. XXX: check annex B */
            JSGlobalVar *hf;
            hf = findGlobalVariable(functionDefinition, func_name);
            /* XXX: should check scope chain */
            if (hf && hf->scopeLevel == functionDefinition->scopeLevel) {
                jsParseError(s, "invalid redefinition of global identifier");
                context->FreeAtom(func_name);
                return -1;
            }
        } else {
            /* Always create a lexical name, fail if at the same scope as
               existing name */
            /* Lexical variable will be initialized upon entering scope */
            lexicalFunctionIndex = defineVariable(s, functionDefinition, func_name,
                                          functionKind != JS_FUNC_NORMAL ?
                                          JSVarDefEnum::JS_VAR_DEF_NEW_FUNCTION_DECL :
                                          JSVarDefEnum::JS_VAR_DEF_FUNCTION_DECL);
            if (lexicalFunctionIndex < 0) {
                context->FreeAtom(func_name);
                return -1;
            }
        }
    }

    functionDefinition = jsNewFunctionDefinition(context, functionDefinition, FALSE, isExpression,
                             s->filename, pointer,
                             &s->getLineColCache);
    if (!functionDefinition) {
        context->FreeAtom(func_name);
        return -1;
    }
    if (pfd)
        *pfd = functionDefinition;
    s->currentFunction = functionDefinition;
    functionDefinition->func_name = func_name;
    functionDefinition->annexbVariable = createFunctionVariable;
    functionDefinition->is_namespace = s->nanosecondsPending;
    if (s->nanosecondsPending) {
        functionDefinition->nanosecondsName = s->nanosecondsPendingName;
        functionDefinition->nanosecondsPre = s->nanosecondsCount;
    }
    s->nanosecondsPending = FALSE;
    /* XXX: test !fd->is_generator is always false */
    functionDefinition->hasPrototype = (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT ||
                         func_type == JSParseFunctionEnum::JS_PARSE_FUNC_VAR ||
                         func_type == JSParseFunctionEnum::JS_PARSE_FUNC_EXPR) &&
                        functionKind == JS_FUNC_NORMAL;
    functionDefinition->hasHomeObject = (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_METHOD ||
                           func_type == JSParseFunctionEnum::JS_PARSE_FUNC_GETTER ||
                           func_type == JSParseFunctionEnum::JS_PARSE_FUNC_SETTER ||
                           func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR ||
                           func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR);
    functionDefinition->hasArgumentsBinding = (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW &&
                                 func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT);
    functionDefinition->hasThisBinding = functionDefinition->hasArgumentsBinding;
    functionDefinition->isDerivedClassConstructor = (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR);
    if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW) {
        functionDefinition->newTargetAllowed = functionDefinition->parent->newTargetAllowed;
        functionDefinition->superCallAllowed = functionDefinition->parent->superCallAllowed;
        functionDefinition->superAllowed = functionDefinition->parent->superAllowed;
        functionDefinition->argumentsAllowed = functionDefinition->parent->argumentsAllowed;
    } else if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT) {
        functionDefinition->newTargetAllowed = TRUE; // although new.target === undefined
        functionDefinition->superCallAllowed = FALSE;
        functionDefinition->superAllowed = TRUE;
        functionDefinition->argumentsAllowed = FALSE;
    } else {
        functionDefinition->newTargetAllowed = TRUE;
        functionDefinition->superCallAllowed = functionDefinition->isDerivedClassConstructor;
        functionDefinition->superAllowed = functionDefinition->hasHomeObject;
        functionDefinition->argumentsAllowed = TRUE;
    }

    /* fd->in_function_body == FALSE prevents yield/await during the parsing
       of the arguments in generator/async functions. They are parsed as
       regular identifiers for other function kinds. */
    functionDefinition->functionKind = functionKind;
    functionDefinition->func_type = func_type;

    if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR ||
        func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR) {
        /* error if not invoked as a constructor */
        emitOperation(s, OP_check_ctor);
    }

    if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR) {
        emitClassFieldInitialize(s);
    }

    /* parse arguments */
    functionDefinition->hasSimpleParameterList = TRUE;
    functionDefinition->hasParameterExpressions = FALSE;
    hasOptArgument = FALSE;

    if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW) {
        /* reparse the potential arrow first parameter in the function context */
        reparseIdentifierToken(s, -1);
    }
    
    if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW && s->token.value == TOK_IDENT) {
        JSAtom name;
        if (s->token.u.identifier.isReserved) {
            jsParseErrorReservedIdentifier(s);
            goto fail;
        }
        name = s->token.u.identifier.atom;
        if (addArgument(context, functionDefinition, name) < 0)
            goto fail;
        functionDefinition->definedArgumentCount = 1;
    } else if (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT) {
        if (s->token.value == '<' && (functionDefinition->jsMode & JS_MODE_TYPES)) {
            /* type parameters of a generic function: erased */
            if (jsSkipTypeParams(s))
                goto fail;
        }
        if (s->token.value == '(') {
            int skipBits;
            /* if there is an '=' inside the parameter list, we
               consider there is a parameter expression inside */
            jsParseSkipParensToken(s, &skipBits, FALSE);
            if (skipBits & SKIP_HAS_ASSIGNMENT)
                functionDefinition->hasParameterExpressions = TRUE;
            if (nextToken(s))
                goto fail;
        } else {
            if (jsParseExpect(s, '('))
                goto fail;
        }
        jsParseGetPosition(s, &codegenPstart);
        codegenHasPstart = TRUE;

        if (functionDefinition->hasParameterExpressions) {
            functionDefinition->scopeLevel = -1; /* force no parent scope */
            if (push_scope(s) < 0)
                return -1;
            codegenArgumentScope = functionDefinition->scopeLevel;
        }

        while (s->token.value != ')') {
            JSAtom name;
            BOOL rest = FALSE, isParamProperty = FALSE;
            int index, has_initializer;

            if (functionDefinition->jsMode & JS_MODE_TYPES) {
                if (s->token.value == TOK_THIS) {
                    /* TypeScript 'this' parameter: erased */
                    JSStaticType t;
                    if (nextToken(s))
                        goto fail;
                    if (s->token.value == ':' && jsParseType(s, &t))
                        goto fail;
                    if (s->token.value == ')')
                        break;
                    if (jsParseExpect(s, ','))
                        goto fail;
                    continue;
                } else {
                    /* parameter property modifiers of a constructor */
                    const uint8_t *p0 = s->token.pointer;
                    int mflags = 0;
                    if (jsSkipMemberModifiers(s, &mflags))
                        goto fail;
                    if (s->token.pointer != p0) {
                        if (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR &&
                            func_type != JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR) {
                            jsParseError(s, "a parameter property is only allowed in a constructor");
                            goto fail;
                        }
                        isParamProperty = TRUE;
                    }
                }
            }
            if (s->token.value == TOK_ELLIPSIS) {
                if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_SETTER)
                    goto failAccessor;
                functionDefinition->hasSimpleParameterList = FALSE;
                rest = TRUE;
                if (nextToken(s))
                    goto fail;
            }
            if (s->token.value == '[' || s->token.value == '{') {
                if (isParamProperty) {
                    jsParseError(s, "a parameter property cannot be a binding pattern");
                    goto fail;
                }
                functionDefinition->hasSimpleParameterList = FALSE;
                if (rest) {
                    emitOperation(s, OP_rest);
                    emitU16(s, functionDefinition->arg_count);
                } else {
                    /* unnamed arg for destructuring */
                    index = addArgument(context, functionDefinition, JS_ATOM_NULL);
                    if (index < 0)
                        goto fail;
                    emitOperation(s, OP_get_arg);
                    emitU16(s, index);
                }
                has_initializer = jsParseDestructuringElement(s, functionDefinition->hasParameterExpressions ? TOK_LET : TOK_VAR, 1, TRUE, -1, TRUE, FALSE);
                if (has_initializer < 0)
                    goto fail;
                if (has_initializer || rest)
                    hasOptArgument = TRUE;
                if (!hasOptArgument)
                    functionDefinition->definedArgumentCount++;
            } else if (s->token.value == TOK_IDENT) {
                if (s->token.u.identifier.isReserved) {
                    jsParseErrorReservedIdentifier(s);
                    goto fail;
                }
                BOOL optionalArgument = FALSE;
                name = s->token.u.identifier.atom;
                if (functionDefinition->hasParameterExpressions) {
                    if (jsParseCheckDuplicateParameter(s, name))
                        goto fail;
                    if (defineVariable(s, functionDefinition, name, JSVarDefEnum::JS_VAR_DEF_LET) < 0)
                        goto fail;
                }
                /* XXX: could avoid allocating an argument if rest is true */
                index = addArgument(context, functionDefinition, name);
                if (index < 0)
                    goto fail;
                if (isParamProperty) {
                    if (rest) {
                        jsParseError(s, "a parameter property cannot be a rest parameter");
                        goto fail;
                    }
                    functionDefinition->arguments[index].isParamProperty = TRUE;
                    functionDefinition->hasParamProperties = TRUE;
                }
                if (nextToken(s))
                    goto fail;
                if (s->token.value == '?' && !rest) {
                    /* optional parameter ("use types" is checked later): it can be
                       undefined, so its type is not checked */
                    optionalArgument = TRUE;
                    functionDefinition->hasTypedArguments = TRUE;
                    if (nextToken(s))
                        goto fail;
                }
                if (s->token.value == ':') {
                    /* type annotation (checked later: needs "use types") */
                    JSStaticType arg_type;
                    if (jsParseType(s, &arg_type))
                        goto fail;
                    /* rest parameters and parameters after a default value keep
                       their annotation erased: it is not checked */
                    if (rest || functionDefinition->hasParameterExpressions || optionalArgument)
                        arg_type = JSStaticType::JS_TYPE_NONE;
                    functionDefinition->arguments[index].var_type = arg_type;
                    functionDefinition->hasTypedArguments = TRUE;
                }
                if (rest) {
                    emitOperation(s, OP_rest);
                    emitU16(s, index);
                    if (functionDefinition->hasParameterExpressions) {
                        emitOperation(s, OP_dup);
                        emitOperation(s, OP_scope_put_var_init);
                        emitAtom(s, name);
                        emitU16(s, functionDefinition->scopeLevel);
                    }
                    emitOperation(s, OP_put_arg);
                    emitU16(s, index);
                    functionDefinition->hasSimpleParameterList = FALSE;
                    hasOptArgument = TRUE;
                } else if (s->token.value == '=') {
                    int label;

                    functionDefinition->hasSimpleParameterList = FALSE;
                    hasOptArgument = TRUE;

                    if (nextToken(s))
                        goto fail;

                    label = newLabel(s);
                    emitOperation(s, OP_get_arg);
                    emitU16(s, index);
                    emitOperation(s, OP_dup);
                    emitOperation(s, OP_undefined);
                    emitOperation(s, OP_strict_eq);
                    emitGoto(s, OP_if_false, label);
                    emitOperation(s, OP_drop);
                    if (jsParseAssignExpression(s))
                        goto fail;
                    setObjectName(s, name);
                    emitOperation(s, OP_dup);
                    emitOperation(s, OP_put_arg);
                    emitU16(s, index);
                    emit_label(s, label);
                    emitOperation(s, OP_scope_put_var_init);
                    emitAtom(s, name);
                    emitU16(s, functionDefinition->scopeLevel);
                } else {
                    if (!hasOptArgument) {
                        functionDefinition->definedArgumentCount++;
                    }
                    if (functionDefinition->hasParameterExpressions) {
                        /* copy the argument to the argument scope */
                        emitOperation(s, OP_get_arg);
                        emitU16(s, index);
                        emitOperation(s, OP_scope_put_var_init);
                        emitAtom(s, name);
                        emitU16(s, functionDefinition->scopeLevel);
                    }
                }
            } else {
                jsParseError(s, "missing formal parameter");
                goto fail;
            }
            if (rest && s->token.value != ')') {
                jsParseExpect(s, ')');
                goto fail;
            }
            if (s->token.value == ')')
                break;
            if (jsParseExpect(s, ','))
                goto fail;
        }
        if ((func_type == JSParseFunctionEnum::JS_PARSE_FUNC_GETTER && functionDefinition->arg_count != 0) ||
            (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_SETTER && functionDefinition->arg_count != 1)) {
        failAccessor:
            jsParseError(s, "invalid number of arguments for getter or setter");
            goto fail;
        }
    }

    if (functionDefinition->hasParameterExpressions) {
        int index;

        /* Copy the variables in the argument scope to the variable
           scope (see FunctionDeclarationInstantiation() in spec). The
           normal arguments are already present, so no need to copy
           them. */
        index = functionDefinition->scopes[functionDefinition->scopeLevel].first;
        while (index >= 0) {
            JSVarDef *variableDefinition = &functionDefinition->variables[index];
            if (variableDefinition->scopeLevel != functionDefinition->scopeLevel)
                break;
            if (findVariable(context, functionDefinition, variableDefinition->var_name) < 0) {
                if (addVariable(context, functionDefinition, variableDefinition->var_name) < 0)
                    goto fail;
                variableDefinition = &functionDefinition->variables[index]; /* fd->vars may have been reallocated */
                emitOperation(s, OP_scope_get_var);
                emitAtom(s, variableDefinition->var_name);
                emitU16(s, functionDefinition->scopeLevel);
                emitOperation(s, OP_scope_put_var);
                emitAtom(s, variableDefinition->var_name);
                emitU16(s, 0);
            }
            index = variableDefinition->scopeNext;
        }

        /* the argument scope has no parent, hence we don't use pop_scope(s) */
        emitOperation(s, OP_leave_scope);
        emitU16(s, functionDefinition->scopeLevel);

        /* set the variable scope as the current scope */
        functionDefinition->scopeLevel = 0;
        functionDefinition->scopeFirst = functionDefinition->scopes[functionDefinition->scopeLevel].first;
    }

    if (functionDefinition->hasParamProperties && func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR)
        emitParamProperties(s);

    if (nextToken(s))
        goto fail;

    if (s->token.value == ':' &&
        (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW || (functionDefinition->jsMode & JS_MODE_TYPES))) {
        /* return type annotation (checked later: needs "use types"). The
           return type of generator and async functions is not checked. */
        JSStaticType returnValueType;
        if (jsParseType(s, &returnValueType))
            goto fail;
        if (functionKind == JS_FUNC_NORMAL)
            functionDefinition->returnValueType = returnValueType;
    }

    /* generator function: yield after the parameters are evaluated */
    if (functionKind == JS_FUNC_GENERATOR ||
        functionKind == JS_FUNC_ASYNC_GENERATOR)
        emitOperation(s, OP_initial_yield);

    /* in generators, yield expression is forbidden during the parsing
       of the arguments */
    functionDefinition->inFunctionBody = TRUE;
    if (push_scope(s) < 0)  /* enter body scope */
        goto fail;
    functionDefinition->bodyScope = functionDefinition->scopeLevel;

    if (s->token.value == TOK_ARROW && func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW) {
        if (nextToken(s))
            goto fail;

        if (s->token.value != '{') {
            if (jsParseFunctionCheckNames(s, functionDefinition, func_name))
                goto fail;
            if (jsParseTypedPrologue(s, functionDefinition))
                goto fail;

            jsParseGetPosition(s, &codegenStart);
            directScope0 = functionDefinition->scopeCount;
            if (jsParseAssignExpression(s))
                goto fail;
            if (jsCodegenFunction(s, functionDefinition, &codegenStart, directScope0,
                                   codegenHasPstart ? &codegenPstart : NULL, codegenArgumentScope, TRUE) < 0)
                goto fail;

            if (functionKind != JS_FUNC_NORMAL)
                emitOperation(s, OP_return_async);
            else
                emitOperation(s, OP_return);

            if (!functionDefinition->stripSource) {
                /* save the function source code */
                /* the end of the function source code is after the last
                   token of the function source stored into s->last_ptr */
                functionDefinition->sourceLength = s->lastPointer - pointer;
                functionDefinition->source = context->Strdup(CString((const char *)pointer, functionDefinition->sourceLength));
                if (!functionDefinition->source)
                    goto fail;
            }
            goto done;
        }
    }

    if (functionDefinition->is_namespace && s->token.value == '.') {
        /* 'namespace A.B { }': B is an exported namespace inside A */
        if (nextToken(s))
            goto fail;
        jsParseGetPosition(s, &codegenStart);
        directScope0 = functionDefinition->scopeCount;
        if (jsParseNamespaceDeclaration(s, TRUE))
            goto fail;
        functionDefinition->nanosecondsDotted = TRUE;
        if (jsCodegenFunction(s, functionDefinition, &codegenStart, directScope0, NULL, 0, FALSE) < 0)
            goto fail;
        goto namespaceDotted;
    }
    if (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT) {
        if (jsParseExpect(s, '{'))
            goto fail;
    }

    if (jsParseDirectives(s))
        goto fail;

    /* in strict_mode, check function and argument names */
    if (jsParseFunctionCheckNames(s, functionDefinition, func_name))
        goto fail;
    if (jsParseTypedPrologue(s, functionDefinition))
        goto fail;
    if (functionDefinition->is_namespace && functionDefinition->nanosecondsName != JS_ATOM_NULL) {
        /* re-opened namespace: the exports of earlier blocks are visible (read only copies) */
        for (int ni = 0; ni < functionDefinition->nanosecondsPre; ni++)
            if (s->nanosecondsOwner[ni] == functionDefinition->nanosecondsName && jsDefineVariable(s, s->nanosecondsMember[ni], TOK_VAR))
                goto fail;
    }

    {
        BlockEnv usingBe;
        
        jsParseGetPosition(s, &codegenStart);
        directScope0 = functionDefinition->scopeCount;
        /* new BlockEnv for potential 'using' declarations */
        pushBreakEntry(s->currentFunction, &usingBe,
                         JS_ATOM_NULL, -1, -1, 0);
        while (s->token.value != '}') {
            if (jsParseSourceElement(s))
                goto fail;
        }
        popBreakEntry(s);
    }
    
    if (!functionDefinition->stripSource) {
        /* save the function source code */
        functionDefinition->sourceLength = s->buf_ptr - pointer;
        functionDefinition->source = context->Strdup(CString((const char *)pointer, functionDefinition->sourceLength));
        if (!functionDefinition->source)
            goto fail;
    }

    if (jsCodegenFunction(s, functionDefinition, &codegenStart, directScope0,
                           codegenHasPstart ? &codegenPstart : NULL, codegenArgumentScope, FALSE) < 0)
        goto fail;

    if (nextToken(s)) {
        /* consume the '}' */
        goto fail;
    }
 namespaceDotted:

    /* in case there is no return, add one */
    if (jsIsLiveCode(s)) {
        emitReturn(s, FALSE);
    }
 done:
    s->currentFunction = functionDefinition->parent;

    /* Reparse identifiers after the function is terminated so that
       the token is parsed in the englobing function. It could be done
       by just using next_token() here for normal functions, but it is
       necessary for arrow functions with an expression body. */
    reparseIdentifierToken(s, -1);
    functionDefinition->endPointer = s->token.pointer;
    functionDefinition->endGotLf = s->gotLf;

    /* create the function object */
    {
        int index;
        JSAtom func_name = functionDefinition->func_name;

        /* the real object will be set at the end of the compilation */
        index = constantPoolAdd(s, JS_NULL);
        functionDefinition->parentConstantPoolIndex = index;

        if (isExpression) {
            /* for constructors, no code needs to be generated here */
            if (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR &&
                func_type != JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR) {
                /* OP_fclosure creates the function object from the bytecode
                   and adds the scope information */
                emitOperation(s, OP_fclosure);
                emitU32(s, index);
                if (func_name == JS_ATOM_NULL) {
                    emitOperation(s, OP_set_name);
                    emitU32(s, JS_ATOM_NULL);
                }
            }
        } else if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_VAR) {
            emitOperation(s, OP_fclosure);
            emitU32(s, index);
            if (createFunctionVariable) {
                if (s->currentFunction->is_global_var) {
                    JSGlobalVar *hf;
                    /* the global variable must be defined at the start of the
                       function */
                    hf = addGlobalVariable(context, s->currentFunction, func_name);
                    if (!hf)
                        goto fail;
                    /* it is considered as defined at the top level
                       (needed for annex B.3.3.4 and B.3.3.5
                       checks) */
                    hf->scopeLevel = 0;
                    hf->forceInitialize = ((s->currentFunction->jsMode & JS_MODE_STRICT) != 0);
                    /* store directly into global var, bypass lexical scope */
                    emitOperation(s, OP_dup);
                    emitOperation(s, OP_scope_put_var);
                    emitAtom(s, func_name);
                    emitU16(s, 0);
                } else {
                    /* do not call define_var to bypass lexical scope check */
                    func_idx = findVariable(context, s->currentFunction, func_name);
                    if (func_idx < 0) {
                        func_idx = addVariable(context, s->currentFunction, func_name);
                        if (func_idx < 0)
                            goto fail;
                    }
                    /* store directly into local var, bypass lexical catch scope */
                    emitOperation(s, OP_dup);
                    emitOperation(s, OP_scope_put_var);
                    emitAtom(s, func_name);
                    emitU16(s, 0);
                }
            }
            if (lexicalFunctionIndex >= 0) {
                /* lexical variable will be initialized upon entering scope */
                s->currentFunction->variables[lexicalFunctionIndex].functionPoolIndex = index;
                emitOperation(s, OP_drop);
            } else {
                /* store function object into its lexical name */
                /* XXX: could use OP_put_loc directly */
                emitOperation(s, OP_scope_put_var_init);
                emitAtom(s, func_name);
                emitU16(s, s->currentFunction->scopeLevel);
            }
        } else {
            if (!s->currentFunction->is_global_var) {
                int variableIndex = defineVariable(s, s->currentFunction, func_name, JSVarDefEnum::JS_VAR_DEF_VAR);

                if (variableIndex < 0)
                    goto fail;
                /* the variable will be assigned at the top of the function */
                if (variableIndex & ARGUMENT_VAR_OFFSET) {
                    s->currentFunction->arguments[variableIndex - ARGUMENT_VAR_OFFSET].functionPoolIndex = index;
                } else {
                    s->currentFunction->variables[variableIndex].functionPoolIndex = index;
                    if (s->currentFunction->jsMode & JS_MODE_TYPES) {
                        /* a typed function declaration cannot be reassigned, so
                           its signature is known where it is called */
                        s->currentFunction->variables[variableIndex].sig = tpPackSignature(functionDefinition);
                        if (s->currentFunction->variables[variableIndex].sig)
                            s->currentFunction->variables[variableIndex].is_const = 1;
                    }
                }
            } else {
                JSAtom functionVariableName;
                JSGlobalVar *hf;
                if (func_name == JS_ATOM_NULL)
                    functionVariableName = JS_ATOM__default_; /* export default */
                else
                    functionVariableName = func_name;
                /* the variable will be assigned at the top of the function */
                hf = addGlobalVariable(context, s->currentFunction, functionVariableName);
                if (!hf)
                    goto fail;
                hf->constantPoolIndex = index;
                if ((s->currentFunction->jsMode & JS_MODE_TYPES) && !s->currentFunction->module &&
                    func_name != JS_ATOM_NULL) {
                    /* A typed global function is a lexical constant of the
                       script, so it cannot be reassigned nor replaced and its
                       signature is known where it is called. */
                    uint64_t sig = tpPackSignature(functionDefinition);
                    if (sig) {
                        JSFunctionDef *frame = s->currentFunction;
                        JSAtom *names = (JSAtom *)context->Realloc(frame->gsigName, (frame->gsigCount + 1) * sizeof(names[0]));
                        if (!names)
                            goto fail;
                        frame->gsigName = names;
                        uint64_t *sigs = (uint64_t *)context->Realloc(frame->gsig, (frame->gsigCount + 1) * sizeof(sigs[0]));
                        if (!sigs)
                            goto fail;
                        frame->gsig = sigs;
                        frame->gsigName[frame->gsigCount] = context->DupAtom(func_name);
                        frame->gsig[frame->gsigCount++] = sig;
                        hf->isLexical = 1;
                        hf->is_const = 1;
                    }
                }
                if (exportFlag != JSParseExportEnum::JS_PARSE_EXPORT_NONE) {
                    if (!addExportEntry(s, s->currentFunction->module, functionVariableName,
                                          exportFlag == JSParseExportEnum::JS_PARSE_EXPORT_NAMED ? functionVariableName : JS_ATOM_default, JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL))
                        goto fail;
                }
            }
        }
    }
    return 0;
 fail:
    s->currentFunction = functionDefinition->parent;
    jsFreeFunctionDefinition(context, functionDefinition);
    if (pfd)
        *pfd = NULL;
    return -1;
}

static __exception int jsParseFunctionDeclaration(JSParseState *s,
                                              JSParseFunctionEnum func_type,
                                              JSFunctionKindEnum functionKind,
                                              JSAtom func_name,
                                              const uint8_t *pointer)
{
    return jsParseFunctionDecl2(s, func_type, functionKind, func_name, pointer,
                                   JSParseExportEnum::JS_PARSE_EXPORT_NONE, NULL);
}

static __exception int jsParseProgram(JSParseState *s)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    BlockEnv usingBe;
    JSParsePos codegenStart = {};
    int index, directScope0;

    if (nextToken(s))
        return -1;

    if (jsParseDirectives(s))
        return -1;

    functionDefinition->is_global_var = (functionDefinition->evalType == JS_EVAL_TYPE_GLOBAL) ||
        (functionDefinition->evalType == JS_EVAL_TYPE_MODULE) ||
        !(functionDefinition->jsMode & JS_MODE_STRICT);

    if (!s->isModule) {
        /* hidden variable for the return value */
        functionDefinition->evalReturnValueIndex = index = addVariable(s->context, functionDefinition, JS_ATOM__ret_);
        if (index < 0)
            return -1;
    }

    /* new BlockEnv for potential 'using' declarations */
    pushBreakEntry(s->currentFunction, &usingBe,
                     JS_ATOM_NULL, -1, -1, 0);
    jsParseGetPosition(s, &codegenStart);
    directScope0 = functionDefinition->scopeCount;
    while (s->token.value != TOK_EOF) {
        if (jsParseSourceElement(s))
            return -1;
    }
    if (jsCodegenFunction(s, functionDefinition, &codegenStart, directScope0, NULL, 0, false) < 0)
        return -1;

    popBreakEntry(s);
    
    if (!s->isModule) {
        /* return the value of the hidden variable eval_ret_idx  */
        if (functionDefinition->functionKind == JS_FUNC_ASYNC) {
            /* wrap the return value in an object so that promises can
               be safely returned */
            emitOperation(s, OP_object);
            emitOperation(s, OP_dup);

            emitOperation(s, OP_get_loc);
            emitU16(s, functionDefinition->evalReturnValueIndex);

            emitOperation(s, OP_put_field);
            emitAtom(s, JS_ATOM_value);
        } else {
            emitOperation(s, OP_get_loc);
            emitU16(s, functionDefinition->evalReturnValueIndex);
        }
        emitReturn(s, TRUE);
    } else {
        emitReturn(s, FALSE);
    }

    return 0;
}

static void jsParseInitialize(JSContext *context, JSParseState *s,
                          const char *input, size_t inputLength,
                          const char *filename)
{
    memset(s, 0, sizeof(*s));
    s->context = context;
    s->filename = filename;
    s->buf_start = s->buf_ptr = (const uint8_t *)input;
    s->buf_end = s->buf_ptr + inputLength;
    s->token.value = ' ';
    s->token.pointer = s->buf_ptr;

    s->getLineColCache.pointer = s->buf_start;
    s->getLineColCache.buf_start = s->buf_start;
    s->getLineColCache.line_num = 0;
    s->getLineColCache.colNumber = 0;
}

static JSValue JS_EvalFunctionInternal(JSContext *context, JSValue funObject,
                                       JSValueConst this_obj,
                                       JSVarRef **variableReferences, JSStackFrame *frame)
{
    JSValue ret_val;
    uint32_t tag;

    tag = funObject.tag();
    if (tag == JS_TAG_FUNCTION_BYTECODE) {
        funObject = jsClosure(context, funObject, variableReferences, frame, TRUE);
        if (JS_IsException(funObject))
            return JS_EXCEPTION;
        ret_val = JS_CallFree(context, funObject, this_obj, 0, NULL);
    } else if (tag == JS_TAG_MODULE) {
        JSModuleDef *m;
        m = (JSModuleDef *)funObject.asPointer();
        /* the module refcount should be >= 2 */
        context->FreeValue(funObject);
        if (jsCreateModuleFunction(context, m) < 0)
            goto fail;
        if (jsLinkModule(context, m) < 0)
            goto fail;
        ret_val = jsEvaluateModule(context, m);
        if (JS_IsException(ret_val)) {
        fail:
            return JS_EXCEPTION;
        }
    } else {
        context->FreeValue(funObject);
        ret_val = context->ThrowTypeError("bytecode function expected");
    }
    return ret_val;
}

JSValue JSContext::EvalFunction(JSValue funObject)
{
    JSContext *context = this;
    return JS_EvalFunctionInternal(context, funObject, context->globalObject, NULL, NULL);
}

/* 'input' must be zero terminated i.e. input[input_len] = '\0'. */
JSValue __JS_EvalInternal(JSContext *context, JSValueConst this_obj,
                                 const char *input, size_t inputLength,
                                 const char *filename, int flags, int scopeIndex)
{
    JSParseState s1, *s = &s1;
    int error, jsMode, evalType;
    JSValue funObject, ret_val;
    JSStackFrame *frame;
    JSVarRef **variableReferences;
    JSFunctionBytecode *b;
    JSFunctionDef *functionDefinition;
    JSModuleDef *m;

    jsParseInitialize(context, s, input, inputLength, filename);
    skipShebang(&s->buf_ptr, s->buf_end);

    evalType = flags & JS_EVAL_TYPE_MASK;
    m = NULL;
    if (evalType == JS_EVAL_TYPE_DIRECT) {
        JSObject *p;
        frame = context->runtime->currentStackFrame;
        assert(frame != NULL);
        assert(frame->currentFunction.tag() == JS_TAG_OBJECT);
        p = JS_VALUE_GET_OBJ(frame->currentFunction);
        assert(jsClassHasBytecode(p->class_id));
        b = p->u.func.functionBytecode;
        variableReferences = p->u.func.variableReferences;
        jsMode = b->jsMode;
    } else {
        frame = NULL;
        b = NULL;
        variableReferences = NULL;
        jsMode = 0;
        if (flags & JS_EVAL_FLAG_STRICT)
            jsMode |= JS_MODE_STRICT;
        if (evalType == JS_EVAL_TYPE_MODULE) {
            JSAtom module_name = context->NewAtom(CString::FromNul(filename, CSTRING_MAX_LEN));
            if (module_name == JS_ATOM_NULL)
                return JS_EXCEPTION;
            m = jsNewModuleDefinition(context, module_name);
            if (!m)
                return JS_EXCEPTION;
            jsMode |= JS_MODE_STRICT;
        }
    }
    functionDefinition = jsNewFunctionDefinition(context, NULL, TRUE, FALSE, filename,
                             s->buf_start, &s->getLineColCache);
    if (!functionDefinition)
        goto fail1;
    s->currentFunction = functionDefinition;
    functionDefinition->evalType = evalType;
    functionDefinition->hasThisBinding = (evalType != JS_EVAL_TYPE_DIRECT);
    if (evalType == JS_EVAL_TYPE_DIRECT) {
        functionDefinition->newTargetAllowed = b->newTargetAllowed;
        functionDefinition->superCallAllowed = b->superCallAllowed;
        functionDefinition->superAllowed = b->superAllowed;
        functionDefinition->argumentsAllowed = b->argumentsAllowed;
    } else {
        functionDefinition->newTargetAllowed = FALSE;
        functionDefinition->superCallAllowed = FALSE;
        functionDefinition->superAllowed = FALSE;
        functionDefinition->argumentsAllowed = TRUE;
    }
    functionDefinition->jsMode = jsMode;
    functionDefinition->func_name = context->DupAtom(JS_ATOM__eval_);
    if (b) {
        if (addClosureVariables(context, functionDefinition, b, scopeIndex))
            goto fail;
    }
    functionDefinition->module = m;
    if (m != NULL || (flags & JS_EVAL_FLAG_ASYNC)) {
        functionDefinition->inFunctionBody = TRUE;
        functionDefinition->functionKind = JS_FUNC_ASYNC;
    }
    s->isModule = (m != NULL);
    s->allowHtmlComments = !s->isModule;

    if (push_scope(s) < 0) /* body scope */
        goto fail;
    functionDefinition->bodyScope = functionDefinition->scopeLevel;

    error = jsParseProgram(s);
    jsFreeTypeAliases(s);
    for (int ni = 0; ni < s->nanosecondsCount; ni++) {
        context->FreeAtom(s->nanosecondsOwner[ni]);
        context->FreeAtom(s->nanosecondsMember[ni]);
    }
    s->nanosecondsCount = 0;
    if (error) {
    fail:
        freeToken(s, &s->token);
        jsFreeFunctionDefinition(context, functionDefinition);
        goto fail1;
    }

    if (m != NULL)
        m->hasTla = functionDefinition->hasAwait;

    /* create the function object and all the enclosed functions */
    funObject = jsCreateFunction(context, functionDefinition);
    if (JS_IsException(funObject))
        goto fail1;
    /* Could add a flag to avoid resolution if necessary */
    if (m) {
        m->functionObject = funObject;
        if (jsResolveModule(context, m) < 0)
            goto fail1;
        funObject = JS_NewModuleValue(context, m);
    }
    if (flags & JS_EVAL_FLAG_COMPILE_ONLY) {
        ret_val = funObject;
    } else {
        ret_val = JS_EvalFunctionInternal(context, funObject, this_obj, variableReferences, frame);
    }
    return ret_val;
 fail1:
    /* XXX: should free all the unresolved dependencies */
    if (m)
        context->FreeValue(JS_MKPTR(JS_TAG_MODULE, m));
    return JS_EXCEPTION;
}

/* the indirection is needed to make 'eval' optional */
static JSValue JS_EvalInternal(JSContext *context, JSValueConst this_obj,
                               const char *input, size_t inputLength,
                               const char *filename, int flags, int scopeIndex)
{
    BOOL backtraceBarrier = ((flags & JS_EVAL_FLAG_BACKTRACE_BARRIER) != 0);
    int savedJsMode = 0;
    JSValue returnValue;
    
    if (unlikely(!context->evalInternal)) {
        return context->ThrowTypeError("eval is not supported");
    }
    if (backtraceBarrier && context->runtime->currentStackFrame) {
        savedJsMode = context->runtime->currentStackFrame->jsMode;
        context->runtime->currentStackFrame->jsMode |= JS_MODE_BACKTRACE_BARRIER;
    }
    returnValue = context->evalInternal(context, this_obj, input, inputLength, filename,
                             flags, scopeIndex);
    if (backtraceBarrier && context->runtime->currentStackFrame)
        context->runtime->currentStackFrame->jsMode = savedJsMode;
    return returnValue;
}

JSValue JS_EvalObject(JSContext *context, JSValueConst this_obj,
                             JSValueConst value, int flags, int scopeIndex)
{
    JSValue returnValue;
    const char *str;
    size_t length;

    if (!JS_IsString(value))
        return context->DupValue(value);
    str = context->ToCStringLen(&length, value);
    if (!str)
        return JS_EXCEPTION;
    returnValue = JS_EvalInternal(context, this_obj, str, length, "<input>", flags, scopeIndex);
    context->FreeCString(str);
    return returnValue;
}

JSValue JSContext::EvalThis(JSValueConst this_obj, const char *input, size_t inputLength, const char *filename, int evalFlags)
{
    JSContext *context = this;
    int evalType = evalFlags & JS_EVAL_TYPE_MASK;
    JSValue returnValue;

    assert(evalType == JS_EVAL_TYPE_GLOBAL ||
           evalType == JS_EVAL_TYPE_MODULE);
    returnValue = JS_EvalInternal(context, this_obj, input, inputLength, filename,
                          evalFlags, -1);
    return returnValue;
}

JSValue JSContext::Eval(const char *input, size_t inputLength, const char *filename, int evalFlags)
{
    JSContext *context = this;
    return context->EvalThis(context->globalObject, input, inputLength, filename,
                       evalFlags);
}

int JSContext::ResolveModule(JSValueConst object)
{
    JSContext *context = this;
    if (object.tag() == JS_TAG_MODULE) {
        JSModuleDef *m = (JSModuleDef *)object.asPointer();
        if (jsResolveModule(context, m) < 0) {
            jsFreeModules(context, JSFreeModuleEnum::JS_FREE_MODULE_NOT_RESOLVED);
            return -1;
        }
    }
    return 0;
}
