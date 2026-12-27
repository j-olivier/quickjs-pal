/*
 * QuickJS Javascript Engine
 *
 * variable, label and stack resolution
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

static int addClosureVariable(JSContext *context, JSFunctionDef *s,
                           JSClosureTypeEnum closureType,
                           int variableIndex, JSAtom var_name,
                           BOOL is_const, BOOL isLexical,
                           JSVarKindEnum variableKind)
{
    JSClosureVar *closureVariableEntry;

    /* the closure variable indexes are currently stored on 16 bits */
    if (s->closureVariableCount >= JS_MAX_LOCAL_VARS) {
        context->ThrowSyntaxError("too many closure variables");
        return -1;
    }

    if (jsExpandArray(context, &s->closureVariable,
                        &s->closureVariableSize, s->closureVariableCount + 1))
        return -1;
    closureVariableEntry = &s->closureVariable[s->closureVariableCount++];
    closureVariableEntry->closureType = closureType;
    closureVariableEntry->is_const = is_const;
    closureVariableEntry->isLexical = isLexical;
    closureVariableEntry->variableKind = variableKind;
    closureVariableEntry->variableIndex = variableIndex;
    closureVariableEntry->var_name = context->DupAtom(var_name);
    return s->closureVariableCount - 1;
}

static int findClosureVariable(JSContext *context, JSFunctionDef *s,
                            JSAtom var_name)
{
    int i;
    for(i = 0; i < s->closureVariableCount; i++) {
        JSClosureVar *closureVariableEntry = &s->closureVariable[i];
        if (closureVariableEntry->var_name == var_name)
            return i;
    }
    return -1;
}

/* 'fd' must be a parent of 's'. Create in 's' a closure referencing
   another one in 'fd' */
static int getClosureVariable(JSContext *context, JSFunctionDef *s,
                           JSFunctionDef *functionDefinition, JSClosureTypeEnum closureType,
                           int variableIndex, JSAtom var_name,
                           BOOL is_const, BOOL isLexical,
                           JSVarKindEnum variableKind)
{
    int i;

    if (functionDefinition != s->parent) {
        variableIndex = getClosureVariable(context, s->parent, functionDefinition, closureType,
                                  variableIndex, var_name,
                                  is_const, isLexical, (JSVarKindEnum)variableKind);
        if (variableIndex < 0)
            return -1;
        if (closureType != JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF)
            closureType = JSClosureTypeEnum::JS_CLOSURE_REF;
    }
    for(i = 0; i < s->closureVariableCount; i++) {
        JSClosureVar *closureVariableEntry = &s->closureVariable[i];
        if (closureVariableEntry->variableIndex == variableIndex && closureVariableEntry->closureType == closureType)
            return i;
    }
    return addClosureVariable(context, s, closureType, variableIndex, var_name,
                           is_const, isLexical, variableKind);
}

static int getWithScopeOpcode(int op)
{
    if (op == OP_scope_get_var_undef)
        return OP_with_get_var;
    else
        return OP_with_get_var + (op - OP_scope_get_var);
}

static int addVariableThis(JSContext *context, JSFunctionDef *functionDefinition)
{
    int index;
    index = addVariable(context, functionDefinition, JS_ATOM_this);
    if (index >= 0 && functionDefinition->isDerivedClassConstructor) {
        JSVarDef *variableDefinition = &functionDefinition->variables[index];
        /* XXX: should have is_this flag or var type */
        variableDefinition->isLexical = 1; /* used to trigger 'uninitialized' checks
                               in a derived class constructor */
    }
    return index;
}

/* return >= 0 if the binding was resolved, -1 if the binding was not
   resolved or -2 if error */
static int resolvePseudoVariable(JSContext *context, JSFunctionDef *s,
                               JSAtom var_name)
{
    int variableIndex;

    if (!s->hasThisBinding)
        return -1;
    switch(var_name) {
    case JS_ATOM_home_object:
        /* 'home_object' pseudo variable */
        if (s->homeObjectVariableIndex < 0) {
            s->homeObjectVariableIndex = addVariable(context, s, var_name);
            if (s->homeObjectVariableIndex < 0)
                return -2;
        }
        variableIndex = s->homeObjectVariableIndex;
        break;
    case JS_ATOM_this_active_func:
        /* 'this.active_func' pseudo variable */
        if (s->thisActiveFunctionVariableIndex < 0) {
            s->thisActiveFunctionVariableIndex = addVariable(context, s, var_name);
            if (s->thisActiveFunctionVariableIndex < 0)
                return -2;
        }
        variableIndex = s->thisActiveFunctionVariableIndex;
        break;
    case JS_ATOM_new_target:
        /* 'new.target' pseudo variable */
        if (s->newTargetVariableIndex < 0) {
            s->newTargetVariableIndex = addVariable(context, s, var_name);
            if (s->newTargetVariableIndex < 0)
                return -2;
        }
        variableIndex = s->newTargetVariableIndex;
        break;
    case JS_ATOM_this:
        /* 'this' pseudo variable */
        if (s->thisVariableIndex < 0) {
            s->thisVariableIndex = addVariableThis(context, s);
            if (s->thisVariableIndex < 0)
                return -2;
        }
        variableIndex = s->thisVariableIndex;
        break;
    default:
        variableIndex = -1;
        break;
    }
    return variableIndex;
}

/* test if 'var_name' is in the variable object on the stack. If is it
   the case, handle it and jump to 'label_done' */
static void variableObjectTest(JSContext *context, JSFunctionDef *s,
                            JSAtom var_name, int op, DynBuf *byteCode,
                            int *plabelDone, BOOL isWith)
{
    rsOperation(byteCode, getWithScopeOpcode(op));
    rsAtom(byteCode, var_name);
    if (*plabelDone < 0) {
        *plabelDone = newLabelFunctionDefinition(s);
        if (*plabelDone < 0) {
            dynamicBufferSetError(byteCode);
            return;
        }
    }
    rsLabel(byteCode, *plabelDone);
    rsFlag(byteCode, isWith);
    updateLabel(s, *plabelDone, 1);
    s->jumpSize++;
}

static inline __exception int captureVariable(JSFunctionDef *s, JSVarDef *variableDefinition)
{
    if (!variableDefinition->isCaptured) {
        /* the variable reference indexes are currently stored on 16 bits */
        if (unlikely(s->variableReferenceCount >= JS_MAX_LOCAL_VARS)) {
            s->context->ThrowSyntaxError("too variable references");
            return -1;
        }
        variableDefinition->isCaptured = 1;
        variableDefinition->variableReferenceIndex = s->variableReferenceCount++;
    }
    return 0;
}

