/*
 * QuickJS Javascript Engine
 *
 * bytecode emission, scopes and variables
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

static BOOL jsIsLiveCode(JSParseState *s) {
    switch (getPreviousOpcode(s->currentFunction)) {
    case OP_tail_call:
    case OP_tail_call_method:
    case OP_return:
    case OP_return_undef:
    case OP_return_async:
    case OP_throw:
    case OP_throw_error:
    case OP_goto:
#if SHORT_OPCODES
    case OP_goto8:
    case OP_goto16:
#endif
    case OP_ret:
        return FALSE;
    default:
        return TRUE;
    }
}

/* the parser only remembers the last instruction (see get_prev_opcode): the
   operands that are read back are the atom, the scope and the label */
static void emitU8(JSParseState *s, uint8_t value)
{
    (void)s; (void)value;
}

static void emitU16(JSParseState *s, uint16_t value)
{
    /* only the first operand counts: the others belong to dropped instructions */
    if (s->currentFunction->lastNu16++ == 0)
        s->currentFunction->lastScope = value;
}

static void emitU32(JSParseState *s, uint32_t value)
{
    (void)s; (void)value;
}

static void emitSourcePosition(JSParseState *s, const uint8_t *sourcePointer)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    functionDefinition->lastOpcodeSourcePointer = sourcePointer;
}

static void jsFreeScratchAtoms(JSContext *context, JSFunctionDef *functionDefinition)
{
    while (functionDefinition->scratchNatoms > 0)
        context->FreeAtom(functionDefinition->scratchAtoms[--functionDefinition->scratchNatoms]);
}

/* the atoms of the last instructions are kept alive (the parser reads them
   back); the oldest ones are released when the list is full */
static JSAtom jsScratchAtom(JSContext *context, JSFunctionDef *functionDefinition, JSAtom name)
{
    int i;
    if (functionDefinition->scratchNatoms == 8) {
        for (i = 0; i < 4; i++)
            context->FreeAtom(functionDefinition->scratchAtoms[i]);
        for (i = 4; i < 8; i++)
            functionDefinition->scratchAtoms[i - 4] = functionDefinition->scratchAtoms[i];
        functionDefinition->scratchNatoms = 4;
    }
    functionDefinition->scratchAtoms[functionDefinition->scratchNatoms++] = context->DupAtom(name);
    return name;
}

/* the instruction takes the reference of 'name' (it is kept alive until the
   atoms of the last instructions are released) */
static void emitAtomOwned(JSParseState *s, JSAtom name);

static void emitOperation(JSParseState *s, uint8_t value)
{
    s->currentFunction->lastOperation = value;
    s->currentFunction->lastNu16 = 0;
    s->currentFunction->lastNatoms = 0;
}

/* an instruction nobody inspects: it only hides the previous one */
static void emitOther(JSParseState *s)
{
    s->currentFunction->lastOperation = -1;
}

static void emitAtomOwned(JSParseState *s, JSAtom name)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    int i;
    if (functionDefinition->scratchNatoms == 8) {
        for (i = 0; i < 4; i++)
            s->context->FreeAtom(functionDefinition->scratchAtoms[i]);
        for (i = 4; i < 8; i++)
            functionDefinition->scratchAtoms[i - 4] = functionDefinition->scratchAtoms[i];
        functionDefinition->scratchNatoms = 4;
    }
    functionDefinition->scratchAtoms[functionDefinition->scratchNatoms++] = name;
    if (functionDefinition->lastNatoms++ == 0)
        functionDefinition->lastAtom = name;
}

static void emitAtom(JSParseState *s, JSAtom name)
{
    JSAtom a = jsScratchAtom(s->context, s->currentFunction, name);
    if (s->currentFunction->lastNatoms++ == 0)
        s->currentFunction->lastAtom = a;
}

