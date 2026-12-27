/*
 * QuickJS Javascript Engine
 *
 * statement parser
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

static void pushBreakEntry(JSFunctionDef *functionDefinition, BlockEnv *be,
                             JSAtom labelName,
                             int labelBreak, int labelCont,
                             int dropCount)
{
    be->prev = functionDefinition->topBreak;
    functionDefinition->topBreak = be;
    be->labelName = labelName;
    be->labelBreak = labelBreak;
    be->labelCont = labelCont;
    be->dropCount = dropCount;
    be->labelFinally = -1;
    be->scopeLevel = functionDefinition->scopeLevel;
    be->hasIterator = FALSE;
    be->isAsyncIterator = FALSE;
    be->isRegularStatement = FALSE;
    be->hasUsing = FALSE;
    be->isAwaitUsing = FALSE;
    be->usingLabelCatch = -1;
    be->usingLabelEnd = -1;
}

static void jsEmitDisposeScope(JSParseState *s, int scope,
                                  BOOL isAwaitUsing)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    int scopeIndex;
    
    for(scopeIndex = functionDefinition->scopes[scope].first; scopeIndex >= 0;) {
        JSVarDef *variableDefinition = &functionDefinition->variables[scopeIndex];
        if (variableDefinition->scopeLevel != scope)
            break;
        if (variableDefinition->variableKind == JSVarKindEnum::JS_VAR_USING) {
            if (isAwaitUsing) {
                int labelCatch, labelEnd;
                
                labelCatch = emitGoto(s, OP_catch, -1);
                            
                emitU16(s, scopeIndex);
                
                emitOther(s);
                emitOther(s);
                emitOther(s);
                            
                labelEnd = emitGoto(s, OP_goto, -1);

                emit_label(s, labelCatch);
                emitOther(s);

                emit_label(s, labelEnd);
            } else {
                emitU16(s, scopeIndex);
            }
        }
        scopeIndex = variableDefinition->scopeNext;
    }
}

static void popBreakEntry(JSParseState *s)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    BlockEnv *be;

    be = functionDefinition->topBreak;
    if (be->hasUsing) {
        /* Normal exit: drop catch_offset, dispose */
        if (jsIsLiveCode(s)) {
            emitOther(s);
            emitOther(s);
            jsEmitDisposeScope(s, functionDefinition->scopeLevel, be->isAwaitUsing);
            emitOther(s);
            emitGoto(s, OP_goto, be->usingLabelEnd);
        }
        /* Catch handler: exception on stack */
        emit_label(s, be->usingLabelCatch);
        jsEmitDisposeScope(s, functionDefinition->scopeLevel, be->isAwaitUsing);
        emitOperation(s, OP_throw);
        emit_label(s, be->usingLabelEnd);
    }
    
    functionDefinition->topBreak = be->prev;
}

static void emitIteratorClose(JSParseState *s, BOOL isAsync,
                                BOOL preserveCompletion)
{
    int labelNoReturn, labelDone;

    if (!isAsync) {
        if (preserveCompletion) {
            emitOther(s);
            emitOther(s); /* dummy catch offset */
        }
        emitOther(s);
        return;
    }

    if (preserveCompletion) {
        /* iter_obj next completion -> completion iter_obj */
        emitOther(s);
        emitOther(s);
    } else {
        /* iter_obj next catch_offset -> iter_obj */
        emitOther(s);
        emitOther(s);
    }

    emitOther(s);
    emitOther(s);
    labelDone = emitGoto(s, OP_if_true, -1);

    emitOperation(s, OP_get_field2);
    emitAtom(s, JS_ATOM_return);
    /* completion? iter_obj return_func */
    emitOther(s);
    emitOther(s);
    labelNoReturn = emitGoto(s, OP_if_true, -1);
    emitOperation(s, OP_call_method);
    emitU16(s, 0);
    emitOther(s);
    emitGoto(s, OP_goto, labelDone);
    emit_label(s, labelNoReturn);
    emitOther(s);

    emit_label(s, labelDone);
    emitOther(s);
}

static __exception int emitBreak(JSParseState *s, JSAtom name, int isCont)
{
    BlockEnv *top;
    int i, scopeLevel;

    scopeLevel = s->currentFunction->scopeLevel;
    top = s->currentFunction->topBreak;
    while (top != NULL) {
        closeScopes(s, scopeLevel, top->scopeLevel);
        scopeLevel = top->scopeLevel;
        if (isCont &&
            top->labelCont != -1 &&
            (name == JS_ATOM_NULL || top->labelName == name)) {
            /* continue stays inside the same block */
            emitGoto(s, OP_goto, top->labelCont);
            return 0;
        }
        if (!isCont &&
            top->labelBreak != -1 &&
            ((name == JS_ATOM_NULL && !top->isRegularStatement) ||
             top->labelName == name)) {
            emitGoto(s, OP_goto, top->labelBreak);
            return 0;
        }
        i = 0;
        if (top->hasIterator) {
            emitIteratorClose(s, top->isAsyncIterator, FALSE);
            i += 3;
        }
        for(; i < top->dropCount; i++)
            emitOperation(s, OP_drop);
        if (top->hasUsing) {
            emitOther(s);
            jsEmitDisposeScope(s, top->scopeLevel, top->isAwaitUsing);
            emitOther(s);
        }
        if (top->labelFinally != -1) {
            /* must push dummy value to keep same stack depth */
            emitOther(s);
            emitGoto(s, OP_gosub, top->labelFinally);
            emitOther(s);
        }
        top = top->prev;
    }
    if (name == JS_ATOM_NULL) {
        if (isCont)
            return jsParseError(s, "continue must be inside loop");
        else
            return jsParseError(s, "break must be inside loop or switch");
    } else {
        return jsParseError(s, "break/continue label not found");
    }
}

/* execute the finally blocks before return */
static void emitReturn(JSParseState *s, BOOL hasval)
{
    BlockEnv *top;

    if (s->currentFunction->returnValueType != JSStaticType::JS_TYPE_NONE) {
        /* typed return value: a missing value is a TypeError at run time */
        if (!hasval) {
            emitOther(s);
            hasval = TRUE;
        }
    }

    if (s->currentFunction->functionKind != JS_FUNC_NORMAL) {
        if (!hasval) {
            /* no value: direct return in case of async generator */
            emitOther(s);
            hasval = TRUE;
        } else if (s->currentFunction->functionKind == JS_FUNC_ASYNC_GENERATOR) {
            /* the await must be done before handling the "finally" in
               case it raises an exception */
            emitOther(s);
        }
    }

    top = s->currentFunction->topBreak;
    while (top != NULL) {
        if (top->hasIterator || top->labelFinally != -1 ||
            top->hasUsing) {
            if (!hasval) {
                emitOther(s);
                hasval = TRUE;
            }
            /* Remove the stack elements up to and including the catch
               offset. When 'yield' is used in an expression we have
               no easy way to count them, so we use this specific
               instruction instead. */
            emitOther(s);
            /* stack: iter_obj next ret_val */
            if (top->hasIterator) {
                emitIteratorClose(s, top->isAsyncIterator, TRUE);
            } else if (top->hasUsing) {
                /* Dispose using variables. The return value is on TOS.
                   stack: ret_val */
                emitOther(s);  /* initial error_state */
                jsEmitDisposeScope(s, top->scopeLevel, top->isAwaitUsing);
                emitOther(s);
                /* stack: ret_val */
            } else {
                /* execute the "finally" block */
                emitGoto(s, OP_gosub, top->labelFinally);
            }
        }
        top = top->prev;
    }
    if (s->currentFunction->isDerivedClassConstructor) {
        int labelReturn;

        /* 'this' can be uninitialized, so it may be accessed only if
           the derived class constructor does not return an object */
        if (hasval) {
            emitOther(s);
            labelReturn = emitGoto(s, OP_if_false, -1);
            emitOther(s);
        } else {
            labelReturn = -1;
        }

        /* The error should be raised in the caller context, so we use
           a specific opcode */
        emitU16(s, 0);

        emit_label(s, labelReturn);
        emitOperation(s, OP_return);
    } else if (s->currentFunction->functionKind != JS_FUNC_NORMAL) {
        emitOperation(s, OP_return_async);
    } else {
        emitOperation(s, hasval ? OP_return : OP_return_undef);
    }
}