/* return the position of the next opcode or -1 if error */
static int resolveScopeVariable(JSContext *context, JSFunctionDef *s,
                             JSAtom var_name, int scopeLevel, int op,
                             DynBuf *byteCode, Span<uint8_t> byteCodeBuffer,
                             LabelSlot *ls, int positionNext)
{
    int index, variableIndex, isPut;
    int labelDone;
    JSFunctionDef *functionDefinition;
    JSVarDef *variableDefinition;
    BOOL isPseudoVariable, isArgumentScope;

    labelDone = -1;

    /* XXX: could be simpler to use a specific function to
       resolve the pseudo variables */
    isPseudoVariable = (var_name == JS_ATOM_home_object ||
                     var_name == JS_ATOM_this_active_func ||
                     var_name == JS_ATOM_new_target ||
                     var_name == JS_ATOM_this);

    /* resolve local scoped variables */
    variableIndex = -1;
    for (index = s->scopes[scopeLevel].first; index >= 0;) {
        variableDefinition = &s->variables[index];
        if (variableDefinition->var_name == var_name) {
            if (op == OP_scope_put_var || op == OP_scope_make_ref) {
                if (variableDefinition->is_const) {
                    rsOperation(byteCode, OP_throw_error);
                    rsAtom(byteCode, var_name);
                    rsFlag(byteCode, JS_THROW_VAR_RO);
                    goto done;
                }
            }
            variableIndex = index;
            break;
        } else
        if (variableDefinition->var_name == JS_ATOM__with_ && !isPseudoVariable) {
            rsOperation(byteCode, OP_get_loc);
            rsIndex(byteCode, index);
            variableObjectTest(context, s, var_name, op, byteCode, &labelDone, 1);
        }
        index = variableDefinition->scopeNext;
    }
    isArgumentScope = (index == ARG_SCOPE_END);
    if (variableIndex < 0) {
        /* argument scope: variables are not visible but pseudo
           variables are visible */
        if (!isArgumentScope) {
            variableIndex = findVariable(context, s, var_name);
        }

        if (variableIndex < 0 && isPseudoVariable) {
            variableIndex = resolvePseudoVariable(context, s, var_name);
            if (variableIndex == -2)
                return -1;
        }

        if (variableIndex < 0 && var_name == JS_ATOM_arguments &&
            s->hasArgumentsBinding) {
            /* 'arguments' pseudo variable */
            variableIndex = addArgumentsVariable(context, s);
            if (variableIndex < 0)
                return -1;
        }
        if (variableIndex < 0 && s->isFunctionExpression && var_name == s->func_name) {
            /* add a new variable with the function name */
            variableIndex = addFunctionVariable(context, s, var_name);
            if (variableIndex < 0)
                return -1;
        }
    }
    if (variableIndex >= 0) {
        if ((op == OP_scope_put_var || op == OP_scope_make_ref) &&
            !(variableIndex & ARGUMENT_VAR_OFFSET) &&
            s->variables[variableIndex].is_const) {
            /* only happens when assigning a function expression name
               in strict mode */
            rsOperation(byteCode, OP_throw_error);
            rsAtom(byteCode, var_name);
            rsFlag(byteCode, JS_THROW_VAR_RO);
            goto done;
        }
        /* OP_scope_put_var_init is only used to initialize a
           lexical variable, so it is never used in a with or var object. It
           can be used with a closure (module global variable case). */
        if (op == OP_scope_make_ref &&
            ((variableIndex & ARGUMENT_VAR_OFFSET) ?
             s->arguments[variableIndex - ARGUMENT_VAR_OFFSET].var_type :
             s->variables[variableIndex].var_type) != JSStaticType::JS_TYPE_NONE) {
            context->ThrowSyntaxError("a typed variable cannot be accessed by reference");
            return -1;
        }
        switch (op) {
        case OP_scope_make_ref:
            if (!(variableIndex & ARGUMENT_VAR_OFFSET) &&
                s->variables[variableIndex].variableKind == JSVarKindEnum::JS_VAR_FUNCTION_NAME) {
                /* Create a dummy object reference for the func_var */
                rsOperation(byteCode, OP_object);
                rsOperation(byteCode, OP_get_loc);
                rsIndex(byteCode, variableIndex);
                rsOperation(byteCode, OP_define_field);
                rsAtom(byteCode, var_name);
                rsOperation(byteCode, OP_push_atom_value);
                rsAtom(byteCode, var_name);
            } else {
                /* Create a dummy object with a named slot that is
                   a reference to the local variable */
                if (variableIndex & ARGUMENT_VAR_OFFSET) {
                    if (captureVariable(s, &s->arguments[variableIndex - ARGUMENT_VAR_OFFSET]))
                        return -1;
                    rsOperation(byteCode, OP_make_arg_ref);
                    rsAtom(byteCode, var_name);
                    rsIndex(byteCode, variableIndex - ARGUMENT_VAR_OFFSET);
                } else {
                    if (captureVariable(s, &s->variables[variableIndex]))
                        return -1;
                    rsOperation(byteCode, OP_make_loc_ref);
                    rsAtom(byteCode, var_name);
                    rsIndex(byteCode, variableIndex);
                }
            }
            break;
        case OP_scope_put_var:
            if (!(variableIndex & ARGUMENT_VAR_OFFSET) &&
                s->variables[variableIndex].variableKind == JSVarKindEnum::JS_VAR_FUNCTION_NAME) {
                /* in non strict mode, modifying the function name is ignored */
                rsOperation(byteCode, OP_drop);
                goto done;
            }
            goto localScopeVariable;
        case OP_scope_get_ref:
            rsOperation(byteCode, OP_undefined);
            goto localScopeVariable;
        case OP_scope_get_var_checkthis:
        case OP_scope_get_var_undef:
        case OP_scope_get_var:
        case OP_scope_put_var_init:
        localScopeVariable:
            isPut = (op == OP_scope_put_var || op == OP_scope_put_var_init);
            if (isPut) {
                /* typed variable ("use types"): check the stored value */
                JSStaticType vtype = (variableIndex & ARGUMENT_VAR_OFFSET) ?
                    s->arguments[variableIndex - ARGUMENT_VAR_OFFSET].var_type :
                    s->variables[variableIndex].var_type;
                if (vtype != JSStaticType::JS_TYPE_NONE)
                    tpPutCheck(byteCode, vtype);
            }
            if (variableIndex & ARGUMENT_VAR_OFFSET) {
                rsOperation(byteCode, OP_get_arg + isPut);
                rsIndex(byteCode, variableIndex - ARGUMENT_VAR_OFFSET);
            } else {
                if (isPut) {
                    if (s->variables[variableIndex].isLexical) {
                        if (op == OP_scope_put_var_init) {
                            /* 'this' can only be initialized once */
                            if (var_name == JS_ATOM_this)
                                rsOperation(byteCode, OP_put_loc_check_init);
                            else
                                rsOperation(byteCode, OP_put_loc);
                        } else {
                            rsOperation(byteCode, OP_put_loc_check);
                        }
                    } else {
                        rsOperation(byteCode, OP_put_loc);
                    }
                } else {
                    if (s->variables[variableIndex].isLexical) {
                        if (op == OP_scope_get_var_checkthis) {
                            /* only used for 'this' return in derived class constructors */
                            rsOperation(byteCode, OP_get_loc_checkthis);
                        } else {
                            rsOperation(byteCode, OP_get_loc_check);
                        }
                    } else {
                        rsOperation(byteCode, OP_get_loc);
                    }
                }
                rsIndex(byteCode, variableIndex);
            }
            break;
        case OP_scope_delete_var:
            rsOperation(byteCode, OP_push_false);
            break;
        }
        goto done;
    }
    /* check eval object */
    if (!isArgumentScope && s->variableObjectIndex >= 0 && !isPseudoVariable) {
        rsOperation(byteCode, OP_get_loc);
        rsIndex(byteCode, s->variableObjectIndex);
        variableObjectTest(context, s, var_name, op, byteCode, &labelDone, 0);
    }
    /* check eval object in argument scope */
    if (s->argumentVariableObjectIndex >= 0 && !isPseudoVariable) {
        rsOperation(byteCode, OP_get_loc);
        rsIndex(byteCode, s->argumentVariableObjectIndex);
        variableObjectTest(context, s, var_name, op, byteCode, &labelDone, 0);
    }

    /* check parent scopes */
    for (functionDefinition = s; functionDefinition->parent;) {
        scopeLevel = functionDefinition->parentScopeLevel;
        functionDefinition = functionDefinition->parent;
        for (index = functionDefinition->scopes[scopeLevel].first; index >= 0;) {
            variableDefinition = &functionDefinition->variables[index];
            if (variableDefinition->var_name == var_name) {
                if (op == OP_scope_put_var || op == OP_scope_make_ref) {
                    if (variableDefinition->is_const) {
                        rsOperation(byteCode, OP_throw_error);
                        rsAtom(byteCode, var_name);
                        rsFlag(byteCode, JS_THROW_VAR_RO);
                        goto done;
                    }
                }
                variableIndex = index;
                break;
            } else if (variableDefinition->var_name == JS_ATOM__with_ && !isPseudoVariable) {
                if (captureVariable(functionDefinition, variableDefinition))
                    return -1;
                index = getClosureVariable(context, s, functionDefinition, JSClosureTypeEnum::JS_CLOSURE_LOCAL, index, variableDefinition->var_name, FALSE, FALSE, JSVarKindEnum::JS_VAR_NORMAL);
                if (index >= 0) {
                    rsOperation(byteCode, OP_get_var_ref);
                    rsIndex(byteCode, index);
                    variableObjectTest(context, s, var_name, op, byteCode, &labelDone, 1);
                }
            }
            index = variableDefinition->scopeNext;
        }
        isArgumentScope = (index == ARG_SCOPE_END);
        if (variableIndex >= 0)
            break;

        if (!isArgumentScope) {
            variableIndex = findVariable(context, functionDefinition, var_name);
            if (variableIndex >= 0)
                break;
        }
        if (isPseudoVariable) {
            variableIndex = resolvePseudoVariable(context, functionDefinition, var_name);
            if (variableIndex == -2)
                return -1;
            if (variableIndex >= 0)
                break;
        }
        if (var_name == JS_ATOM_arguments && functionDefinition->hasArgumentsBinding) {
            variableIndex = addArgumentsVariable(context, functionDefinition);
            if (variableIndex < 0)
                return -1;
            break;
        }
        if (functionDefinition->isFunctionExpression && functionDefinition->func_name == var_name) {
            /* add a new variable with the function name */
            variableIndex = addFunctionVariable(context, functionDefinition, var_name);
            if (variableIndex < 0)
                return -1;
            break;
        }

        /* check eval object */
        if (!isArgumentScope && functionDefinition->variableObjectIndex >= 0 && !isPseudoVariable) {
            variableDefinition = &functionDefinition->variables[functionDefinition->variableObjectIndex];
            if (captureVariable(functionDefinition, variableDefinition))
                return -1;
            index = getClosureVariable(context, s, functionDefinition, JSClosureTypeEnum::JS_CLOSURE_LOCAL,
                                  functionDefinition->variableObjectIndex, variableDefinition->var_name,
                                  FALSE, FALSE, JSVarKindEnum::JS_VAR_NORMAL);
            rsOperation(byteCode, OP_get_var_ref);
            rsIndex(byteCode, index);
            variableObjectTest(context, s, var_name, op, byteCode, &labelDone, 0);
        }

        /* check eval object in argument scope */
        if (functionDefinition->argumentVariableObjectIndex >= 0 && !isPseudoVariable) {
            variableDefinition = &functionDefinition->variables[functionDefinition->argumentVariableObjectIndex];
            if (captureVariable(functionDefinition, variableDefinition))
                return -1;
            index = getClosureVariable(context, s, functionDefinition, JSClosureTypeEnum::JS_CLOSURE_LOCAL,
                                  functionDefinition->argumentVariableObjectIndex, variableDefinition->var_name,
                                  FALSE, FALSE, JSVarKindEnum::JS_VAR_NORMAL);
            rsOperation(byteCode, OP_get_var_ref);
            rsIndex(byteCode, index);
            variableObjectTest(context, s, var_name, op, byteCode, &labelDone, 0);
        }

        if (functionDefinition->isEval)
            break; /* it it necessarily the top level function */
    }

    /* check direct eval scope (in the closure of the eval function
       which is necessarily at the top level) */
    if (!functionDefinition)
        functionDefinition = s;
    if (variableIndex < 0 && functionDefinition->isEval) {
        int idx1;
        for (idx1 = 0; idx1 < functionDefinition->closureVariableCount; idx1++) {
            JSClosureVar *closureVariableEntry = &functionDefinition->closureVariable[idx1];
            if (var_name == closureVariableEntry->var_name) {
                if (functionDefinition != s) {
                    JSClosureTypeEnum closureType;
                    if (closureVariableEntry->closureType == JSClosureTypeEnum::JS_CLOSURE_GLOBAL ||
                        closureVariableEntry->closureType == JSClosureTypeEnum::JS_CLOSURE_GLOBAL_DECL ||
                        closureVariableEntry->closureType == JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF)
                        closureType = JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF;
                    else
                        closureType = JSClosureTypeEnum::JS_CLOSURE_REF;
                    index = getClosureVariable(context, s, functionDefinition,
                                          closureType,
                                          idx1,
                                          closureVariableEntry->var_name, closureVariableEntry->is_const,
                                          closureVariableEntry->isLexical, (JSVarKindEnum)closureVariableEntry->variableKind);
                } else {
                    index = idx1;
                }
                if (closureVariableEntry->closureType == JSClosureTypeEnum::JS_CLOSURE_GLOBAL ||
                    closureVariableEntry->closureType == JSClosureTypeEnum::JS_CLOSURE_GLOBAL_DECL ||
                    closureVariableEntry->closureType == JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF)
                    goto hasGlobalIndex;
                else
                    goto hasIndex;
            } else if ((closureVariableEntry->var_name == JS_ATOM__var_ ||
                        closureVariableEntry->var_name == JS_ATOM__arg_var_ ||
                        closureVariableEntry->var_name == JS_ATOM__with_) && !isPseudoVariable) {
                int isWith = (closureVariableEntry->var_name == JS_ATOM__with_);
                if (functionDefinition != s) {
                    index = getClosureVariable(context, s, functionDefinition,
                                          JSClosureTypeEnum::JS_CLOSURE_REF,
                                          idx1,
                                          closureVariableEntry->var_name, FALSE, FALSE,
                                          JSVarKindEnum::JS_VAR_NORMAL);
                } else {
                    index = idx1;
                }
                rsOperation(byteCode, OP_get_var_ref);
                rsIndex(byteCode, index);
                variableObjectTest(context, s, var_name, op, byteCode, &labelDone, isWith);
            }
        }

        /* not found: add a closure for a global variable access */
        idx1 = addClosureVariable(context, functionDefinition, JSClosureTypeEnum::JS_CLOSURE_GLOBAL, 0, var_name,
                              FALSE, FALSE, JSVarKindEnum::JS_VAR_NORMAL);
        if (idx1 < 0)
            return -1;
        if (functionDefinition != s) {
            index = getClosureVariable(context, s, functionDefinition,
                                  JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF,
                                  idx1,
                                  var_name, FALSE, FALSE, 
                                  JSVarKindEnum::JS_VAR_NORMAL);
        } else {
            index = idx1;
        }
    hasGlobalIndex:
        /* global variable access */
        switch (op) {
        case OP_scope_make_ref:
            rsOperation(byteCode, OP_make_var_ref);
            rsAtom(byteCode, var_name);
            break;
        case OP_scope_get_ref:
            /* XXX: should create a dummy object with a named slot that is
               a reference to the global variable */
            rsOperation(byteCode, OP_undefined);
            rsOperation(byteCode, OP_get_var);
            rsIndex(byteCode, index);
            break;
        case OP_scope_get_var_undef:
        case OP_scope_get_var:
        case OP_scope_put_var:
            rsOperation(byteCode, OP_get_var_undef + (op - OP_scope_get_var_undef));
            rsIndex(byteCode, index);
            break;
        case OP_scope_put_var_init:
            rsOperation(byteCode, OP_put_var_init);
            rsIndex(byteCode, index);
            break;
        case OP_scope_delete_var:
            rsOperation(byteCode, OP_delete_var);
            rsAtom(byteCode, var_name);
            break;
        }
    } else {
        /* find the corresponding closure variable */
        if ((op == OP_scope_put_var || op == OP_scope_make_ref) &&
            ((variableIndex & ARGUMENT_VAR_OFFSET) ?
             functionDefinition->arguments[variableIndex - ARGUMENT_VAR_OFFSET].var_type :
             functionDefinition->variables[variableIndex].var_type) != JSStaticType::JS_TYPE_NONE) {
            char buffer[ATOM_GET_STR_BUF_SIZE];
            context->ThrowSyntaxError("cannot assign to the typed variable '%s' from a nested function",
                                JS_AtomGetStr(context, buffer, sizeof(buffer), var_name));
            return -1;
        }
        if (variableIndex & ARGUMENT_VAR_OFFSET) {
            if (captureVariable(functionDefinition, &functionDefinition->arguments[variableIndex - ARGUMENT_VAR_OFFSET]))
                return -1;
            index = getClosureVariable(context, s, functionDefinition,
                                  JSClosureTypeEnum::JS_CLOSURE_ARG, variableIndex - ARGUMENT_VAR_OFFSET,
                                  var_name, FALSE, FALSE, JSVarKindEnum::JS_VAR_NORMAL);
        } else {
            if (captureVariable(functionDefinition, &functionDefinition->variables[variableIndex]))
                return -1;
            index = getClosureVariable(context, s, functionDefinition,
                                  JSClosureTypeEnum::JS_CLOSURE_LOCAL, variableIndex,
                                  var_name,
                                  functionDefinition->variables[variableIndex].is_const,
                                  functionDefinition->variables[variableIndex].isLexical,
                                  (JSVarKindEnum)functionDefinition->variables[variableIndex].variableKind);
        }
        if (index >= 0) {
        hasIndex:
            if ((op == OP_scope_put_var || op == OP_scope_make_ref) &&
                s->closureVariable[index].is_const) {
                rsOperation(byteCode, OP_throw_error);
                rsAtom(byteCode, var_name);
                rsFlag(byteCode, JS_THROW_VAR_RO);
                goto done;
            }
            switch (op) {
            case OP_scope_make_ref:
                if (s->closureVariable[index].variableKind == JSVarKindEnum::JS_VAR_FUNCTION_NAME) {
                    /* Create a dummy object reference for the func_var */
                    rsOperation(byteCode, OP_object);
                    rsOperation(byteCode, OP_get_var_ref);
                    rsIndex(byteCode, index);
                    rsOperation(byteCode, OP_define_field);
                    rsAtom(byteCode, var_name);
                    rsOperation(byteCode, OP_push_atom_value);
                    rsAtom(byteCode, var_name);
                } else {
                    /* Create a dummy object with a named slot that is
                       a reference to the closure variable */
                    rsOperation(byteCode, OP_make_var_ref_ref);
                    rsAtom(byteCode, var_name);
                    rsIndex(byteCode, index);
                }
                break;
            case OP_scope_put_var:
                if (s->closureVariable[index].variableKind == JSVarKindEnum::JS_VAR_FUNCTION_NAME) {
                    /* in non strict mode, modifying the function name is ignored */
                    rsOperation(byteCode, OP_drop);
                    goto done;
                }
                goto closureScopeVariable;
            case OP_scope_get_ref:
                /* XXX: should create a dummy object with a named slot that is
                   a reference to the closure variable */
                rsOperation(byteCode, OP_undefined);
                goto closureScopeVariable;
            case OP_scope_get_var_undef:
            case OP_scope_get_var:
            case OP_scope_put_var_init:
            closureScopeVariable:
                isPut = (op == OP_scope_put_var ||
                          op == OP_scope_put_var_init);
                if (isPut) {
                    if (s->closureVariable[index].isLexical) {
                        if (op == OP_scope_put_var_init) {
                            /* 'this' can only be initialized once */
                            if (var_name == JS_ATOM_this)
                                rsOperation(byteCode, OP_put_var_ref_check_init);
                            else
                                rsOperation(byteCode, OP_put_var_ref);
                        } else {
                            rsOperation(byteCode, OP_put_var_ref_check);
                        }
                    } else {
                        rsOperation(byteCode, OP_put_var_ref);
                    }
                } else {
                    if (s->closureVariable[index].isLexical) {
                        rsOperation(byteCode, OP_get_var_ref_check);
                    } else {
                        rsOperation(byteCode, OP_get_var_ref);
                    }
                }
                rsIndex(byteCode, index);
                break;
            case OP_scope_delete_var:
                rsOperation(byteCode, OP_push_false);
                break;
            }
            goto done;
        }
    }

done:
    if (labelDone >= 0) {
        rsOperation(byteCode, OP_label);
        rsLabel(byteCode, labelDone);
    }
    return positionNext;
}