static int updateLabel(JSFunctionDef *s, int label, int delta)
{
    LabelSlot *ls;

    assert(label >= 0 && label < s->labelCount);
    ls = &s->labelSlots[label];
    ls->ref_count += delta;
    assert(ls->ref_count >= 0);
    return ls->ref_count;
}

static int newLabelFunctionDefinition(JSFunctionDef *functionDefinition)
{
    int label;
    LabelSlot *ls;

    if (jsExpandArray(functionDefinition->context, &functionDefinition->labelSlots,
                        &functionDefinition->labelSize, functionDefinition->labelCount + 1))
        return -1;
    label = functionDefinition->labelCount++;
    ls = &functionDefinition->labelSlots[label];
    ls->ref_count = 0;
    ls->position = -1;
    ls->pos2 = -1;
    ls->addr = -1;
    ls->firstReloc = NULL;
    return label;
}

static int newLabel(JSParseState *s)
{
    int label;
    label = newLabelFunctionDefinition(s->currentFunction);
    return label;
}

/* don't update the last opcode and don't emit line number info */
static void emitLabelRaw(JSParseState *s, int label)
{
    s->currentFunction->lastLabel = label;
    s->currentFunction->labelSlots[label].position = 0;
}

/* return the label ID offset */
static int emit_label(JSParseState *s, int label)
{
    if (label >= 0) {
        emitOperation(s, OP_label);
        s->currentFunction->lastLabel = label;
        s->currentFunction->labelSlots[label].position = 0;
        return 0;
    } else {
        return -1;
    }
}

/* return label or -1 if dead code */
static int emitGoto(JSParseState *s, int opcode, int label)
{
    if (jsIsLiveCode(s)) {
        if (label < 0) {
            label = newLabel(s);
            if (label < 0)
                return -1;
        }
        emitOperation(s, opcode);
        emitU32(s, label);
        s->currentFunction->labelSlots[label].ref_count++;
        return label;
    }
    return -1;
}

/* return the constant pool index. 'val' is not duplicated. */
static int constantPoolAdd(JSParseState *s, JSValue value)
{
    JSFunctionDef *functionDefinition = s->currentFunction;

    if (jsExpandArray(s->context, &functionDefinition->constantPool,
                        &functionDefinition->constantPoolSize, functionDefinition->constantPoolCount + 1)) {
        s->context->FreeValue(value);
        return -1;
    }
    functionDefinition->constantPool[functionDefinition->constantPoolCount++] = value;
    return functionDefinition->constantPoolCount - 1;
}

static __exception int emitPushConst(JSParseState *s, JSValueConst value,
                                       BOOL asAtom)
{
    int index;

    if (value.tag() == JS_TAG_STRING && asAtom) {
        JSAtom atom;
        /* warning: JS_NewAtomStr frees the string value */
        s->context->DupValue(value);
        atom = JS_NewAtomStr(s->context, JS_VALUE_GET_STRING(value));
        if (atom != JS_ATOM_NULL && !__JS_AtomIsTaggedInt(atom)) {
            emitOperation(s, OP_push_atom_value);
            s->context->FreeAtom(atom);
            return 0;
        }
    }

    index = constantPoolAdd(s, s->context->DupValue(value));
    if (index < 0)
        return -1;
    emitOperation(s, OP_push_const);
    emitU32(s, index);
    return 0;
}

/* return the variable index or -1 if not found,
   add ARGUMENT_VAR_OFFSET for argument variables */
static int findArgument(JSContext *context, JSFunctionDef *functionDefinition, JSAtom name)
{
    int i;
    for(i = functionDefinition->arg_count; i-- > 0;) {
        if (functionDefinition->arguments[i].var_name == name)
            return i | ARGUMENT_VAR_OFFSET;
    }
    return -1;
}

static int findVariable(JSContext *context, JSFunctionDef *functionDefinition, JSAtom name)
{
    int i;
    for(i = functionDefinition->variableCount; i-- > 0;) {
        if (functionDefinition->variables[i].var_name == name && functionDefinition->variables[i].scopeLevel == 0)
            return i;
    }
    return findArgument(context, functionDefinition, name);
}