#define DECL_MASK_FUNC  (1 << 0) /* allow normal function declaration */
/* ored with DECL_MASK_FUNC if function declarations are allowed with a label */
#define DECL_MASK_FUNC_WITH_LABEL (1 << 1)
#define DECL_MASK_USING (1 << 2) /* using or await using declarations */
#define DECL_MASK_OTHER (1 << 3) /* all other declarations */
#define DECL_MASK_ALL   (DECL_MASK_FUNC | DECL_MASK_FUNC_WITH_LABEL | DECL_MASK_USING | DECL_MASK_OTHER)

static __exception int jsParseStatementOrDeclaration(JSParseState *s,
                                                  int declarationMask);

static __exception int jsParseStatement(JSParseState *s)
{
    return jsParseStatementOrDeclaration(s, 0);
}

static __exception int jsParseExport(JSParseState *s);
static __exception int jsParseBlock(JSParseState *s)
{
    if (jsParseExpect(s, '{'))
        return -1;
    if (s->token.value != '}') {
        BlockEnv usingBe;
        if (push_scope(s) < 0)
            return -1;
        /* new BlockEnv for potential 'using' declarations */
        pushBreakEntry(s->currentFunction, &usingBe,
                         JS_ATOM_NULL, -1, -1, 0);
        for(;;) {
            if (jsParseStatementOrDeclaration(s, DECL_MASK_ALL))
                return -1;
            if (s->token.value == '}')
                break;
        }
        popBreakEntry(s);
        pop_scope(s);
    }
    if (nextToken(s))
        return -1;
    return 0;
}

/* compute the name of the hidden variable which stores the 'using' method */
static JSAtom jsGetUsingMethodName(JSContext *context, JSAtom name)
{
    JSValue v = context->AtomToString(name);
    JSAtom returnValue;
    v = JS_ConcatString(context, context->NewString(CSTR("<dispose>")), v);
    if (JS_IsException(v))
        return JS_ATOM_NULL;
    returnValue = context->ValueToAtom(v);
    context->FreeValue(v);
    return returnValue;
}

static __exception int jsAddUsingMethodVariable(JSParseState *s, JSAtom name)
{
    JSContext *context = s->context;
    JSFunctionDef *functionDefinition = s->currentFunction;
    JSAtom usingMethodName;
    int usingMethodIndex;
    
    /* Allocate a paired hidden local for the cached dispose
       method. Must be allocated immediately after the value
       var so OP_using_dispose can locate it at value_idx + 1.
    */
    /* XXX: could relax the constraint by using the
       func_pool_idx field or by looking up the variable name */
    usingMethodName = jsGetUsingMethodName(context, name);
    if (usingMethodName == JS_ATOM_NULL)
        return -1;
    usingMethodIndex = addScopeVariable(context, functionDefinition, usingMethodName,
                                     JSVarKindEnum::JS_VAR_USING_METHOD);
    context->FreeAtom(usingMethodName);
    if (usingMethodIndex < 0)
        return -1;
    functionDefinition->variables[usingMethodIndex].isLexical = 1;
    functionDefinition->variables[usingMethodIndex].is_const = 1;
    return usingMethodIndex;
}

static void jsAddUsingCatch(JSParseState *s, BOOL isAwaitUsing)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    BlockEnv *be = functionDefinition->topBreak;
    assert(be != NULL); /* must be in a blockenv */
    if (!be->hasUsing) {
        be->usingLabelCatch = newLabel(s);
        be->usingLabelEnd = newLabel(s);
        emitGoto(s, OP_catch, be->usingLabelCatch);
        be->hasUsing = TRUE;
        be->dropCount++;
    }
    if (isAwaitUsing)
        be->isAwaitUsing = TRUE;
}

/* allowed parse_flags: PF_IN_ACCEPTED */
static __exception int jsParseVariable(JSParseState *s, int parseFlags, int token,
                                    BOOL exportFlag, BOOL isAwaitUsing)
{
    JSContext *context = s->context;
    JSFunctionDef *functionDefinition = s->currentFunction;
    JSAtom name = JS_ATOM_NULL;
    int usingMethodIndex = -1; /* avoid warning */
    
    for (;;) {
        if (s->token.value == TOK_IDENT) {
            if (s->token.u.identifier.isReserved) {
                return jsParseErrorReservedIdentifier(s);
            }
            name = context->DupAtom(s->token.u.identifier.atom);
            if (name == JS_ATOM_let && (token == TOK_LET || token == TOK_CONST || token == TOK_USING)) {
                jsParseError(s, "'let' is not a valid lexical identifier");
                goto variableError;
            }
            if (nextToken(s))
                goto variableError;
            if (jsDefineVariable(s, name, token))
                goto variableError;
            if (token == TOK_USING) {
                usingMethodIndex = jsAddUsingMethodVariable(s, name);
                if (usingMethodIndex < 0)
                    goto variableError;
            }
            if (exportFlag) {
                if (!addExportEntry(s, s->currentFunction->module, name, name,
                                      JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL))
                    goto variableError;
            }

            if (s->token.value == '!' && (s->currentFunction->jsMode & JS_MODE_TYPES) && !s->gotLf &&
                peekToken(s, FALSE) == ':' && nextToken(s))
                goto variableError; /* definite assignment 'let x!: T' */
            if (s->token.value == ':') {
                /* type annotation ("use types" mode) */
                if (jsParseVariableType(s, token, name))
                    goto variableError;
            }

            if (s->token.value == '=') {
                const uint8_t *sourcePointer = s->token.pointer;
                if (nextToken(s))
                    goto variableError;
                if (needVariableReference(s, token)) {
                    /* Must make a reference for proper `with` semantics */
                    int opcode, scope, label;
                    JSAtom name1;

                    emitOperation(s, OP_scope_get_var);
                    emitAtom(s, name);
                    emitU16(s, functionDefinition->scopeLevel);
                    if (get_lvalue(s, &opcode, &scope, &name1, &label, NULL, FALSE, '=') < 0)
                        goto variableError;
                    if (jsParseAssignExpr2(s, parseFlags)) {
                        context->FreeAtom(name1);
                        goto variableError;
                    }
                    setObjectName(s, name);
                    emitSourcePosition(s, sourcePointer);
                    putLvalue(s, opcode, scope, name1, label,
                               PutLValueEnum::PUT_LVALUE_NOKEEP, FALSE);
                } else {
                    if (token == TOK_USING) {
                        jsAddUsingCatch(s, isAwaitUsing);
                    }
                    if (jsParseAssignExpr2(s, parseFlags))
                        goto variableError;
                    setObjectName(s, name);

                    if (token == TOK_USING) {
                        emitU8(s, isAwaitUsing);
                        emitU16(s, usingMethodIndex);
                    }

                    emitSourcePosition(s, sourcePointer);
                    emitOperation(s, (token == TOK_CONST || token == TOK_LET || token == TOK_USING) ?
                        OP_scope_put_var_init : OP_scope_put_var);
                    emitAtom(s, name);
                    emitU16(s, functionDefinition->scopeLevel);
                }
            } else {
                if (token == TOK_CONST || token == TOK_USING) {
                    jsParseError(s, "missing initializer for const variable");
                    goto variableError;
                }
                if (token == TOK_LET) {
                    /* initialize lexical variable upon entering its scope */
                    emitOther(s);
                    emitU16(s, functionDefinition->scopeLevel);
                }
            }
            context->FreeAtom(name);
        } else {
            int skipBits;
            if ((s->token.value == '[' || s->token.value == '{')
            &&  jsParseSkipParensToken(s, &skipBits, FALSE) == '=') {
                /* using declarations do not allow binding patterns */
                if (token == TOK_USING) {
                    return jsParseError(s, "binding patterns are not allowed in using declarations");
                }
                emitOther(s);
                if (jsParseDestructuringElement(s, token, 0, TRUE, skipBits & SKIP_HAS_ELLIPSIS, TRUE, exportFlag) < 0)
                    return -1;
            } else {
                return jsParseError(s, "variable name expected");
            }
        }
        if (s->token.value != ',')
            break;
        if (nextToken(s))
            return -1;
    }
    return 0;

 variableError:
    context->FreeAtom(name);
    return -1;
}

/* test if the current token is a label. Use simplistic look-ahead scanner */
static BOOL isLabel(JSParseState *s)
{
    return (s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved &&
            peekToken(s, FALSE) == ':');
}