/* search in all scopes */
static int findPrivateClassFieldAll(JSContext *context, JSFunctionDef *functionDefinition,
                                        JSAtom name, int scopeLevel)
{
    int index;

    index = functionDefinition->scopes[scopeLevel].first;
    while (index >= 0) {
        if (functionDefinition->variables[index].var_name == name)
            return index;
        index = functionDefinition->variables[index].scopeNext;
    }
    return -1;
}

static int resolveScopePrivateField1(JSContext *context,
                                        BOOL *pisReference, JSVarKindEnum *pvarKind,
                                        JSFunctionDef *s,
                                        JSAtom var_name, int scopeLevel)
{
    int index;
    JSVarKindEnum variableKind;
    JSFunctionDef *functionDefinition;
    BOOL isReference;

    functionDefinition = s;
    isReference = FALSE;
    for(;;) {
        index = findPrivateClassFieldAll(context, functionDefinition, var_name, scopeLevel);
        if (index >= 0) {
            variableKind = functionDefinition->variables[index].variableKind;
            if (isReference) {
                if (captureVariable(functionDefinition, &functionDefinition->variables[index]))
                    return -1;
                index = getClosureVariable(context, s, functionDefinition, JSClosureTypeEnum::JS_CLOSURE_LOCAL, index, var_name,
                                      TRUE, TRUE, JSVarKindEnum::JS_VAR_NORMAL);
                if (index < 0)
                    return -1;
            }
            break;
        }
        scopeLevel = functionDefinition->parentScopeLevel;
        if (!functionDefinition->parent) {
            if (functionDefinition->isEval) {
                /* closure of the eval function (top level) */
                for (index = 0; index < functionDefinition->closureVariableCount; index++) {
                    JSClosureVar *closureVariableEntry = &functionDefinition->closureVariable[index];
                    if (closureVariableEntry->var_name == var_name) {
                        variableKind = closureVariableEntry->variableKind;
                        isReference = TRUE;
                        if (functionDefinition != s) {
                            index = getClosureVariable(context, s, functionDefinition,
                                                  JSClosureTypeEnum::JS_CLOSURE_REF,
                                                  index,
                                                  closureVariableEntry->var_name, closureVariableEntry->is_const,
                                                  closureVariableEntry->isLexical,
                                                  (JSVarKindEnum)closureVariableEntry->variableKind);
                            if (index < 0)
                                return -1;
                        }
                        goto done;
                    }
                }
            }
            /* XXX: no line number info */
            context->ThrowSyntaxErrorAtom("undefined private field '%s'",
                                    var_name);
            return -1;
        } else {
            functionDefinition = functionDefinition->parent;
        }
        isReference = TRUE;
    }
 done:
    *pisReference = isReference;
    *pvarKind = variableKind;
    return index;
}