/* find a variable declaration in a given scope */
static int findVariableInScope(JSContext *context, JSFunctionDef *functionDefinition,
                             JSAtom name, int scopeLevel)
{
    int scopeIndex;
    for(scopeIndex = functionDefinition->scopes[scopeLevel].first; scopeIndex >= 0;
        scopeIndex = functionDefinition->variables[scopeIndex].scopeNext) {
        if (functionDefinition->variables[scopeIndex].scopeLevel != scopeLevel)
            break;
        if (functionDefinition->variables[scopeIndex].var_name == name)
            return scopeIndex;
    }
    return -1;
}

/* return true if scope == parent_scope or if scope is a child of
   parent_scope */
static BOOL isChildScope(JSContext *context, JSFunctionDef *functionDefinition,
                           int scope, int parentScope)
{
    while (scope >= 0) {
        if (scope == parentScope)
            return TRUE;
        scope = functionDefinition->scopes[scope].parent;
    }
    return FALSE;
}

/* find a 'var' declaration in the same scope or a child scope */
static int findVariableInChildScope(JSContext *context, JSFunctionDef *functionDefinition,
                                   JSAtom name, int scopeLevel)
{
    int i;
    for(i = 0; i < functionDefinition->variableCount; i++) {
        JSVarDef *variableDefinition = &functionDefinition->variables[i];
        if (variableDefinition->var_name == name && variableDefinition->scopeLevel == 0) {
            if (isChildScope(context, functionDefinition, variableDefinition->scopeNext,
                               scopeLevel))
                return i;
        }
    }
    return -1;
}


static JSGlobalVar *findGlobalVariable(JSFunctionDef *functionDefinition, JSAtom name)
{
    int i;
    for(i = 0; i < functionDefinition->globalVariableCount; i++) {
        JSGlobalVar *hf = &functionDefinition->globalVariables[i];
        if (hf->var_name == name)
            return hf;
    }
    return NULL;

}

static JSGlobalVar *findLexicalGlobalVariable(JSFunctionDef *functionDefinition, JSAtom name)
{
    JSGlobalVar *hf = findGlobalVariable(functionDefinition, name);
    if (hf && hf->isLexical)
        return hf;
    else
        return NULL;
}

static int findLexicalDeclaration(JSContext *context, JSFunctionDef *functionDefinition, JSAtom name,
                             int scopeIndex, BOOL checkCatchVariable)
{
    while (scopeIndex >= 0) {
        JSVarDef *variableDefinition = &functionDefinition->variables[scopeIndex];
        if (variableDefinition->var_name == name &&
            (variableDefinition->isLexical || (variableDefinition->variableKind == JSVarKindEnum::JS_VAR_CATCH &&
                                checkCatchVariable)))
            return scopeIndex;
        scopeIndex = variableDefinition->scopeNext;
    }

    if (functionDefinition->isEval && functionDefinition->evalType == JS_EVAL_TYPE_GLOBAL) {
        if (findLexicalGlobalVariable(functionDefinition, name))
            return GLOBAL_VAR_OFFSET;
    }
    return -1;
}

static int push_scope(JSParseState *s)
{
    if (s->currentFunction) {
        JSFunctionDef *functionDefinition = s->currentFunction;
        int scope = functionDefinition->scopeCount;
        if (scope >= JS_MAX_SCOPES) {
            s->context->ThrowSyntaxError("too many scopes");
            return -1;
        }
        if (jsExpandArrayStatic(s->context, &functionDefinition->scopes, &functionDefinition->scopeSize, scope + 1,
                                   functionDefinition->definitionScopeArray)) {
            return -1;
        }
        functionDefinition->scopeCount++;
        functionDefinition->scopes[scope].parent = functionDefinition->scopeLevel;
        functionDefinition->scopes[scope].first = functionDefinition->scopeFirst;
        emitOperation(s, OP_enter_scope);
        emitU16(s, scope);
        return functionDefinition->scopeLevel = scope;
    }
    return 0;
}