/* test if the current token is a let keyword. Use simplistic look-ahead scanner */
static int isLet(JSParseState *s, int declarationMask)
{
    int result = FALSE;
    const uint8_t *lastTokenPointer;
    
    if (tokenIsPseudoKeyword(s, JS_ATOM_let)) {
        JSParsePos position;
        jsParseGetPosition(s, &position);
        for (;;) {
            lastTokenPointer = s->token.pointer;
            if (nextToken(s)) {
                result = -1;
                break;
            }
            if (s->token.value == '[') {
                /* let [ is a syntax restriction:
                   it never introduces an ExpressionStatement */
                result = TRUE;
                break;
            }
            if (s->token.value == '{' ||
                (s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved) ||
                s->token.value == TOK_LET ||
                s->token.value == TOK_YIELD ||
                s->token.value == TOK_AWAIT) {
                /* Check for possible ASI if not scanning for Declaration */
                /* XXX: should also check that `{` introduces a BindingPattern,
                   but Firefox does not and rejects eval("let=1;let\n{if(1)2;}") */
                if (!hasLfInRange(lastTokenPointer, s->token.pointer) ||
                    (declarationMask & DECL_MASK_OTHER)) {
                    result = TRUE;
                    break;
                }
                break;
            }
            break;
        }
        if (jsParseSeekToken(s, &position)) {
            result = -1;
        }
    }
    return result;
}

/* check the presence of 'using <binding>' */
static BOOL isUsing(JSParseState *s)
{
    if (tokenIsPseudoKeyword(s, JS_ATOM_using)) {
        int tok1 = peekToken(s, TRUE);
        if (tok1 == TOK_IDENT || tok1 == TOK_OF)
            return TRUE;
    }
    return FALSE;
}

/* Return -1, 0, or 1. The next token is 'using' */
static int checkAwaitUsing(JSParseState *s)
{
    JSParsePos position;
    if (!(s->currentFunction->functionKind & JS_FUNC_ASYNC))
        return 0;
    jsParseGetPosition(s, &position);
    if (nextToken(s)) /* skip 'await' */
        return -1;
    if (isUsing(s)) {
        return 1;
    } else {
        /* Not 'await using': restore to parse as expression */
        if (jsParseSeekToken(s, &position))
            return -1;
        return 0;
    }
}

/* XXX: handle IteratorClose when exiting the loop before the
   enumeration is done */
static __exception int jsParseForInOf(JSParseState *s, int labelName,
                                          BOOL isAsync)
{
    JSContext *context = s->context;
    JSFunctionDef *functionDefinition = s->currentFunction;
    JSAtom var_name;
    BOOL has_initializer, isForOf, hasDestructuring;
    int token, tok1, opcode, scope, blockScopeLevel;
    int labelNext, labelExpression, labelCont, labelBody, labelBreak;
    BlockEnv breakEntry;
    BOOL isAwaitUsing = FALSE;
    
    has_initializer = FALSE;
    hasDestructuring = FALSE;
    isForOf = FALSE;
    blockScopeLevel = functionDefinition->scopeLevel;
    labelCont = newLabel(s);
    labelBody = newLabel(s);
    labelBreak = newLabel(s);
    labelNext = newLabel(s);

    /* create scope for the lexical variables declared in the enumeration
       expressions. XXX: Not completely correct because of weird capturing
       semantics in `for (i of o) a.push(function(){return i})` */
    if (push_scope(s) < 0)
        return -1;

    /* local for_in scope starts here so individual elements
       can be closed in statement. */
    pushBreakEntry(s->currentFunction, &breakEntry,
                     labelName, labelBreak, labelCont, 1);
    breakEntry.scopeLevel = blockScopeLevel;

    labelExpression = emitGoto(s, OP_goto, -1);

    emit_label(s, labelNext);

    token = s->token.value;
    switch (isLet(s, DECL_MASK_OTHER)) {
    case TRUE:
        token = TOK_LET;
        break;
    case FALSE:
        break;
    default:
        return -1;
    }

    if (token == TOK_AWAIT && (s->currentFunction->functionKind & JS_FUNC_ASYNC)) {
        if (nextToken(s))
            return -1;
        if (isUsing(s)) {
            token = TOK_USING;
            isAwaitUsing = TRUE;
            s->currentFunction->hasAwait = TRUE;
        } else {
            return jsParseError(s, "'using' expected");
        }
    } else if (token == TOK_IDENT && tokenIsPseudoKeyword(s, JS_ATOM_using)) {
        int tok1 = peekToken(s, TRUE);
        if (tok1 != '\n' && tok1 != TOK_OF) {
            token = TOK_USING;
        }
    }
    
    if (token == TOK_VAR || token == TOK_LET || token == TOK_CONST || token == TOK_USING) {
        if (nextToken(s))
            return -1;

        if (!(s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved)) {
            if (s->token.value == '[' || s->token.value == '{') {
                if (jsParseDestructuringElement(s, token, 0, TRUE, -1, FALSE, FALSE) < 0)
                    return -1;
                hasDestructuring = TRUE;
            } else {
                return jsParseError(s, "variable name expected");
            }
            var_name = JS_ATOM_NULL;
        } else {
            var_name = context->DupAtom(s->token.u.identifier.atom);
            if (var_name == JS_ATOM_let &&
                (token == TOK_LET || token == TOK_CONST || token == TOK_USING)) {
                s->context->FreeAtom(var_name);
                return jsParseError(s, "'let' is not a valid lexical identifier");
            }
            if (nextToken(s)) {
                s->context->FreeAtom(var_name);
                return -1;
            }
            if (jsDefineVariable(s, var_name, token)) {
                s->context->FreeAtom(var_name);
                return -1;
            }
            if (token == TOK_USING) {
                int usingMethodIndex = jsAddUsingMethodVariable(s, var_name);
                if (usingMethodIndex < 0) {
                    s->context->FreeAtom(var_name);
                    return -1;
                }
                emitU8(s, isAwaitUsing);
                emitU16(s, usingMethodIndex);
            }
            emitOperation(s, (token == TOK_CONST || token == TOK_LET || token == TOK_USING) ?
                    OP_scope_put_var_init : OP_scope_put_var);
            emitAtom(s, var_name);
            emitU16(s, functionDefinition->scopeLevel);
        }
    } else if (!isAsync && tokenIsPseudoKeyword(s, JS_ATOM_async) &&
               peekToken(s, FALSE) == TOK_OF) {
        return jsParseError(s, "'for of' expression cannot start with 'async'");
    } else {
        int skipBits;
        if ((s->token.value == '[' || s->token.value == '{')
        &&  ((tok1 = jsParseSkipParensToken(s, &skipBits, FALSE)) == TOK_IN || tok1 == TOK_OF)) {
            if (jsParseDestructuringElement(s, 0, 0, TRUE, skipBits & SKIP_HAS_ELLIPSIS, TRUE, FALSE) < 0)
                return -1;
        } else {
            int lvalueLabel;
            if (jsParseLeftHandSideExpression(s))
                return -1;
            if (get_lvalue(s, &opcode, &scope, &var_name, &lvalueLabel,
                           NULL, FALSE, TOK_FOR))
                return -1;
            putLvalue(s, opcode, scope, var_name, lvalueLabel,
                       PutLValueEnum::PUT_LVALUE_NOKEEP_BOTTOM, FALSE);
        }
        var_name = JS_ATOM_NULL;
    }
    emitGoto(s, OP_goto, labelBody);

    emit_label(s, labelExpression);
    if (s->token.value == '=') {
        const uint8_t *sourcePointer = s->token.pointer;
        /* XXX: potential scoping issue if inside `with` statement */
        has_initializer = TRUE;
        /* parse and evaluate initializer prior to evaluating the
           object (only used with "for in" with a non lexical variable
           in non strict mode */
        if (nextToken(s) || jsParseAssignExpr2(s, 0)) {
            context->FreeAtom(var_name);
            return -1;
        }
        setObjectName(s, var_name);
        emitSourcePosition(s, sourcePointer);
        if (var_name != JS_ATOM_NULL) {
            emitU16(s, functionDefinition->scopeLevel);
        }
    }
    context->FreeAtom(var_name);

    if (tokenIsPseudoKeyword(s, JS_ATOM_of)) {
        isForOf = TRUE;
        if (has_initializer)
            goto initializerError;
    } else if (s->token.value == TOK_IN) {
        if (isAsync)
            return jsParseError(s, "'for await' loop should be used with 'of'");
        if (token == TOK_USING)
            return jsParseError(s, "using declaration not allowed in for-in");
        if (has_initializer &&
            (token != TOK_VAR || (functionDefinition->jsMode & JS_MODE_STRICT) ||
             hasDestructuring)) {
        initializerError:
            return jsParseError(s, "a declaration in the head of a for-%s loop can't have an initializer",
                                  isForOf ? "of" : "in");
        }
    } else {
        return jsParseError(s, "expected 'of' or 'in' in for control expression");
    }
    if (nextToken(s))
        return -1;
    if (isForOf) {
        if (jsParseAssignExpression(s))
            return -1;
    } else {
        if (jsParseExpression(s))
            return -1;
    }
    /* close the scope after having evaluated the expression so that
       the TDZ values are in the closures */
    closeScopes(s, s->currentFunction->scopeLevel, blockScopeLevel);
    if (isForOf) {
        /* set has_iterator after the iterable expression is parsed so
           that a yield in the expression does not try to close a
           not-yet-created iterator */
        breakEntry.hasIterator = TRUE;
        breakEntry.isAsyncIterator = isAsync;
        breakEntry.dropCount += 2;
        if (isAsync)
            emitOperation(s, OP_for_await_of_start);
        else
            emitOperation(s, OP_for_of_start);
        /* on stack: enum_rec */
    } else {
        emitOther(s);
        /* on stack: enum_obj */
    }
    emitGoto(s, OP_goto, labelCont);

    if (jsParseExpect(s, ')'))
        return -1;

    emit_label(s, labelBody);

    {
        BlockEnv usingBe;

        if (token == TOK_USING) {
            pushBreakEntry(functionDefinition, &usingBe, JS_ATOM_NULL, -1, -1, 0);
            jsAddUsingCatch(s, isAwaitUsing);
        }

        if (jsParseStatement(s))
            return -1;

        if (token == TOK_USING) {
            popBreakEntry(s);
        }
    }
    
    closeScopes(s, s->currentFunction->scopeLevel, blockScopeLevel);

    emit_label(s, labelCont);
    if (isForOf) {
        if (isAsync) {
            /* stack: iter_obj next catch_offset */
            /* call the next method */
            emitOther(s); 
            /* get the result of the promise */
            emitOther(s);
            /* unwrap the value and done values */
            emitOther(s);
        } else {
            emitU8(s, 0);
        }
    } else {
        emitOther(s);
    }
    /* on stack: enum_rec / enum_obj value bool */
    emitGoto(s, OP_if_false, labelNext);
    /* drop the undefined value from for_xx_next */
    emitOther(s);

    emit_label(s, labelBreak);
    if (isForOf) {
        /* close and drop enum_rec */
        emitIteratorClose(s, isAsync, FALSE);
    } else {
        emitOther(s);
    }
    popBreakEntry(s);
    pop_scope(s);
    return 0;
}