static __exception int markEvalCapturedVariables(JSContext *context, JSFunctionDef *s,
                                                    int scopeLevel)
{
    int index;
    JSVarDef *variableDefinition;

    for (index = s->scopes[scopeLevel].first; index >= 0;) {
        variableDefinition = &s->variables[index];
        if (captureVariable(s, variableDefinition))
            return -1;
        index = variableDefinition->scopeNext;
    }
    return 0;
}

/* XXX: should handle the argument scope generically */
static BOOL isVariableInArgumentScope(JSAtom var_name, JSVarKindEnum variableKind)
{
    return (var_name == JS_ATOM_home_object ||
            var_name == JS_ATOM_this_active_func ||
            var_name == JS_ATOM_new_target ||
            var_name == JS_ATOM_this ||
            var_name == JS_ATOM__arg_var_ ||
            variableKind == JSVarKindEnum::JS_VAR_FUNCTION_NAME);
}

static __exception int addEvalVariables(JSContext *context, JSFunctionDef *s)
{
    JSFunctionDef *functionDefinition;
    JSVarDef *variableDefinition;
    int i, scopeLevel, scopeIndex;
    BOOL hasArgumentsBinding, hasThisBinding, isArgumentScope;

    /* in non strict mode, variables are created in the caller's
       environment object */
    if (!s->isEval && !(s->jsMode & JS_MODE_STRICT)) {
        s->variableObjectIndex = addVariable(context, s, JS_ATOM__var_);
        if (s->variableObjectIndex < 0)
            return -1;
        if (s->hasParameterExpressions) {
            /* an additional variable object is needed for the
               argument scope */
            s->argumentVariableObjectIndex = addVariable(context, s, JS_ATOM__arg_var_);
            if (s->argumentVariableObjectIndex < 0)
                return -1;
        }
    }

    /* eval can potentially use 'arguments' so we must define it */
    hasThisBinding = s->hasThisBinding;
    if (hasThisBinding) {
        if (s->thisVariableIndex < 0) {
            s->thisVariableIndex = addVariableThis(context, s);
            if (s->thisVariableIndex < 0)
                return -1;
        }
        if (s->newTargetVariableIndex < 0) {
            s->newTargetVariableIndex = addVariable(context, s, JS_ATOM_new_target);
            if (s->newTargetVariableIndex < 0)
                return -1;
        }
        if (s->isDerivedClassConstructor && s->thisActiveFunctionVariableIndex < 0) {
            s->thisActiveFunctionVariableIndex = addVariable(context, s, JS_ATOM_this_active_func);
            if (s->thisActiveFunctionVariableIndex < 0)
                return -1;
        }
        if (s->hasHomeObject && s->homeObjectVariableIndex < 0) {
            s->homeObjectVariableIndex = addVariable(context, s, JS_ATOM_home_object);
            if (s->homeObjectVariableIndex < 0)
                return -1;
        }
    }
    hasArgumentsBinding = s->hasArgumentsBinding;
    if (hasArgumentsBinding) {
        if (addArgumentsVariable(context, s) < 0)
            return -1;
        /* also add an arguments binding in the argument scope to
           raise an error if a direct eval in the argument scope tries
           to redefine it */
        if (s->hasParameterExpressions && !(s->jsMode & JS_MODE_STRICT)) {
            if (addArgumentsArgument(context, s) < 0)
                return -1;
        }
    }
    if (s->isFunctionExpression && s->func_name != JS_ATOM_NULL) {
        if (addFunctionVariable(context, s, s->func_name) < 0)
            return -1;
    }

    for(i = 0; i < s->arg_count; i++) {
        variableDefinition = &s->arguments[i];
        if (captureVariable(s, variableDefinition))
            return -1;
    }
    for(i = 0; i < s->variableCount; i++) {
        variableDefinition = &s->variables[i];
        /* do not close top level last result */
        if (variableDefinition->scopeLevel == 0 &&
            variableDefinition->var_name != JS_ATOM__ret_ &&
            variableDefinition->var_name != JS_ATOM_NULL) {
            if (captureVariable(s, variableDefinition))
                return -1;
        }
    }
    
    /* eval can use all the variables of the enclosing functions, so
       they must be all put in the closure. The closure variables are
       ordered by scope. It works only because no closure are created
       before. */
    assert(s->isEval || s->closureVariableCount == 0);

    /* XXX: inefficient, but eval performance is less critical */
    functionDefinition = s;
    for(;;) {
        scopeLevel = functionDefinition->parentScopeLevel;
        functionDefinition = functionDefinition->parent;
        if (!functionDefinition)
            break;
        /* add 'this' if it was not previously added */
        if (!hasThisBinding && functionDefinition->hasThisBinding) {
            if (functionDefinition->thisVariableIndex < 0) {
                functionDefinition->thisVariableIndex = addVariableThis(context, functionDefinition);
                if (functionDefinition->thisVariableIndex < 0)
                    return -1;
            }
            if (functionDefinition->newTargetVariableIndex < 0) {
                functionDefinition->newTargetVariableIndex = addVariable(context, functionDefinition, JS_ATOM_new_target);
                if (functionDefinition->newTargetVariableIndex < 0)
                    return -1;
            }
            if (functionDefinition->isDerivedClassConstructor && functionDefinition->thisActiveFunctionVariableIndex < 0) {
                functionDefinition->thisActiveFunctionVariableIndex = addVariable(context, functionDefinition, JS_ATOM_this_active_func);
                if (functionDefinition->thisActiveFunctionVariableIndex < 0)
                    return -1;
            }
            if (functionDefinition->hasHomeObject && functionDefinition->homeObjectVariableIndex < 0) {
                functionDefinition->homeObjectVariableIndex = addVariable(context, functionDefinition, JS_ATOM_home_object);
                if (functionDefinition->homeObjectVariableIndex < 0)
                    return -1;
            }
            hasThisBinding = TRUE;
        }
        /* add 'arguments' if it was not previously added */
        if (!hasArgumentsBinding && functionDefinition->hasArgumentsBinding) {
            if (addArgumentsVariable(context, functionDefinition) < 0)
                return -1;
            hasArgumentsBinding = TRUE;
        }
        /* add function name */
        if (functionDefinition->isFunctionExpression && functionDefinition->func_name != JS_ATOM_NULL) {
            if (addFunctionVariable(context, functionDefinition, functionDefinition->func_name) < 0)
                return -1;
        }
        
        /* add lexical variables */
        scopeIndex = functionDefinition->scopes[scopeLevel].first;
        while (scopeIndex >= 0) {
            variableDefinition = &functionDefinition->variables[scopeIndex];
            if (captureVariable(functionDefinition, variableDefinition))
                return -1;
            if (getClosureVariable(context, s, functionDefinition, JSClosureTypeEnum::JS_CLOSURE_LOCAL, scopeIndex,
                                variableDefinition->var_name, variableDefinition->is_const, variableDefinition->isLexical, (JSVarKindEnum)variableDefinition->variableKind) < 0)
                return -1;
            scopeIndex = variableDefinition->scopeNext;
        }
        isArgumentScope = (scopeIndex == ARG_SCOPE_END);
        if (!isArgumentScope) {
            /* add unscoped variables */
            /* XXX: propagate is_const and var_kind too ? */
            for(i = 0; i < functionDefinition->arg_count; i++) {
                variableDefinition = &functionDefinition->arguments[i];
                if (variableDefinition->var_name != JS_ATOM_NULL) {
                    if (captureVariable(functionDefinition, variableDefinition))
                        return -1;
                    if (getClosureVariable(context, s, functionDefinition,
                                        JSClosureTypeEnum::JS_CLOSURE_ARG, i, variableDefinition->var_name, FALSE,
                                        variableDefinition->isLexical, JSVarKindEnum::JS_VAR_NORMAL) < 0)
                        return -1;
                }
            }
            for(i = 0; i < functionDefinition->variableCount; i++) {
                variableDefinition = &functionDefinition->variables[i];
                /* do not close top level last result */
                if (variableDefinition->scopeLevel == 0 &&
                    variableDefinition->var_name != JS_ATOM__ret_ &&
                    variableDefinition->var_name != JS_ATOM_NULL) {
                    if (captureVariable(functionDefinition, variableDefinition))
                        return -1;
                    if (getClosureVariable(context, s, functionDefinition,
                                        JSClosureTypeEnum::JS_CLOSURE_LOCAL, i, variableDefinition->var_name, FALSE,
                                        variableDefinition->isLexical, JSVarKindEnum::JS_VAR_NORMAL) < 0)
                        return -1;
                }
            }
        } else {
            for(i = 0; i < functionDefinition->variableCount; i++) {
                variableDefinition = &functionDefinition->variables[i];
                /* do not close top level last result */
                if (variableDefinition->scopeLevel == 0 && isVariableInArgumentScope(variableDefinition->var_name, (JSVarKindEnum)variableDefinition->variableKind)) {
                    if (captureVariable(functionDefinition, variableDefinition))
                        return -1;
                    if (getClosureVariable(context, s, functionDefinition,
                                        JSClosureTypeEnum::JS_CLOSURE_LOCAL, i, variableDefinition->var_name, FALSE,
                                        variableDefinition->isLexical, JSVarKindEnum::JS_VAR_NORMAL) < 0)
                        return -1;
                }
            }
        }
        if (functionDefinition->isEval) {
            int index;
            /* add direct eval variables (we are necessarily at the
               top level). */
            for (index = 0; index < functionDefinition->closureVariableCount; index++) {
                JSClosureVar *closureVariableEntry = &functionDefinition->closureVariable[index];
                /* Global variables are removed but module
                   definitions are kept. */
                if (closureVariableEntry->closureType != JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF &&
                    closureVariableEntry->closureType != JSClosureTypeEnum::JS_CLOSURE_GLOBAL_DECL &&
                    closureVariableEntry->closureType != JSClosureTypeEnum::JS_CLOSURE_GLOBAL) {
                    getClosureVariable(context, s, functionDefinition,
                                    JSClosureTypeEnum::JS_CLOSURE_REF,
                                    index, closureVariableEntry->var_name, closureVariableEntry->is_const,
                                    closureVariableEntry->isLexical, (JSVarKindEnum)closureVariableEntry->variableKind);
                }
            }
        }
    }
    return 0;
}