static int getFirstLexicalVariable(JSFunctionDef *functionDefinition, int scope)
{
    while (scope >= 0) {
        int scopeIndex = functionDefinition->scopes[scope].first;
        if (scopeIndex >= 0)
            return scopeIndex;
        scope = functionDefinition->scopes[scope].parent;
    }
    return -1;
}

static void pop_scope(JSParseState *s) {
    if (s->currentFunction) {
        /* disable scoped variables */
        JSFunctionDef *functionDefinition = s->currentFunction;
        int scope = functionDefinition->scopeLevel;
        emitOperation(s, OP_leave_scope);
        emitU16(s, scope);
        functionDefinition->scopeLevel = functionDefinition->scopes[scope].parent;
        functionDefinition->scopeFirst = getFirstLexicalVariable(functionDefinition, functionDefinition->scopeLevel);
    }
}

static void closeScopes(JSParseState *s, int scope, int scopeStop)
{
    while (scope > scopeStop) {
        emitOperation(s, OP_leave_scope);
        emitU16(s, scope);
        scope = s->currentFunction->scopes[scope].parent;
    }
}

/* return the variable index or -1 if error */
static int addVariable(JSContext *context, JSFunctionDef *functionDefinition, JSAtom name)
{
    JSVarDef *variableDefinition;

    /* the local variable indexes are currently stored on 16 bits */
    if (functionDefinition->variableCount >= JS_MAX_LOCAL_VARS) {
        context->ThrowSyntaxError("too many local variables");
        return -1;
    }
    if (jsExpandArray(context, &functionDefinition->variables,
                        &functionDefinition->var_size, functionDefinition->variableCount + 1))
        return -1;
    variableDefinition = &functionDefinition->variables[functionDefinition->variableCount++];
    memset(variableDefinition, 0, sizeof(*variableDefinition));
    variableDefinition->var_name = context->DupAtom(name);
    variableDefinition->functionPoolIndex = -1;
    return functionDefinition->variableCount - 1;
}

static int addScopeVariable(JSContext *context, JSFunctionDef *functionDefinition, JSAtom name,
                         JSVarKindEnum variableKind)
{
    int index = addVariable(context, functionDefinition, name);
    if (index >= 0) {
        JSVarDef *variableDefinition = &functionDefinition->variables[index];
        variableDefinition->variableKind = variableKind;
        variableDefinition->scopeLevel = functionDefinition->scopeLevel;
        variableDefinition->scopeNext = functionDefinition->scopeFirst;
        functionDefinition->scopes[functionDefinition->scopeLevel].first = index;
        functionDefinition->scopeFirst = index;
    }
    return index;
}

static int addFunctionVariable(JSContext *context, JSFunctionDef *functionDefinition, JSAtom name)
{
    int index = functionDefinition->functionVariableIndex;
    if (index < 0 && (index = addVariable(context, functionDefinition, name)) >= 0) {
        functionDefinition->functionVariableIndex = index;
        functionDefinition->variables[index].variableKind = JSVarKindEnum::JS_VAR_FUNCTION_NAME;
        if (functionDefinition->jsMode & JS_MODE_STRICT)
            functionDefinition->variables[index].is_const = TRUE;
    }
    return index;
}

static int addArgumentsVariable(JSContext *context, JSFunctionDef *functionDefinition)
{
    int index = functionDefinition->argumentsVariableIndex;
    if (index < 0 && (index = addVariable(context, functionDefinition, JS_ATOM_arguments)) >= 0) {
        functionDefinition->argumentsVariableIndex = index;
    }
    return index;
}

/* add an argument definition in the argument scope. Only needed when
   "eval()" may be called in the argument scope. Return 0 if OK. */