static void setEvalReturnValueUndefined(JSParseState *s)
{
    if (s->currentFunction->evalReturnValueIndex >= 0) {
        emitOther(s);
        emitU16(s, s->currentFunction->evalReturnValueIndex);
    }
}

/* after the declaration of exported names inside a namespace body: copy the
   variables created since 'first' onto the namespace object (argument 0) */
static __exception int jsNamespaceExportSync(JSParseState *s, int first)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    int i;
    for (i = first; i < functionDefinition->variableCount; i++) {
        JSAtom a = functionDefinition->variables[i].var_name;
        int j;
        BOOL dup = FALSE;
        if (a == JS_ATOM_NULL || a == JS_ATOM__default_ || a == JS_ATOM_this ||
            a == JS_ATOM_new_target || a == JS_ATOM_arguments  ||
            functionDefinition->variables[i].isEnumMember)
            continue;
        {
            char buffer[8];
            const char *nm = JS_AtomGetStr(s->context, buffer, sizeof(buffer), a);
            /* hidden compiler variables: <class_fields_init>, <brand>, #private, *default* */
            if (nm[0] == '<' || nm[0] == '#' || nm[0] == '*')
                continue;
        }
        for (j = first; j < i; j++)
            if (functionDefinition->variables[j].var_name == a)
                dup = TRUE;
        if (dup)
            continue;
        functionDefinition->variables[i].isNanosecondsExport = 1;
        if (functionDefinition->nanosecondsName != JS_ATOM_NULL && s->nanosecondsCount < 64) {
            s->nanosecondsOwner[s->nanosecondsCount] = s->context->DupAtom(functionDefinition->nanosecondsName);
            s->nanosecondsMember[s->nanosecondsCount++] = s->context->DupAtom(a);
        }
        emitU16(s, 0);
        emitOperation(s, OP_scope_get_var);
        emitAtom(s, a);
        emitU16(s, functionDefinition->scopeLevel);
        emitAtom(s, a);
        emitOther(s);
    }
    return 0;
}

/* 'namespace N { ... }' ("use types" mode): lowered to a var N and a call of an
   arrow function taking N || (N = {}). The current token is the name N. Dotted
   names are handled by the function parser. Exported declarations of the body
   are copied onto the namespace object. */
static __exception int jsParseNamespaceDeclaration(JSParseState *s, BOOL exportFlag)
{
    JSContext *context = s->context;
    JSFunctionDef *functionDefinition = s->currentFunction;
    JSAtom name;
    int labelHave;

    if (s->token.value != TOK_IDENT || s->token.u.identifier.isReserved)
        return jsParseError(s, "namespace name expected");
    name = context->DupAtom(s->token.u.identifier.atom);
    if (jsDefineVariable(s, name, TOK_VAR)) {
        context->FreeAtom(name);
        return -1;
    }
    s->nanosecondsPending = TRUE;
    s->nanosecondsPendingName = name;
    if (jsParseFunctionDecl2(s, JSParseFunctionEnum::JS_PARSE_FUNC_ARROW, JS_FUNC_NORMAL,
                                JS_ATOM_NULL, s->token.pointer,
                                JSParseExportEnum::JS_PARSE_EXPORT_NONE, NULL)) {
        s->nanosecondsPending = FALSE;
        context->FreeAtom(name);
        return -1;
    }
    labelHave = newLabel(s);
    emitOperation(s, OP_scope_get_var);
    emitAtom(s, name);
    emitU16(s, functionDefinition->scopeLevel);
    emitOther(s);
    emitGoto(s, OP_if_true, labelHave);
    emitOther(s);
    emitOther(s);
    emitOther(s);
    emitU16(s, functionDefinition->scopeLevel);
    emit_label(s, labelHave);
    emitOperation(s, OP_call);
    emitU16(s, 1);
    emitOther(s);
    if (exportFlag) {
        emitU16(s, 0);
        emitOperation(s, OP_scope_get_var);
        emitAtom(s, name);
        emitU16(s, functionDefinition->scopeLevel);
        emitAtom(s, name);
        emitOther(s);
    }
    context->FreeAtom(name);
    return 0;
}

/* 'enum Name { A, B = 5, C }' ("use types" mode): lowered to a const holding
   an object with one property per member. Members without initializer count
   up from the previous integer literal. Numeric members also get the TypeScript
   reverse mapping (E[E["A"] = 0] = "A"): always for a literal or implicit
   value, decided at run time with typeof for a computed value, never for a
   string literal. The current token is 'enum'. */