static void setClosureFromVariable(JSContext *context, JSClosureVar *closureVariableEntry,
                                 JSBytecodeVarDef *variableDefinition, int variableIndex)
{
    closureVariableEntry->closureType = JSClosureTypeEnum::JS_CLOSURE_LOCAL;
    closureVariableEntry->is_const = variableDefinition->is_const;
    closureVariableEntry->isLexical = variableDefinition->isLexical;
    closureVariableEntry->variableKind = variableDefinition->variableKind;
    closureVariableEntry->variableIndex = variableIndex;
    closureVariableEntry->var_name = context->DupAtom(variableDefinition->var_name);
}

/* for direct eval compilation: add references to the variables of the
   calling function */
static __exception int addClosureVariables(JSContext *context, JSFunctionDef *s,
                                             JSFunctionBytecode *b, int scopeIndex)
{
    int i, count;
    JSBytecodeVarDef *variableDefinition;
    BOOL isArgumentScope;

    count = b->arg_count + b->variableCount + b->closureVariableCount;
    s->closureVariable = NULL;
    s->closureVariableCount = 0;
    s->closureVariableSize = count;
    if (count == 0)
        return 0;
    s->closureVariable = (JSClosureVar *)context->MallocArray(count, sizeof(s->closureVariable[0]));
    if (!s->closureVariable)
        return -1;
    /* Add lexical variables in scope at the point of evaluation */
    for (i = scopeIndex; i >= 0;) {
        variableDefinition = &b->vardefs[b->arg_count + i];
        if (variableDefinition->hasScope) {
            JSClosureVar *closureVariableEntry = &s->closureVariable[s->closureVariableCount++];
            setClosureFromVariable(context, closureVariableEntry, variableDefinition, i);
        }
        i = variableDefinition->scopeNext;
    }
    isArgumentScope = (i == ARG_SCOPE_END);
    if (!isArgumentScope) {
        /* Add argument variables */
        for(i = 0; i < b->arg_count; i++) {
            JSClosureVar *closureVariableEntry = &s->closureVariable[s->closureVariableCount++];
            variableDefinition = &b->vardefs[i];
            closureVariableEntry->closureType = JSClosureTypeEnum::JS_CLOSURE_ARG;
            closureVariableEntry->is_const = FALSE;
            closureVariableEntry->isLexical = FALSE;
            closureVariableEntry->variableKind = JSVarKindEnum::JS_VAR_NORMAL;
            closureVariableEntry->variableIndex = i;
            closureVariableEntry->var_name = context->DupAtom(variableDefinition->var_name);
        }
        /* Add local non lexical variables */
        for(i = 0; i < b->variableCount; i++) {
            variableDefinition = &b->vardefs[b->arg_count + i];
            if (!variableDefinition->hasScope && variableDefinition->var_name != JS_ATOM__ret_) {
                JSClosureVar *closureVariableEntry = &s->closureVariable[s->closureVariableCount++];
                setClosureFromVariable(context, closureVariableEntry, variableDefinition, i);
            }
        }
    } else {
        /* only add pseudo variables */
        for(i = 0; i < b->variableCount; i++) {
            variableDefinition = &b->vardefs[b->arg_count + i];
            if (!variableDefinition->hasScope && isVariableInArgumentScope(variableDefinition->var_name, (JSVarKindEnum)variableDefinition->variableKind)) {
                JSClosureVar *closureVariableEntry = &s->closureVariable[s->closureVariableCount++];
                setClosureFromVariable(context, closureVariableEntry, variableDefinition, i);
            }
        }
    }
    for(i = 0; i < b->closureVariableCount; i++) {
        JSClosureVar *cv0 = &b->closureVariable[i];
        JSClosureVar *closureVariableEntry;

        switch(cv0->closureType) {
        case JSClosureTypeEnum::JS_CLOSURE_LOCAL:
        case JSClosureTypeEnum::JS_CLOSURE_ARG:
        case JSClosureTypeEnum::JS_CLOSURE_REF:
        case JSClosureTypeEnum::JS_CLOSURE_MODULE_DECL:
        case JSClosureTypeEnum::JS_CLOSURE_MODULE_IMPORT:
            break;
        case JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF:
        case JSClosureTypeEnum::JS_CLOSURE_GLOBAL_DECL:
        case JSClosureTypeEnum::JS_CLOSURE_GLOBAL:
            continue; /* not necessary to add global variables */
        default:
            context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "add_closure_variables: unhandled closure_type");
            return -1;
        }
        closureVariableEntry = &s->closureVariable[s->closureVariableCount++];
        closureVariableEntry->closureType = JSClosureTypeEnum::JS_CLOSURE_REF;
        closureVariableEntry->is_const = cv0->is_const;
        closureVariableEntry->isLexical = cv0->isLexical;
        closureVariableEntry->variableKind = cv0->variableKind;
        closureVariableEntry->variableIndex = i;
        closureVariableEntry->var_name = context->DupAtom(cv0->var_name);
    }
    // same limit as add_closure_var(): the indexes and the count are
    // stored on 16 bits. The arguments, variables and closure variables
    // of the calling function are limited separately, so their sum can
    // exceed it.
    if (s->closureVariableCount > JS_MAX_LOCAL_VARS) {
        context->ThrowSyntaxError("too many closure variables used (only %d allowed)",
                            JS_MAX_LOCAL_VARS - 1);
        return -1;
    }
    return 0;
}