static int addArgumentsArgument(JSContext *context, JSFunctionDef *functionDefinition)
{
    int index;
    if (functionDefinition->argumentsArgumentIndex < 0) {
        index = findVariableInScope(context, functionDefinition, JS_ATOM_arguments, ARG_SCOPE_INDEX);
        if (index < 0) {
            /* XXX: the scope links are not fully updated. May be an
               issue if there are child scopes of the argument
               scope */
            index = addVariable(context, functionDefinition, JS_ATOM_arguments);
            if (index < 0)
                return -1;
            functionDefinition->variables[index].scopeNext = functionDefinition->scopes[ARG_SCOPE_INDEX].first;
            functionDefinition->scopes[ARG_SCOPE_INDEX].first = index;
            functionDefinition->variables[index].scopeLevel = ARG_SCOPE_INDEX;
            functionDefinition->variables[index].isLexical = TRUE;

            functionDefinition->argumentsArgumentIndex = index;
        }
    }
    return 0;
}

static int addArgument(JSContext *context, JSFunctionDef *functionDefinition, JSAtom name)
{
    JSVarDef *variableDefinition;

    /* the local variable indexes are currently stored on 16 bits */
    if (functionDefinition->arg_count >= JS_MAX_LOCAL_VARS) {
        context->ThrowSyntaxError("too many arguments");
        return -1;
    }
    if (jsExpandArray(context, &functionDefinition->arguments, &functionDefinition->arg_size, functionDefinition->arg_count + 1))
        return -1;
    variableDefinition = &functionDefinition->arguments[functionDefinition->arg_count++];
    memset(variableDefinition, 0, sizeof(*variableDefinition));
    variableDefinition->var_name = context->DupAtom(name);
    variableDefinition->functionPoolIndex = -1;
    return functionDefinition->arg_count - 1;
}

/* add a global variable definition */
static JSGlobalVar *addGlobalVariable(JSContext *context, JSFunctionDef *s,
                                     JSAtom name)
{
    JSGlobalVar *hf;

    if (jsExpandArray(context, &s->globalVariables,
                        &s->globalVariableSize, s->globalVariableCount + 1))
        return NULL;
    hf = &s->globalVariables[s->globalVariableCount++];
    hf->constantPoolIndex = -1;
    hf->forceInitialize = FALSE;
    hf->isLexical = FALSE;
    hf->is_const = FALSE;
    hf->scopeLevel = s->scopeLevel;
    hf->var_name = context->DupAtom(name);
    return hf;
}

enum class JSVarDefEnum {
    JS_VAR_DEF_WITH,
    JS_VAR_DEF_LET,
    JS_VAR_DEF_CONST,
    JS_VAR_DEF_FUNCTION_DECL, /* function declaration */
    JS_VAR_DEF_NEW_FUNCTION_DECL, /* async/generator function declaration */
    JS_VAR_DEF_CATCH,
    JS_VAR_DEF_VAR,
    JS_VAR_DEF_USING,
};