static __exception int jsParseEnumDeclaration(JSParseState *s, BOOL exportFlag)
{
    JSContext *context = s->context;
    JSFunctionDef *functionDefinition = s->currentFunction;
    JSAtom name = JS_ATOM_NULL, member;
    BOOL known = TRUE;
    int rev, ord;
    int32_t nextValue = 0;

    if (nextToken(s))
        return -1;
    if (s->token.value != TOK_IDENT || s->token.u.identifier.isReserved)
        return jsParseError(s, "enum name expected");
    name = context->DupAtom(s->token.u.identifier.atom);
    /* a 'var' like in TypeScript: a later declaration of the same name adds members to the
       same object */
    if (nextToken(s) || jsDefineVariable(s, name, TOK_VAR))
        goto fail;
    if (exportFlag &&
        !addExportEntry(s, functionDefinition->module, name, name, JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL))
        goto fail;
    if (jsParseExpect(s, '{'))
        goto fail;
    {
        int labelHave = newLabel(s);
        emitOperation(s, OP_scope_get_var);
        emitAtom(s, name);
        emitU16(s, functionDefinition->scopeLevel);
        emitOther(s);
        emitGoto(s, OP_if_true, labelHave);
        emitOther(s);
        emitOther(s);
        emitOther(s);
        emitU16(s, functionDefinition->scopeLevel);
        emit_label(s, labelHave);
    }
    /* the members are constants of a scope around the initializers: a member names the earlier ones */
    if (push_scope(s) < 0)
        goto fail;
    ord = functionDefinition->enumBlocks++;
    for (int ri = 0; ri < functionDefinition->enumRegisterCount; ri++) {
        /* the members of earlier blocks of the same enum */
        if (functionDefinition->enumRegister[ri].ord < ord && functionDefinition->enumRegister[ri].name == name &&
            jsDefineVariable(s, functionDefinition->enumRegister[ri].member, TOK_CONST) == 0) {
            functionDefinition->variables[functionDefinition->variableCount - 1].isEnumMember = 1;
            emitOperation(s, OP_scope_put_var_init);
            emitAtom(s, functionDefinition->enumRegister[ri].member);
            emitU16(s, functionDefinition->scopeLevel);
        }
    }
    while (s->token.value != '}') {
        BOOL isId = FALSE;
        if (s->token.value == TOK_IDENT) {
            isId = !s->token.u.identifier.isReserved && s->token.u.identifier.atom != JS_ATOM_eval &&
                    s->token.u.identifier.atom != JS_ATOM_arguments;
            member = context->DupAtom(s->token.u.identifier.atom);
        } else if (s->token.value == TOK_STRING) {
            member = context->ValueToAtom(s->token.u.str.str);
            if (member == JS_ATOM_NULL)
                goto fail;
        } else {
            jsParseError(s, "enum member name expected");
            goto fail;
        }
        if (nextToken(s)) {
            context->FreeAtom(member);
            goto fail;
        }
        rev = 1;
        if (s->token.value == '=') {
            if (nextToken(s)) {
                context->FreeAtom(member);
                goto fail;
            }
            known = FALSE;
            rev = 2;
            if (s->token.value == TOK_STRING) {
                int t2 = peekToken(s, FALSE);
                if (t2 == ',' || t2 == '}')
                    rev = 0;
            }
            if (s->token.value == TOK_NUMBER && s->token.u.number.value.tag() == JS_TAG_INT) {
                int t = peekToken(s, FALSE);
                if (t == ',' || t == '}') {
                    known = TRUE;
                    rev = 1;
                    nextValue = s->token.u.number.value.as_int();
                }
            }
            if (jsParseAssignExpression(s)) {
                context->FreeAtom(member);
                goto fail;
            }
        } else {
            if (!known) {
                context->FreeAtom(member);
                jsParseError(s, "an enum member after a computed value needs an initializer");
                goto fail;
            }
            emitU32(s, nextValue);
        }
        if (isId) {
            if (jsDefineVariable(s, member, TOK_CONST)) {
                context->FreeAtom(member);
                goto fail;
            }
            functionDefinition->variables[functionDefinition->variableCount - 1].isEnumMember = 1;
            emitOperation(s, OP_scope_put_var_init);
            emitAtom(s, member);
            emitU16(s, functionDefinition->scopeLevel);
            if (jsExpandArray(context, &functionDefinition->enumRegister, &functionDefinition->enumRegisterSize, functionDefinition->enumRegisterCount + 1)) {
                context->FreeAtom(member);
                goto fail;
            }
            functionDefinition->enumRegister[functionDefinition->enumRegisterCount].ord = ord;
            functionDefinition->enumRegister[functionDefinition->enumRegisterCount].name = context->DupAtom(name);
            functionDefinition->enumRegister[functionDefinition->enumRegisterCount++].member = context->DupAtom(member);
        }
        if (known) {
            if (nextValue == INT32_MAX)
                known = FALSE;
            else
                nextValue++;
        }
        if (rev == 1) {
            /* obj val -> obj val ; obj[val] = "member" */
            emitAtom(s, member);
            emitOther(s);
        } else if (rev == 2) {
            int labelSkip = newLabel(s);
            emitOther(s);
            emitOther(s);
            emitAtom(s, JS_ATOM_number);
            emitOther(s);
            emitGoto(s, OP_if_false, labelSkip);
            emitAtom(s, member);
            emitOther(s);
            emit_label(s, labelSkip);
        }
        emitAtom(s, member);
        context->FreeAtom(member);
        if (s->token.value != ',')
            break;
        if (nextToken(s))
            goto fail;
    }
    if (jsParseExpect(s, '}'))
        goto fail;
    pop_scope(s);
    emitOther(s);
    context->FreeAtom(name);
    return 0;
 fail:
    context->FreeAtom(name);
    return -1;
}