typedef struct CodeContext {
    ByteSpan byteCodeBuffer; /* code buffer */
    int byteCodeLength;   /* length of the code buffer */
    int position;      /* position past the matched code pattern */
    int line_num; /* last visited OP_line_num parameter or -1 */
    int op;
    int index;
    int label;
    int value;
    JSAtom atom;
} CodeContext;

#define M2(op1, op2)            ((op1) | ((op2) << 8))
#define M3(op1, op2, op3)       ((op1) | ((op2) << 8) | ((op3) << 16))
#define M4(op1, op2, op3, op4)  ((op1) | ((op2) << 8) | ((op3) << 16) | ((op4) << 24))

/* convert global variable accesses to local variables or closure
   variables when necessary */

/* the pc2line table gives a source position for each PC value */

/* XXX: could use a more compact storage */
/* XXX: get_line_col_cached() is slow. For more predictable
   performance, line/cols could be stored every N source
   bytes. Alternatively, get_line_col_cached() could be issued in
   emit_source_pos() so that the deltas are more likely to be
   small. */
static void computePc2lineInfo(JSFunctionDef *s)
{
    if (!s->stripDebug) {
        int lastLineNumber, lastColNumber;
        uint32_t lastProgramCounter = 0;
        int i, line_num, colNumber;
        const uint8_t *buf_start = s->getLineColCache->buf_start;
        jsDynamicBufferInitialize(s->context, &s->pc2line);

        lastLineNumber = getLineColCached(s->getLineColCache,
                                            &lastColNumber,
                                            buf_start + s->sourcePosition);
        dynamicBufferPutLeb128(&s->pc2line, lastLineNumber); /* line number minus 1 */
        dynamicBufferPutLeb128(&s->pc2line, lastColNumber); /* column number minus 1 */

        for (i = 0; i < s->lineNumberCount; i++) {
            uint32_t programCounter = s->lineNumberSlots[i].programCounter;
            uint32_t sourcePosition = s->lineNumberSlots[i].sourcePosition;
            int diffProgramCounter, diffLine, diffCol;

            if (sourcePosition == -1)
                continue;
            diffProgramCounter = programCounter - lastProgramCounter;
            if (diffProgramCounter < 0)
                continue;

            line_num = getLineColCached(s->getLineColCache, &colNumber,
                                           buf_start + sourcePosition);
            diffLine = line_num - lastLineNumber;
            diffCol = colNumber - lastColNumber;
            if (diffLine == 0 && diffCol == 0)
                continue;

            if (diffLine >= PC2LINE_BASE &&
                diffLine < PC2LINE_BASE + PC2LINE_RANGE &&
                diffProgramCounter <= PC2LINE_DIFF_PC_MAX) {
                dynamicBufferPutc(&s->pc2line, (diffLine - PC2LINE_BASE) +
                          diffProgramCounter * PC2LINE_RANGE + PC2LINE_OP_FIRST);
            } else {
                /* longer encoding */
                dynamicBufferPutc(&s->pc2line, 0);
                dynamicBufferPutLeb128(&s->pc2line, diffProgramCounter);
                dynamicBufferPutSleb128(&s->pc2line, diffLine);
            }
            dynamicBufferPutSleb128(&s->pc2line, diffCol);
                
            lastProgramCounter = programCounter;
            lastLineNumber = line_num;
            lastColNumber = colNumber;
        }
    }
}