static int defineVariable(JSParseState *s, JSFunctionDef *functionDefinition, JSAtom name,
                      JSVarDefEnum variableDefinitionType)
{
    JSContext *context = s->context;
    JSVarDef *variableDefinition;
    int index;

    switch (variableDefinitionType) {
    case JSVarDefEnum::JS_VAR_DEF_WITH:
        index = addScopeVariable(context, functionDefinition, name, JSVarKindEnum::JS_VAR_NORMAL);
        break;

    case JSVarDefEnum::JS_VAR_DEF_LET:
    case JSVarDefEnum::JS_VAR_DEF_CONST:
    case JSVarDefEnum::JS_VAR_DEF_USING:
    case JSVarDefEnum::JS_VAR_DEF_FUNCTION_DECL:
    case JSVarDefEnum::JS_VAR_DEF_NEW_FUNCTION_DECL:
        index = findLexicalDeclaration(context, functionDefinition, name, functionDefinition->scopeFirst, TRUE);
        if (index >= 0) {
            if (index < GLOBAL_VAR_OFFSET) {
                if (functionDefinition->variables[index].scopeLevel == functionDefinition->scopeLevel) {
                    /* same scope: in non strict mode, functions
                       can be redefined (annex B.3.3.4). */
                    if (!(!(functionDefinition->jsMode & JS_MODE_STRICT) &&
                          variableDefinitionType == JSVarDefEnum::JS_VAR_DEF_FUNCTION_DECL &&
                          functionDefinition->variables[index].variableKind == JSVarKindEnum::JS_VAR_FUNCTION_DECL)) {
                        goto redefLexerError;
                    }
                } else if (functionDefinition->variables[index].variableKind == JSVarKindEnum::JS_VAR_CATCH && (functionDefinition->variables[index].scopeLevel + 2) == functionDefinition->scopeLevel) {
                    goto redefLexerError;
                }
            } else {
                if (functionDefinition->scopeLevel == functionDefinition->bodyScope) {
                redefLexerError:
                    /* redefining a scoped var in the same scope: error */
                    return jsParseError(s, "invalid redefinition of lexical identifier");
                }
            }
        }
        if (variableDefinitionType != JSVarDefEnum::JS_VAR_DEF_FUNCTION_DECL &&
            variableDefinitionType != JSVarDefEnum::JS_VAR_DEF_NEW_FUNCTION_DECL &&
            functionDefinition->scopeLevel == functionDefinition->bodyScope &&
            findArgument(context, functionDefinition, name) >= 0) {
            /* lexical variable redefines a parameter name */
            return jsParseError(s, "invalid redefinition of parameter name");
        }

        if (findVariableInChildScope(context, functionDefinition, name, functionDefinition->scopeLevel) >= 0) {
            return jsParseError(s, "invalid redefinition of a variable");
        }

        if (functionDefinition->is_global_var) {
            JSGlobalVar *hf;
            hf = findGlobalVariable(functionDefinition, name);
            if (hf && isChildScope(context, functionDefinition, hf->scopeLevel,
                                     functionDefinition->scopeLevel)) {
                return jsParseError(s, "invalid redefinition of global identifier");
            }
        }

        if (functionDefinition->isEval &&
            (functionDefinition->evalType == JS_EVAL_TYPE_GLOBAL ||
             functionDefinition->evalType == JS_EVAL_TYPE_MODULE) &&
            functionDefinition->scopeLevel == functionDefinition->bodyScope &&
            variableDefinitionType != JSVarDefEnum::JS_VAR_DEF_USING) {
            JSGlobalVar *hf;
            /* XXX: 'using' variables are currently not exported in modules */
            hf = addGlobalVariable(s->context, functionDefinition, name);
            if (!hf)
                return -1;
            hf->isLexical = TRUE;
            hf->is_const = (variableDefinitionType == JSVarDefEnum::JS_VAR_DEF_CONST);
            index = GLOBAL_VAR_OFFSET;
        } else {
            JSVarKindEnum variableKind;
            if (variableDefinitionType == JSVarDefEnum::JS_VAR_DEF_FUNCTION_DECL)
                variableKind = JSVarKindEnum::JS_VAR_FUNCTION_DECL;
            else if (variableDefinitionType == JSVarDefEnum::JS_VAR_DEF_NEW_FUNCTION_DECL)
                variableKind = JSVarKindEnum::JS_VAR_NEW_FUNCTION_DECL;
            else if (variableDefinitionType == JSVarDefEnum::JS_VAR_DEF_USING)
                variableKind = JSVarKindEnum::JS_VAR_USING;
            else
                variableKind = JSVarKindEnum::JS_VAR_NORMAL;
            index = addScopeVariable(context, functionDefinition, name, variableKind);
            if (index >= 0) {
                variableDefinition = &functionDefinition->variables[index];
                variableDefinition->isLexical = 1;
                variableDefinition->is_const = (variableDefinitionType == JSVarDefEnum::JS_VAR_DEF_CONST ||
                                variableDefinitionType == JSVarDefEnum::JS_VAR_DEF_USING);
            }
        }
        break;

    case JSVarDefEnum::JS_VAR_DEF_CATCH:
        index = addScopeVariable(context, functionDefinition, name, JSVarKindEnum::JS_VAR_CATCH);
        break;

    case JSVarDefEnum::JS_VAR_DEF_VAR:
        if (findLexicalDeclaration(context, functionDefinition, name, functionDefinition->scopeFirst,
                              FALSE) >= 0) {
       invalidLexicalRedefinition:
            /* error to redefine a var that inside a lexical scope */
            return jsParseError(s, "invalid redefinition of lexical identifier");
        }
        if (functionDefinition->is_global_var) {
            JSGlobalVar *hf;
            hf = findGlobalVariable(functionDefinition, name);
            if (hf && hf->isLexical && hf->scopeLevel == functionDefinition->scopeLevel &&
                functionDefinition->evalType == JS_EVAL_TYPE_MODULE) {
                goto invalidLexicalRedefinition;
            }
            hf = addGlobalVariable(s->context, functionDefinition, name);
            if (!hf)
                return -1;
            index = GLOBAL_VAR_OFFSET;
        } else {
            /* if the variable already exists, don't add it again  */
            index = findVariable(context, functionDefinition, name);
            if (index >= 0)
                break;
            index = addVariable(context, functionDefinition, name);
            if (index >= 0) {
                if (name == JS_ATOM_arguments && functionDefinition->hasArgumentsBinding)
                    functionDefinition->argumentsVariableIndex = index;
                functionDefinition->variables[index].scopeNext = functionDefinition->scopeLevel;
            }
        }
        break;
    default:
        context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "define_var: unhandled var_def_type");
        index = -1;
        break;
    }
    return index;
}