static __exception int jsParseStatementOrDeclaration(JSParseState *s,
                                                  int declarationMask)
{
    JSContext *context = s->context;
    JSAtom labelName;
    int token;

    /* specific label handling */
    /* XXX: support multiple labels on loop statements */
    labelName = JS_ATOM_NULL;
    if (isLabel(s)) {
        BlockEnv *be;

        labelName = context->DupAtom(s->token.u.identifier.atom);

        for (be = s->currentFunction->topBreak; be; be = be->prev) {
            if (be->labelName == labelName) {
                jsParseError(s, "duplicate label name");
                goto fail;
            }
        }

        if (nextToken(s))
            goto fail;
        if (jsParseExpect(s, ':'))
            goto fail;
        if (s->token.value != TOK_FOR
        &&  s->token.value != TOK_DO
        &&  s->token.value != TOK_WHILE) {
            /* labelled regular statement */
            int labelBreak, mask;
            BlockEnv breakEntry;

            labelBreak = newLabel(s);
            pushBreakEntry(s->currentFunction, &breakEntry,
                             labelName, labelBreak, -1, 0);
            breakEntry.isRegularStatement = TRUE;
            if (!(s->currentFunction->jsMode & JS_MODE_STRICT) &&
                (declarationMask & DECL_MASK_FUNC_WITH_LABEL)) {
                mask = DECL_MASK_FUNC | DECL_MASK_FUNC_WITH_LABEL;
            } else {
                mask = 0;
            }
            if (jsParseStatementOrDeclaration(s, mask))
                goto fail;
            emit_label(s, labelBreak);
            popBreakEntry(s);
            goto done;
        }
    }

    switch(token = s->token.value) {
    case '{':
        if (jsParseBlock(s))
            goto fail;
        break;
    case TOK_RETURN:
        {
            const uint8_t *operationTokenPointer;
            if (s->currentFunction->isEval) {
                jsParseError(s, "return not in a function");
                goto fail;
            }
            if (s->currentFunction->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT) {
                jsParseError(s, "return in a static initializer block");
                goto fail;
            }
            operationTokenPointer = s->token.pointer;
            if (nextToken(s))
                goto fail;
            if (s->token.value != ';' && s->token.value != '}' && !s->gotLf) {
                if (jsParseExpression(s))
                    goto fail;
                emitSourcePosition(s, operationTokenPointer);
                emitReturn(s, TRUE);
            } else {
                emitSourcePosition(s, operationTokenPointer);
                emitReturn(s, FALSE);
            }
            if (jsParseExpectSemi(s))
                goto fail;
        }
        break;
    case TOK_THROW:
        {
            const uint8_t *operationTokenPointer;
            operationTokenPointer = s->token.pointer;
            if (nextToken(s))
                goto fail;
            if (s->gotLf) {
                jsParseError(s, "line terminator not allowed after throw");
                goto fail;
            }
            if (jsParseExpression(s))
                goto fail;
            emitSourcePosition(s, operationTokenPointer);
            emitOperation(s, OP_throw);
            if (jsParseExpectSemi(s))
                goto fail;
        }
        break;
    case TOK_AWAIT:
        /* Check for 'await using' declaration */
        {
            int returnValue = checkAwaitUsing(s);
            if (returnValue < 0)
                goto fail;
            if (returnValue) {
                if (!(declarationMask & DECL_MASK_USING)) {
                    jsParseError(s, "using declaration is not allowed in this context");
                    goto fail;
                }
                s->currentFunction->hasAwait = TRUE;
                if (nextToken(s)) /* skip 'using' */
                    goto fail;
                if (jsParseVariable(s, PF_IN_ACCEPTED, TOK_USING, /*export_flag*/FALSE, TRUE))
                    goto fail;
                if (jsParseExpectSemi(s))
                    goto fail;
                break;
            }
        }
        goto hasexpr;
    case TOK_LET:
    case TOK_CONST:
        if (token == TOK_CONST && (s->currentFunction->jsMode & JS_MODE_TYPES) &&
            peekToken(s, FALSE) == TOK_ENUM) {
            /* 'const enum' is treated as a plain enum */
            if (!(declarationMask & DECL_MASK_OTHER)) {
                jsParseError(s, "lexical declarations can't appear in single-statement context");
                goto fail;
            }
            if (nextToken(s) || jsParseEnumDeclaration(s, FALSE))
                goto fail;
            break;
        }
    haslet:
        if (!(declarationMask & DECL_MASK_OTHER)) {
            jsParseError(s, "lexical declarations can't appear in single-statement context");
            goto fail;
        }
        /* fall thru */
    case TOK_VAR:
        if (nextToken(s))
            goto fail;
        if (jsParseVariable(s, TRUE, token, FALSE, FALSE))
            goto fail;
        if (jsParseExpectSemi(s))
            goto fail;
        break;
    case TOK_IF:
        {
            int label1, label2, mask;
            if (nextToken(s))
                goto fail;
            /* create a new scope for `let f;if(1) function f(){}` */
            if (push_scope(s) < 0)
                goto fail;
            setEvalReturnValueUndefined(s);
            if (jsParseExpressionParen(s))
                goto fail;
            label1 = emitGoto(s, OP_if_false, -1);
            if (s->currentFunction->jsMode & JS_MODE_STRICT)
                mask = 0;
            else
                mask = DECL_MASK_FUNC; /* Annex B.3.4 */

            if (jsParseStatementOrDeclaration(s, mask))
                goto fail;

            if (s->token.value == TOK_ELSE) {
                label2 = emitGoto(s, OP_goto, -1);
                if (nextToken(s))
                    goto fail;

                emit_label(s, label1);
                if (jsParseStatementOrDeclaration(s, mask))
                    goto fail;

                label1 = label2;
            }
            emit_label(s, label1);
            pop_scope(s);
        }
        break;
    case TOK_WHILE:
        {
            int labelCont, labelBreak;
            BlockEnv breakEntry;

            labelCont = newLabel(s);
            labelBreak = newLabel(s);

            pushBreakEntry(s->currentFunction, &breakEntry,
                             labelName, labelBreak, labelCont, 0);

            if (nextToken(s))
                goto fail;

            setEvalReturnValueUndefined(s);

            emit_label(s, labelCont);
            if (jsParseExpressionParen(s))
                goto fail;
            emitGoto(s, OP_if_false, labelBreak);

            if (jsParseStatement(s))
                goto fail;
            emitGoto(s, OP_goto, labelCont);

            emit_label(s, labelBreak);

            popBreakEntry(s);
        }
        break;
    case TOK_DO:
        {
            int labelCont, labelBreak, label1;
            BlockEnv breakEntry;

            labelCont = newLabel(s);
            labelBreak = newLabel(s);
            label1 = newLabel(s);

            pushBreakEntry(s->currentFunction, &breakEntry,
                             labelName, labelBreak, labelCont, 0);

            if (nextToken(s))
                goto fail;

            emit_label(s, label1);

            setEvalReturnValueUndefined(s);

            if (jsParseStatement(s))
                goto fail;

            emit_label(s, labelCont);
            if (jsParseExpect(s, TOK_WHILE))
                goto fail;
            if (jsParseExpressionParen(s))
                goto fail;
            /* Insert semicolon if missing */
            if (s->token.value == ';') {
                if (nextToken(s))
                    goto fail;
            }
            emitGoto(s, OP_if_true, label1);

            emit_label(s, labelBreak);

            popBreakEntry(s);
        }
        break;
    case TOK_FOR:
        {
            int labelCont, labelBreak, labelBody, labelTest;
            int blockScopeLevel, isAwaitUsing = FALSE;
            BlockEnv breakEntry;
            int token, bits;
            BOOL isAsync;

            if (nextToken(s))
                goto fail;

            setEvalReturnValueUndefined(s);
            bits = 0;
            isAsync = FALSE;
            if (s->token.value == '(') {
                jsParseSkipParensToken(s, &bits, FALSE);
            } else if (s->token.value == TOK_AWAIT) {
                if (!(s->currentFunction->functionKind & JS_FUNC_ASYNC)) {
                    jsParseError(s, "for await is only valid in asynchronous functions");
                    goto fail;
                }
                isAsync = TRUE;
                if (nextToken(s))
                    goto fail;
                s->currentFunction->hasAwait = TRUE;
            }
            if (jsParseExpect(s, '('))
                goto fail;

            if (!(bits & SKIP_HAS_SEMI)) {
                /* parse for/in or for/of */
                if (jsParseForInOf(s, labelName, isAsync))
                    goto fail;
                break;
            }
            blockScopeLevel = s->currentFunction->scopeLevel;

            /* create scope for the lexical variables declared in the initial,
               test and increment expressions */
            if (push_scope(s) < 0)
                goto fail;

            labelCont = newLabel(s);
            labelBreak = newLabel(s);
            pushBreakEntry(s->currentFunction, &breakEntry,
                             labelName, labelBreak, labelCont, 0);

            /* initial expression */
            token = s->token.value;
            if (token != ';') {
                switch (isLet(s, DECL_MASK_OTHER)) {
                case TRUE:
                    token = TOK_LET;
                    break;
                case FALSE:
                    break;
                default:
                    goto fail;
                }
                if (token == TOK_AWAIT) {
                    int returnValue = checkAwaitUsing(s);
                    if (returnValue < 0)
                        goto fail;
                    if (returnValue) {
                        token = TOK_USING;
                        isAwaitUsing = TRUE;
                        s->currentFunction->hasAwait = TRUE;
                    }
                } else if (token == TOK_IDENT && isUsing(s)) {
                    token = TOK_USING;
                }
                
                if (token == TOK_VAR || token == TOK_LET || token == TOK_CONST || token == TOK_USING) {
                    if (nextToken(s))
                        goto fail;
                    if (jsParseVariable(s, FALSE, token, FALSE, isAwaitUsing))
                        goto fail;
                } else {
                    if (jsParseExpr2(s, FALSE))
                        goto fail;
                    emitOther(s);
                }

                /* close the closures before the first iteration */
                closeScopes(s, s->currentFunction->scopeLevel, blockScopeLevel);
            }
            if (jsParseExpect(s, ';'))
                goto fail;

            labelTest = newLabel(s);
            labelBody = newLabel(s);

            /* test expression */
            if (s->token.value == ';') {
                /* no test expression */
                labelTest = labelBody;
            } else {
                emit_label(s, labelTest);
                if (jsParseExpression(s))
                    goto fail;
                emitGoto(s, OP_if_false, labelBreak);
            }
            if (jsParseExpect(s, ';'))
                goto fail;

            if (s->token.value == ')') {
                /* no end expression */
                breakEntry.labelCont = labelCont = labelTest;
            } else {
                /* skip the end expression */
                emitGoto(s, OP_goto, labelBody);

                emit_label(s, labelCont);
                if (jsParseExpression(s))
                    goto fail;
                emitOther(s);
                if (labelTest != labelBody)
                    emitGoto(s, OP_goto, labelTest);
            }
            if (jsParseExpect(s, ')'))
                goto fail;

            emit_label(s, labelBody);
            if (jsParseStatement(s))
                goto fail;

            /* close the closures before the next iteration */
            /* XXX: check continue case */
            closeScopes(s, s->currentFunction->scopeLevel, blockScopeLevel);

            emitGoto(s, OP_goto, labelCont);

            emit_label(s, labelBreak);

            popBreakEntry(s);
            pop_scope(s);
        }
        break;
    case TOK_BREAK:
    case TOK_CONTINUE:
        {
            int isCont = s->token.value - TOK_BREAK;
            int label;

            if (nextToken(s))
                goto fail;
            if (!s->gotLf && s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved)
                label = s->token.u.identifier.atom;
            else
                label = JS_ATOM_NULL;
            if (emitBreak(s, label, isCont))
                goto fail;
            if (label != JS_ATOM_NULL) {
                if (nextToken(s))
                    goto fail;
            }
            if (jsParseExpectSemi(s))
                goto fail;
        }
        break;
    case TOK_SWITCH:
        {
            int labelCase, labelBreak, label1;
            int defaultLabelPosition;
            BlockEnv breakEntry;

            if (nextToken(s))
                goto fail;

            setEvalReturnValueUndefined(s);
            if (jsParseExpressionParen(s))
                goto fail;

            if (push_scope(s) < 0)
                goto fail;
            labelBreak = newLabel(s);
            pushBreakEntry(s->currentFunction, &breakEntry,
                             labelName, labelBreak, -1, 1);

            if (jsParseExpect(s, '{'))
                goto fail;

            defaultLabelPosition = -1;
            labelCase = -1;
            while (s->token.value != '}') {
                if (s->token.value == TOK_CASE) {
                    label1 = -1;
                    if (labelCase >= 0) {
                        /* skip the case if needed */
                        label1 = emitGoto(s, OP_goto, -1);
                    }
                    emit_label(s, labelCase);
                    labelCase = -1;
                    for (;;) {
                        /* parse a sequence of case clauses */
                        if (nextToken(s))
                            goto fail;
                        emitOther(s);
                        if (jsParseExpression(s))
                            goto fail;
                        if (jsParseExpect(s, ':'))
                            goto fail;
                        emitOther(s);
                        if (s->token.value == TOK_CASE) {
                            label1 = emitGoto(s, OP_if_true, label1);
                        } else {
                            labelCase = emitGoto(s, OP_if_false, -1);
                            emit_label(s, label1);
                            break;
                        }
                    }
                } else if (s->token.value == TOK_DEFAULT) {
                    if (nextToken(s))
                        goto fail;
                    if (jsParseExpect(s, ':'))
                        goto fail;
                    if (defaultLabelPosition >= 0) {
                        jsParseError(s, "duplicate default");
                        goto fail;
                    }
                    if (labelCase < 0) {
                        /* falling thru direct from switch expression */
                        labelCase = emitGoto(s, OP_goto, -1);
                    }
                    /* Emit a dummy label opcode. Label will be patched after
                       the end of the switch body. Do not use emit_label(s, 0)
                       because it would clobber label 0 address, preventing
                       proper optimizer operation.
                     */
                    emitOperation(s, OP_label);
                    emitU32(s, 0);
                    defaultLabelPosition = 1;
                } else {
                    if (labelCase < 0) {
                        /* falling thru direct from switch expression */
                        jsParseError(s, "invalid switch statement");
                        goto fail;
                    }
                    if (jsParseStatementOrDeclaration(s, DECL_MASK_ALL & ~DECL_MASK_USING))
                        goto fail;
                }
            }
            if (jsParseExpect(s, '}'))
                goto fail;
            if (defaultLabelPosition >= 0) {
                s->currentFunction->labelSlots[labelCase].position = 0;
            } else {
                emit_label(s, labelCase);
            }
            emit_label(s, labelBreak);
            emitOther(s); /* drop the switch expression */

            popBreakEntry(s);
            pop_scope(s);
        }
        break;
    case TOK_TRY:
        {
            int labelCatch, labelCatch2, labelFinally, labelEnd;
            JSAtom name;
            BlockEnv blockEnv;

            if (nextToken(s))
                goto fail;
            labelCatch = newLabel(s);
            labelCatch2 = newLabel(s);
            labelFinally = newLabel(s);
            labelEnd = newLabel(s);

            emitGoto(s, OP_catch, labelCatch);

            pushBreakEntry(s->currentFunction, &blockEnv,
                             JS_ATOM_NULL, -1, -1, 1);
            blockEnv.labelFinally = labelFinally;

            setEvalReturnValueUndefined(s);
            if (jsParseBlock(s))
                goto fail;

            popBreakEntry(s);

            if (jsIsLiveCode(s)) {
                /* drop the catch offset */
                emitOther(s);
                /* must push dummy value to keep same stack size */
                emitOther(s);
                emitGoto(s, OP_gosub, labelFinally);
                emitOther(s);

                emitGoto(s, OP_goto, labelEnd);
            }

            if (s->token.value == TOK_CATCH) {
                if (nextToken(s))
                    goto fail;

                if (push_scope(s) < 0)  /* catch variable */
                    goto fail;
                emit_label(s, labelCatch);

                if (s->token.value == '{') {
                    /* support optional-catch-binding feature */
                    emitOther(s);    /* pop the exception object */
                } else {
                    if (jsParseExpect(s, '('))
                        goto fail;
                    if (!(s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved)) {
                        if (s->token.value == '[' || s->token.value == '{') {
                            /* XXX: TOK_LET is not completely correct */
                            if (jsParseDestructuringElement(s, TOK_LET, 0, TRUE, -1, TRUE, FALSE) < 0)
                                goto fail;
                        } else {
                            jsParseError(s, "identifier expected");
                            goto fail;
                        }
                    } else {
                        name = context->DupAtom(s->token.u.identifier.atom);
                        if (nextToken(s)
                        ||  ((s->currentFunction->jsMode & JS_MODE_TYPES) && s->token.value == ':' &&
                             jsSkipColonType(s))
                        ||  jsDefineVariable(s, name, TOK_CATCH) < 0) {
                            context->FreeAtom(name);
                            goto fail;
                        }
                        /* store the exception value in the catch variable */
                        emitU16(s, s->currentFunction->scopeLevel);
                    }
                    if (jsParseExpect(s, ')'))
                        goto fail;
                }
                /* XXX: should keep the address to nop it out if there is no finally block */
                emitGoto(s, OP_catch, labelCatch2);

                if (push_scope(s) < 0)  /* catch block */
                    goto fail;
                pushBreakEntry(s->currentFunction, &blockEnv, JS_ATOM_NULL,
                                 -1, -1, 1);
                blockEnv.labelFinally = labelFinally;

                setEvalReturnValueUndefined(s);
                if (jsParseBlock(s))
                    goto fail;

                popBreakEntry(s);
                pop_scope(s);  /* catch block */
                pop_scope(s);  /* catch variable */

                if (jsIsLiveCode(s)) {
                    /* drop the catch2 offset */
                    emitOther(s);
                    /* XXX: should keep the address to nop it out if there is no finally block */
                    /* must push dummy value to keep same stack size */
                    emitOther(s);
                    emitGoto(s, OP_gosub, labelFinally);
                    emitOther(s);
                    emitGoto(s, OP_goto, labelEnd);
                }
                /* catch exceptions thrown in the catch block to execute the
                 * finally clause and rethrow the exception */
                emit_label(s, labelCatch2);
                /* catch value is at TOS, no need to push undefined */
                emitGoto(s, OP_gosub, labelFinally);
                emitOperation(s, OP_throw);

            } else if (s->token.value == TOK_FINALLY) {
                /* finally without catch : execute the finally clause
                 * and rethrow the exception */
                emit_label(s, labelCatch);
                /* catch value is at TOS, no need to push undefined */
                emitGoto(s, OP_gosub, labelFinally);
                emitOperation(s, OP_throw);
            } else {
                jsParseError(s, "expecting catch or finally");
                goto fail;
            }
            emit_label(s, labelFinally);
            if (s->token.value == TOK_FINALLY) {
                int savedEvalReturnValueIndex = 0; /* avoid warning */

                if (nextToken(s))
                    goto fail;
                /* on the stack: ret_value gosub_ret_value */
                pushBreakEntry(s->currentFunction, &blockEnv, JS_ATOM_NULL,
                                 -1, -1, 2);

                if (s->currentFunction->evalReturnValueIndex >= 0) {
                    /* 'finally' updates eval_ret only if not a normal
                       termination */
                    savedEvalReturnValueIndex =
                        addVariable(s->context, s->currentFunction, JS_ATOM__ret_);
                    if (savedEvalReturnValueIndex < 0)
                        goto fail;
                    emitU16(s, s->currentFunction->evalReturnValueIndex);
                    emitU16(s, savedEvalReturnValueIndex);
                    setEvalReturnValueUndefined(s);
                }

                if (jsParseBlock(s))
                    goto fail;

                if (s->currentFunction->evalReturnValueIndex >= 0) {
                    emitU16(s, savedEvalReturnValueIndex);
                    emitU16(s, s->currentFunction->evalReturnValueIndex);
                }
                popBreakEntry(s);
            }
            emitOperation(s, OP_ret);
            emit_label(s, labelEnd);
        }
        break;
    case ';':
        /* empty statement */
        if (nextToken(s))
            goto fail;
        break;
    case TOK_WITH:
        if (s->currentFunction->jsMode & JS_MODE_STRICT) {
            jsParseError(s, "invalid keyword: with");
            goto fail;
        } else {
            int withIndex;

            if (nextToken(s))
                goto fail;

            if (jsParseExpressionParen(s))
                goto fail;

            if (push_scope(s) < 0)
                goto fail;
            withIndex = defineVariable(s, s->currentFunction, JS_ATOM__with_,
                                  JSVarDefEnum::JS_VAR_DEF_WITH);
            if (withIndex < 0)
                goto fail;
            emitOther(s);
            emitU16(s, withIndex);

            setEvalReturnValueUndefined(s);
            if (jsParseStatement(s))
                goto fail;

            /* Popping scope drops lexical context for the with object variable */
            pop_scope(s);
        }
        break;
    case TOK_FUNCTION:
        /* ES6 Annex B.3.2 and B.3.3 semantics */
        if (!(declarationMask & DECL_MASK_FUNC))
            goto functionDeclarationError;
        if (!(declarationMask & DECL_MASK_OTHER) && peekToken(s, FALSE) == '*')
            goto functionDeclarationError;
        goto parseFunctionVariable;
    case TOK_INTERFACE:
        /* a strict mode reserved word: only 'interface Name' in "use types" mode */
        if (!(s->currentFunction->jsMode & JS_MODE_TYPES) || peekToken(s, TRUE) != TOK_IDENT) {
            jsParseError(s, "unexpected token in expression: 'interface'");
            goto fail;
        }
        if (jsParseInterfaceDeclaration(s))
            goto fail;
        break;
    case TOK_IDENT:
        if ((s->currentFunction->jsMode & JS_MODE_TYPES) && peekToken(s, TRUE) == TOK_IDENT) {
            /* declarations that only exist for the type system */
            if (s->token.u.identifier.atom == JS_ATOM_type) {
                if (jsParseTypeAliasDeclaration(s))
                    goto fail;
                break;
            }
            if (s->token.u.identifier.atom == JS_ATOM_interface) {
                if (jsParseInterfaceDeclaration(s))
                    goto fail;
                break;
            }
            if (s->token.u.identifier.atom == JS_ATOM_abstract) {
                /* abstract class: the modifier is erased */
                const uint8_t *savePointer = s->token.pointer;
                (void)savePointer;
                if (!(declarationMask & DECL_MASK_OTHER)) {
                    jsParseError(s, "class declarations can't appear in single-statement context");
                    goto fail;
                }
                if (nextToken(s))
                    goto fail;
                if (s->token.value != TOK_CLASS) {
                    jsParseError(s, "'class' expected after 'abstract'");
                    goto fail;
                }
                if (jsParseClass(s, FALSE, JSParseExportEnum::JS_PARSE_EXPORT_NONE))
                    return -1;
                break;
            }
        }
        if ((s->currentFunction->jsMode & JS_MODE_TYPES) &&
            s->token.u.identifier.atom == JS_ATOM_namespace &&
            peekToken(s, TRUE) == TOK_IDENT) {
            if (nextToken(s) || jsParseNamespaceDeclaration(s, FALSE))
                goto fail;
            break;
        }
        if ((s->currentFunction->jsMode & JS_MODE_TYPES) &&
            s->token.u.identifier.atom == JS_ATOM_declare) {
            int t = peekToken(s, TRUE);
            if (t == TOK_IDENT || t == TOK_FUNCTION || t == TOK_CONST ||
                t == TOK_VAR || t == TOK_CLASS || t == TOK_ENUM ||
                t == TOK_INTERFACE) {
                if (jsParseDeclare(s))
                    goto fail;
                break;
            }
        }
        if (s->token.u.identifier.isReserved) {
            jsParseErrorReservedIdentifier(s);
            goto fail;
        }
        /* Determine if `let` introduces a Declaration or an ExpressionStatement */
        switch (isLet(s, declarationMask)) {
        case TRUE:
            token = TOK_LET;
            goto haslet;
        case FALSE:
            break;
        default:
            goto fail;
        }
        if (tokenIsPseudoKeyword(s, JS_ATOM_async) &&
            peekToken(s, TRUE) == TOK_FUNCTION) {
            if (!(declarationMask & DECL_MASK_OTHER)) {
            functionDeclarationError:
                jsParseError(s, "function declarations can't appear in single-statement context");
                goto fail;
            }
        parseFunctionVariable:
            if (jsParseFunctionDeclaration(s, JSParseFunctionEnum::JS_PARSE_FUNC_VAR,
                                       JS_FUNC_NORMAL, JS_ATOM_NULL,
                                       s->token.pointer))
                goto fail;
            break;
        } else if (isUsing(s)) {
            JSFunctionDef *functionDefinition = s->currentFunction;
            if (!(declarationMask & DECL_MASK_USING)) {
                jsParseError(s, "using declaration is not allowed in this context");
                goto fail;
            }
            if (functionDefinition->isEval &&
                (functionDefinition->evalType == JS_EVAL_TYPE_GLOBAL ||
                 functionDefinition->evalType == JS_EVAL_TYPE_DIRECT ||
                 functionDefinition->evalType == JS_EVAL_TYPE_INDIRECT) &&
                functionDefinition->scopeLevel == functionDefinition->bodyScope) {
                jsParseError(s, "using declaration is not allowed at the top level of a script");
                goto fail;
            }
            if (nextToken(s))
                goto fail;
            if (jsParseVariable(s, PF_IN_ACCEPTED, TOK_USING, /*export_flag*/FALSE, FALSE))
                goto fail;
            if (jsParseExpectSemi(s))
                goto fail;
            break;
        }
        goto hasexpr;

    case '@':
        if (s->currentFunction->jsMode & JS_MODE_TYPES) {
            if (jsParseDecorators(s))
                goto fail;
            if (s->token.value != TOK_CLASS) {
                if (s->token.value == TOK_EXPORT && s->currentFunction->module) {
                    if (jsParseExport(s))
                        goto fail;
                    break;
                }
                jsParseError(s, "a decorator must be followed by a class");
                goto fail;
            }
        }
        /* fall through */
    case TOK_CLASS:
        if (!(declarationMask & DECL_MASK_OTHER)) {
            jsParseError(s, "class declarations can't appear in single-statement context");
            goto fail;
        }
        if (jsParseClass(s, FALSE, JSParseExportEnum::JS_PARSE_EXPORT_NONE))
            return -1;
        break;

    case TOK_DEBUGGER:
        /* currently no debugger, so just skip the keyword */
        if (nextToken(s))
            goto fail;
        if (jsParseExpectSemi(s))
            goto fail;
        break;

    case TOK_ENUM:
        if (s->currentFunction->jsMode & JS_MODE_TYPES) {
            if (!(declarationMask & DECL_MASK_OTHER)) {
                jsParseError(s, "lexical declarations can't appear in single-statement context");
                goto fail;
            }
            if (jsParseEnumDeclaration(s, FALSE))
                goto fail;
            break;
        }
        jsUnsupportedKeyword(s, s->token.u.identifier.atom);
        goto fail;
    case TOK_EXPORT:
        if ((s->currentFunction->jsMode & JS_MODE_TYPES) && s->currentFunction->is_namespace) {
            int first = s->currentFunction->variableCount;
            if (nextToken(s))
                goto fail;
            if (s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_namespace &&
                peekToken(s, TRUE) == TOK_IDENT) {
                if (nextToken(s) || jsParseNamespaceDeclaration(s, TRUE))
                    goto fail;
                break;
            }
            if (jsParseStatementOrDeclaration(s, DECL_MASK_ALL))
                goto fail;
            if (jsNamespaceExportSync(s, first))
                goto fail;
            if (jsExpandArray(s->context, &s->currentFunction->nanosecondsRanges, &s->currentFunction->nanosecondsRangeSize,
                                2 * s->currentFunction->nanosecondsRangeCount + 2))
                goto fail;
            s->currentFunction->nanosecondsRanges[2 * s->currentFunction->nanosecondsRangeCount] = first;
            s->currentFunction->nanosecondsRanges[2 * s->currentFunction->nanosecondsRangeCount + 1] = s->currentFunction->variableCount;
            s->currentFunction->nanosecondsRangeCount++;
            break;
        }
        return jsParseError(s, "export is only valid at the top level of a module");
    case TOK_EXTENDS:
        jsUnsupportedKeyword(s, s->token.u.identifier.atom);
        goto fail;

    default:
    hasexpr:
        emitSourcePosition(s, s->token.pointer);
        if (jsParseExpression(s))
            goto fail;
        if (s->currentFunction->evalReturnValueIndex >= 0) {
            /* store the expression value so that it can be returned
               by eval() */
            emitU16(s, s->currentFunction->evalReturnValueIndex);
        } else {
            emitOther(s); /* drop the result */
        }
        if (jsParseExpectSemi(s))
            goto fail;
        break;
    }
done:
    context->FreeAtom(labelName);
    return 0;
fail:
    context->FreeAtom(labelName);
    return -1;
}