/* return the target label, following the OP_goto jumps
   the first opcode at destination is stored in *pop

/* compute the maximum stack size needed by the function */

typedef struct StackSizeState {
    int byteCodeLength;
    int stackLengthMaximum;
    uint16_t *stackLevelTable;
    int32_t *catchPositionTable;
    int *programCounterStack;
    int programCounterStackLength;
    int programCounterStackSize;
} StackSizeState;

static int findImportLocal(JSFunctionDef *functionDefinition, JSModuleDef *m, JSAtom name)
{
    int i;
    for(i = 0; i < m->importEntriesCount; i++) {
        JSImportEntry *mi = &m->importEntries[i];
        if (functionDefinition->closureVariable[mi->variableIndex].var_name == name)
            return i;
    }
    return -1;
}

static int addGlobalVariables(JSContext *context, JSFunctionDef *functionDefinition)
{
    int i, index;
    JSGlobalVar *hf;
    BOOL needGlobalClosures;
    
    /* Script: add the defined global variables. In the non strict
       direct eval not in global scope, the global variables are
       created in the enclosing scope so they are not created as
       variable references.

       In modules, the imported global variables were added as closure
       global variables in js_parse_import().
    */
    needGlobalClosures = TRUE;
    if (functionDefinition->evalType == JS_EVAL_TYPE_DIRECT && !(functionDefinition->jsMode & JS_MODE_STRICT)) {
        /* XXX: add a flag ? */
        for(index = 0; index < functionDefinition->closureVariableCount; index++) {
            JSClosureVar *closureVariableEntry = &functionDefinition->closureVariable[index];
            if (closureVariableEntry->var_name == JS_ATOM__var_ ||
                closureVariableEntry->var_name == JS_ATOM__arg_var_) {
                needGlobalClosures = FALSE;
                break;
            }
        }
    }

    if (needGlobalClosures) {
        JSClosureTypeEnum closureType;
        if (functionDefinition->module)
            closureType = JSClosureTypeEnum::JS_CLOSURE_MODULE_DECL;
        else
            closureType = JSClosureTypeEnum::JS_CLOSURE_GLOBAL_DECL;
        for(i = 0; i < functionDefinition->globalVariableCount; i++) {
            JSVarKindEnum variableKind;
            hf = &functionDefinition->globalVariables[i];
            if (hf->constantPoolIndex >= 0 && !hf->isLexical) {
                variableKind = JSVarKindEnum::JS_VAR_GLOBAL_FUNCTION_DECL;
            } else {
                variableKind = JSVarKindEnum::JS_VAR_NORMAL;
            }
            if (addClosureVariable(context, functionDefinition, closureType, i, hf->var_name, hf->is_const,
                                hf->isLexical, variableKind) < 0)
                return -1;
        }
    }

    if (functionDefinition->module) {
        JSModuleDef *m = functionDefinition->module;
        JSExportEntry *me;

        /* Convert local exports to indirect if the local name was imported */
        for(i = 0; i < m->exportEntriesCount; i++) {
            me = &m->exportEntries[i];
            if (me->exportType == JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL) {
                JSImportEntry *mi;
                int importIndex;
                importIndex = findImportLocal(functionDefinition, m, me->local_name);
                if (importIndex >= 0) {
                    mi = &m->importEntries[importIndex];
                    me->exportType = JSExportTypeEnum::JS_EXPORT_TYPE_INDIRECT;
                    me->u.reqModuleIndex = mi->reqModuleIndex;
                    context->FreeAtom(me->local_name);
                    if (mi->isStar) {
                        /* namespace import re-exported */
                        me->local_name = context->DupAtom(JS_ATOM__star_);
                    } else {
                        /* XXX: check */
                        me->local_name = context->DupAtom(mi->importName);
                    }
                }
            }
        }
        
        /* resolve the variable names of the local exports */
        for(i = 0; i < m->exportEntriesCount; i++) {
            me = &m->exportEntries[i];
            if (me->exportType == JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL) {
                index = findClosureVariable(context, functionDefinition, me->local_name);
                if (index < 0) {
                    context->ThrowSyntaxErrorAtom("exported variable '%s' does not exist",
                                            me->local_name);
                    return -1;
                }
                me->u.local.variableIndex = index;
            }
        }
    }
    return 0;
}