/* add a private field variable in the current scope */
static int addPrivateClassField(JSParseState *s, JSFunctionDef *functionDefinition,
                                   JSAtom name, JSVarKindEnum variableKind, BOOL isStatic)
{
    JSContext *context = s->context;
    JSVarDef *variableDefinition;
    int index;

    index = addScopeVariable(context, functionDefinition, name, variableKind);
    if (index < 0)
        return index;
    variableDefinition = &functionDefinition->variables[index];
    variableDefinition->isLexical = 1;
    variableDefinition->is_const = 1;
    variableDefinition->isStaticPrivate = isStatic;
    return index;
}

static __exception int jsParseExpression(JSParseState *s);
static __exception int jsParseFunctionDeclaration(JSParseState *s,
                                              JSParseFunctionEnum func_type,
                                              JSFunctionKindEnum functionKind,
                                              JSAtom func_name, const uint8_t *pointer);
static JSFunctionDef *jsParseFunctionClassFieldsInitialize(JSParseState *s);
static __exception int jsParseFunctionDecl2(JSParseState *s,
                                               JSParseFunctionEnum func_type,
                                               JSFunctionKindEnum functionKind,
                                               JSAtom func_name,
                                               const uint8_t *pointer,
                                               JSParseExportEnum exportFlag,
                                               JSFunctionDef **pfd);
static __exception int jsParseAssignExpr2(JSParseState *s, int parseFlags);
static __exception int jsParseAssignExpression(JSParseState *s);
static __exception int jsParseUnary(JSParseState *s, int parseFlags);
static void pushBreakEntry(JSFunctionDef *functionDefinition, BlockEnv *be,
                             JSAtom labelName,
                             int labelBreak, int labelCont,
                             int dropCount);
static void popBreakEntry(JSParseState *s);
static JSExportEntry *addExportEntry(JSParseState *s, JSModuleDef *m,
                                       JSAtom local_name, JSAtom export_name,
                                       JSExportTypeEnum exportType);
