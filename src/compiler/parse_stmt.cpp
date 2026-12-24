/*
 * QuickJS Javascript Engine
 *
 * statement parser
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

static void push_break_entry(JSFunctionDef *fd, BlockEnv *be,
                             JSAtom label_name,
                             int label_break, int label_cont,
                             int drop_count)
{
    be->prev = fd->top_break;
    fd->top_break = be;
    be->label_name = label_name;
    be->label_break = label_break;
    be->label_cont = label_cont;
    be->drop_count = drop_count;
    be->label_finally = -1;
    be->scope_level = fd->scope_level;
    be->has_iterator = FALSE;
    be->is_async_iterator = FALSE;
    be->is_regular_stmt = FALSE;
    be->has_using = FALSE;
    be->is_await_using = FALSE;
    be->using_label_catch = -1;
    be->using_label_end = -1;
}

static void js_emit_dispose_scope(JSParseState *s, int scope,
                                  BOOL is_await_using)
{
    JSFunctionDef *fd = s->cur_func;
    int scope_idx;
    
    for(scope_idx = fd->scopes[scope].first; scope_idx >= 0;) {
        JSVarDef *vd = &fd->vars[scope_idx];
        if (vd->scope_level != scope)
            break;
        if (vd->var_kind == JSVarKindEnum::JS_VAR_USING) {
            if (is_await_using) {
                int label_catch, label_end;
                
                label_catch = emit_goto(s, OP_catch, -1);
                            
                emit_op(s, OP_using_dispose_async);
                emit_u16(s, scope_idx);
                
                emit_op(s, OP_await);
                emit_op(s, OP_drop);
                emit_op(s, OP_drop);
                            
                label_end = emit_goto(s, OP_goto, -1);

                emit_label(s, label_catch);
                emit_op(s, OP_using_dispose_merge);

                emit_label(s, label_end);
            } else {
                emit_op(s, OP_using_dispose);
                emit_u16(s, scope_idx);
            }
        }
        scope_idx = vd->scope_next;
    }
}

static void pop_break_entry(JSParseState *s)
{
    JSFunctionDef *fd = s->cur_func;
    BlockEnv *be;

    be = fd->top_break;
    if (be->has_using) {
        /* Normal exit: drop catch_offset, dispose */
        if (js_is_live_code(s)) {
            emit_op(s, OP_drop);
            emit_op(s, OP_using_dispose_init);
            js_emit_dispose_scope(s, fd->scope_level, be->is_await_using);
            emit_op(s, OP_using_dispose_end);
            emit_goto(s, OP_goto, be->using_label_end);
        }
        /* Catch handler: exception on stack */
        emit_label(s, be->using_label_catch);
        js_emit_dispose_scope(s, fd->scope_level, be->is_await_using);
        emit_op(s, OP_throw);
        emit_label(s, be->using_label_end);
    }
    
    fd->top_break = be->prev;
}

static void emit_iterator_close(JSParseState *s, BOOL is_async,
                                BOOL preserve_completion)
{
    int label_no_return, label_done;

    if (!is_async) {
        if (preserve_completion) {
            emit_op(s, OP_rot3r);
            emit_op(s, OP_undefined); /* dummy catch offset */
        }
        emit_op(s, OP_iterator_close);
        return;
    }

    if (preserve_completion) {
        /* iter_obj next completion -> completion iter_obj */
        emit_op(s, OP_nip);
        emit_op(s, OP_swap);
    } else {
        /* iter_obj next catch_offset -> iter_obj */
        emit_op(s, OP_drop);
        emit_op(s, OP_drop);
    }

    emit_op(s, OP_dup);
    emit_op(s, OP_is_undefined);
    label_done = emit_goto(s, OP_if_true, -1);

    emit_op(s, OP_get_field2);
    emit_atom(s, JS_ATOM_return);
    /* completion? iter_obj return_func */
    emit_op(s, OP_dup);
    emit_op(s, OP_is_undefined_or_null);
    label_no_return = emit_goto(s, OP_if_true, -1);
    emit_op(s, OP_call_method);
    emit_u16(s, 0);
    emit_op(s, OP_await);
    emit_goto(s, OP_goto, label_done);
    emit_label(s, label_no_return);
    emit_op(s, OP_drop);

    emit_label(s, label_done);
    emit_op(s, OP_drop);
}

static __exception int emit_break(JSParseState *s, JSAtom name, int is_cont)
{
    BlockEnv *top;
    int i, scope_level;

    scope_level = s->cur_func->scope_level;
    top = s->cur_func->top_break;
    while (top != NULL) {
        close_scopes(s, scope_level, top->scope_level);
        scope_level = top->scope_level;
        if (is_cont &&
            top->label_cont != -1 &&
            (name == JS_ATOM_NULL || top->label_name == name)) {
            /* continue stays inside the same block */
            emit_goto(s, OP_goto, top->label_cont);
            return 0;
        }
        if (!is_cont &&
            top->label_break != -1 &&
            ((name == JS_ATOM_NULL && !top->is_regular_stmt) ||
             top->label_name == name)) {
            emit_goto(s, OP_goto, top->label_break);
            return 0;
        }
        i = 0;
        if (top->has_iterator) {
            emit_iterator_close(s, top->is_async_iterator, FALSE);
            i += 3;
        }
        for(; i < top->drop_count; i++)
            emit_op(s, OP_drop);
        if (top->has_using) {
            emit_op(s, OP_using_dispose_init);
            js_emit_dispose_scope(s, top->scope_level, top->is_await_using);
            emit_op(s, OP_using_dispose_end);
        }
        if (top->label_finally != -1) {
            /* must push dummy value to keep same stack depth */
            emit_op(s, OP_undefined);
            emit_goto(s, OP_gosub, top->label_finally);
            emit_op(s, OP_drop);
        }
        top = top->prev;
    }
    if (name == JS_ATOM_NULL) {
        if (is_cont)
            return js_parse_error(s, "continue must be inside loop");
        else
            return js_parse_error(s, "break must be inside loop or switch");
    } else {
        return js_parse_error(s, "break/continue label not found");
    }
}

/* execute the finally blocks before return */
static void emit_return(JSParseState *s, BOOL hasval)
{
    BlockEnv *top;

    if (s->cur_func->ret_type != JSStaticType::JS_TYPE_NONE) {
        /* typed return value: a missing value is a TypeError at run time */
        if (!hasval) {
            emit_op(s, OP_undefined);
            hasval = TRUE;
        }
        tp_put_check(&s->cur_func->byte_code, s->cur_func->ret_type);
    }

    if (s->cur_func->func_kind != JS_FUNC_NORMAL) {
        if (!hasval) {
            /* no value: direct return in case of async generator */
            emit_op(s, OP_undefined);
            hasval = TRUE;
        } else if (s->cur_func->func_kind == JS_FUNC_ASYNC_GENERATOR) {
            /* the await must be done before handling the "finally" in
               case it raises an exception */
            emit_op(s, OP_await);
        }
    }

    top = s->cur_func->top_break;
    while (top != NULL) {
        if (top->has_iterator || top->label_finally != -1 ||
            top->has_using) {
            if (!hasval) {
                emit_op(s, OP_undefined);
                hasval = TRUE;
            }
            /* Remove the stack elements up to and including the catch
               offset. When 'yield' is used in an expression we have
               no easy way to count them, so we use this specific
               instruction instead. */
            emit_op(s, OP_nip_catch);
            /* stack: iter_obj next ret_val */
            if (top->has_iterator) {
                emit_iterator_close(s, top->is_async_iterator, TRUE);
            } else if (top->has_using) {
                /* Dispose using variables. The return value is on TOS.
                   stack: ret_val */
                emit_op(s, OP_using_dispose_init);  /* initial error_state */
                js_emit_dispose_scope(s, top->scope_level, top->is_await_using);
                emit_op(s, OP_using_dispose_end);
                /* stack: ret_val */
            } else {
                /* execute the "finally" block */
                emit_goto(s, OP_gosub, top->label_finally);
            }
        }
        top = top->prev;
    }
    if (s->cur_func->is_derived_class_constructor) {
        int label_return;

        /* 'this' can be uninitialized, so it may be accessed only if
           the derived class constructor does not return an object */
        if (hasval) {
            emit_op(s, OP_check_ctor_return);
            label_return = emit_goto(s, OP_if_false, -1);
            emit_op(s, OP_drop);
        } else {
            label_return = -1;
        }

        /* The error should be raised in the caller context, so we use
           a specific opcode */
        emit_op(s, OP_scope_get_var_checkthis);
        emit_atom(s, JS_ATOM_this);
        emit_u16(s, 0);

        emit_label(s, label_return);
        emit_op(s, OP_return);
    } else if (s->cur_func->func_kind != JS_FUNC_NORMAL) {
        emit_op(s, OP_return_async);
    } else {
        emit_op(s, hasval ? OP_return : OP_return_undef);
    }
}

#define DECL_MASK_FUNC  (1 << 0) /* allow normal function declaration */
/* ored with DECL_MASK_FUNC if function declarations are allowed with a label */
#define DECL_MASK_FUNC_WITH_LABEL (1 << 1)
#define DECL_MASK_USING (1 << 2) /* using or await using declarations */
#define DECL_MASK_OTHER (1 << 3) /* all other declarations */
#define DECL_MASK_ALL   (DECL_MASK_FUNC | DECL_MASK_FUNC_WITH_LABEL | DECL_MASK_USING | DECL_MASK_OTHER)

static __exception int js_parse_statement_or_decl(JSParseState *s,
                                                  int decl_mask);

static __exception int js_parse_statement(JSParseState *s)
{
    return js_parse_statement_or_decl(s, 0);
}

static __exception int js_parse_export(JSParseState *s);
static __exception int js_parse_block(JSParseState *s)
{
    if (js_parse_expect(s, '{'))
        return -1;
    if (s->token.val != '}') {
        BlockEnv using_be;
        if (push_scope(s) < 0)
            return -1;
        /* new BlockEnv for potential 'using' declarations */
        push_break_entry(s->cur_func, &using_be,
                         JS_ATOM_NULL, -1, -1, 0);
        for(;;) {
            if (js_parse_statement_or_decl(s, DECL_MASK_ALL))
                return -1;
            if (s->token.val == '}')
                break;
        }
        pop_break_entry(s);
        pop_scope(s);
    }
    if (next_token(s))
        return -1;
    return 0;
}

/* compute the name of the hidden variable which stores the 'using' method */
static JSAtom js_get_using_method_name(JSContext *ctx, JSAtom name)
{
    JSValue v = ctx->AtomToString(name);
    JSAtom ret;
    v = JS_ConcatString(ctx, ctx->NewString(CSTR("<dispose>")), v);
    if (JS_IsException(v))
        return JS_ATOM_NULL;
    ret = ctx->ValueToAtom(v);
    ctx->FreeValue(v);
    return ret;
}

static __exception int js_add_using_method_var(JSParseState *s, JSAtom name)
{
    JSContext *ctx = s->ctx;
    JSFunctionDef *fd = s->cur_func;
    JSAtom using_method_name;
    int using_method_idx;
    
    /* Allocate a paired hidden local for the cached dispose
       method. Must be allocated immediately after the value
       var so OP_using_dispose can locate it at value_idx + 1.
    */
    /* XXX: could relax the constraint by using the
       func_pool_idx field or by looking up the variable name */
    using_method_name = js_get_using_method_name(ctx, name);
    if (using_method_name == JS_ATOM_NULL)
        return -1;
    using_method_idx = add_scope_var(ctx, fd, using_method_name,
                                     JSVarKindEnum::JS_VAR_USING_METHOD);
    ctx->FreeAtom(using_method_name);
    if (using_method_idx < 0)
        return -1;
    fd->vars[using_method_idx].is_lexical = 1;
    fd->vars[using_method_idx].is_const = 1;
    return using_method_idx;
}

static void js_add_using_catch(JSParseState *s, BOOL is_await_using)
{
    JSFunctionDef *fd = s->cur_func;
    BlockEnv *be = fd->top_break;
    assert(be != NULL); /* must be in a blockenv */
    if (!be->has_using) {
        be->using_label_catch = new_label(s);
        be->using_label_end = new_label(s);
        emit_goto(s, OP_catch, be->using_label_catch);
        be->has_using = TRUE;
        be->drop_count++;
    }
    if (is_await_using)
        be->is_await_using = TRUE;
}

/* allowed parse_flags: PF_IN_ACCEPTED */
static __exception int js_parse_var(JSParseState *s, int parse_flags, int tok,
                                    BOOL export_flag, BOOL is_await_using)
{
    JSContext *ctx = s->ctx;
    JSFunctionDef *fd = s->cur_func;
    JSAtom name = JS_ATOM_NULL;
    int using_method_idx = -1; /* avoid warning */
    
    for (;;) {
        if (s->token.val == TOK_IDENT) {
            if (s->token.u.ident.is_reserved) {
                return js_parse_error_reserved_identifier(s);
            }
            name = ctx->DupAtom(s->token.u.ident.atom);
            if (name == JS_ATOM_let && (tok == TOK_LET || tok == TOK_CONST || tok == TOK_USING)) {
                js_parse_error(s, "'let' is not a valid lexical identifier");
                goto var_error;
            }
            if (next_token(s))
                goto var_error;
            if (js_define_var(s, name, tok))
                goto var_error;
            if (tok == TOK_USING) {
                using_method_idx = js_add_using_method_var(s, name);
                if (using_method_idx < 0)
                    goto var_error;
            }
            if (export_flag) {
                if (!add_export_entry(s, s->cur_func->module, name, name,
                                      JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL))
                    goto var_error;
            }

            if (s->token.val == ':') {
                /* type annotation ("use types" mode) */
                if (js_parse_var_type(s, tok, name))
                    goto var_error;
            }

            if (s->token.val == '=') {
                const uint8_t *source_ptr = s->token.ptr;
                if (next_token(s))
                    goto var_error;
                if (need_var_reference(s, tok)) {
                    /* Must make a reference for proper `with` semantics */
                    int opcode, scope, label;
                    JSAtom name1;

                    emit_op(s, OP_scope_get_var);
                    emit_atom(s, name);
                    emit_u16(s, fd->scope_level);
                    if (get_lvalue(s, &opcode, &scope, &name1, &label, NULL, FALSE, '=') < 0)
                        goto var_error;
                    if (js_parse_assign_expr2(s, parse_flags)) {
                        ctx->FreeAtom(name1);
                        goto var_error;
                    }
                    set_object_name(s, name);
                    emit_source_pos(s, source_ptr);
                    put_lvalue(s, opcode, scope, name1, label,
                               PutLValueEnum::PUT_LVALUE_NOKEEP, FALSE);
                } else {
                    if (tok == TOK_USING) {
                        js_add_using_catch(s, is_await_using);
                    }
                    if (js_parse_assign_expr2(s, parse_flags))
                        goto var_error;
                    set_object_name(s, name);

                    if (tok == TOK_USING) {
                        emit_op(s, OP_using_check);
                        emit_u8(s, is_await_using);
                        emit_op(s, OP_put_loc);
                        emit_u16(s, using_method_idx);
                    }

                    emit_source_pos(s, source_ptr);
                    emit_op(s, (tok == TOK_CONST || tok == TOK_LET || tok == TOK_USING) ?
                        OP_scope_put_var_init : OP_scope_put_var);
                    emit_atom(s, name);
                    emit_u16(s, fd->scope_level);
                }
            } else {
                if (tok == TOK_CONST || tok == TOK_USING) {
                    js_parse_error(s, "missing initializer for const variable");
                    goto var_error;
                }
                if (tok == TOK_LET) {
                    /* initialize lexical variable upon entering its scope */
                    emit_op(s, OP_undefined);
                    emit_op(s, OP_scope_put_var_init);
                    emit_atom(s, name);
                    emit_u16(s, fd->scope_level);
                }
            }
            ctx->FreeAtom(name);
        } else {
            int skip_bits;
            if ((s->token.val == '[' || s->token.val == '{')
            &&  js_parse_skip_parens_token(s, &skip_bits, FALSE) == '=') {
                /* using declarations do not allow binding patterns */
                if (tok == TOK_USING) {
                    return js_parse_error(s, "binding patterns are not allowed in using declarations");
                }
                emit_op(s, OP_undefined);
                if (js_parse_destructuring_element(s, tok, 0, TRUE, skip_bits & SKIP_HAS_ELLIPSIS, TRUE, export_flag) < 0)
                    return -1;
            } else {
                return js_parse_error(s, "variable name expected");
            }
        }
        if (s->token.val != ',')
            break;
        if (next_token(s))
            return -1;
    }
    return 0;

 var_error:
    ctx->FreeAtom(name);
    return -1;
}

/* test if the current token is a label. Use simplistic look-ahead scanner */
static BOOL is_label(JSParseState *s)
{
    return (s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved &&
            peek_token(s, FALSE) == ':');
}

/* test if the current token is a let keyword. Use simplistic look-ahead scanner */
static int is_let(JSParseState *s, int decl_mask)
{
    int res = FALSE;
    const uint8_t *last_token_ptr;
    
    if (token_is_pseudo_keyword(s, JS_ATOM_let)) {
        JSParsePos pos;
        js_parse_get_pos(s, &pos);
        for (;;) {
            last_token_ptr = s->token.ptr;
            if (next_token(s)) {
                res = -1;
                break;
            }
            if (s->token.val == '[') {
                /* let [ is a syntax restriction:
                   it never introduces an ExpressionStatement */
                res = TRUE;
                break;
            }
            if (s->token.val == '{' ||
                (s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved) ||
                s->token.val == TOK_LET ||
                s->token.val == TOK_YIELD ||
                s->token.val == TOK_AWAIT) {
                /* Check for possible ASI if not scanning for Declaration */
                /* XXX: should also check that `{` introduces a BindingPattern,
                   but Firefox does not and rejects eval("let=1;let\n{if(1)2;}") */
                if (!has_lf_in_range(last_token_ptr, s->token.ptr) ||
                    (decl_mask & DECL_MASK_OTHER)) {
                    res = TRUE;
                    break;
                }
                break;
            }
            break;
        }
        if (js_parse_seek_token(s, &pos)) {
            res = -1;
        }
    }
    return res;
}

/* check the presence of 'using <binding>' */
static BOOL is_using(JSParseState *s)
{
    if (token_is_pseudo_keyword(s, JS_ATOM_using)) {
        int tok1 = peek_token(s, TRUE);
        if (tok1 == TOK_IDENT || tok1 == TOK_OF)
            return TRUE;
    }
    return FALSE;
}

/* Return -1, 0, or 1. The next token is 'using' */
static int check_await_using(JSParseState *s)
{
    JSParsePos pos;
    if (!(s->cur_func->func_kind & JS_FUNC_ASYNC))
        return 0;
    js_parse_get_pos(s, &pos);
    if (next_token(s)) /* skip 'await' */
        return -1;
    if (is_using(s)) {
        return 1;
    } else {
        /* Not 'await using': restore to parse as expression */
        if (js_parse_seek_token(s, &pos))
            return -1;
        return 0;
    }
}

/* XXX: handle IteratorClose when exiting the loop before the
   enumeration is done */
static __exception int js_parse_for_in_of(JSParseState *s, int label_name,
                                          BOOL is_async)
{
    JSContext *ctx = s->ctx;
    JSFunctionDef *fd = s->cur_func;
    JSAtom var_name;
    BOOL has_initializer, is_for_of, has_destructuring;
    int tok, tok1, opcode, scope, block_scope_level;
    int label_next, label_expr, label_cont, label_body, label_break;
    int pos_next, pos_expr;
    BlockEnv break_entry;
    BOOL is_await_using = FALSE;
    
    has_initializer = FALSE;
    has_destructuring = FALSE;
    is_for_of = FALSE;
    block_scope_level = fd->scope_level;
    label_cont = new_label(s);
    label_body = new_label(s);
    label_break = new_label(s);
    label_next = new_label(s);

    /* create scope for the lexical variables declared in the enumeration
       expressions. XXX: Not completely correct because of weird capturing
       semantics in `for (i of o) a.push(function(){return i})` */
    if (push_scope(s) < 0)
        return -1;

    /* local for_in scope starts here so individual elements
       can be closed in statement. */
    push_break_entry(s->cur_func, &break_entry,
                     label_name, label_break, label_cont, 1);
    break_entry.scope_level = block_scope_level;

    label_expr = emit_goto(s, OP_goto, -1);

    pos_next = s->cur_func->byte_code.size;
    emit_label(s, label_next);

    tok = s->token.val;
    switch (is_let(s, DECL_MASK_OTHER)) {
    case TRUE:
        tok = TOK_LET;
        break;
    case FALSE:
        break;
    default:
        return -1;
    }

    if (tok == TOK_AWAIT && (s->cur_func->func_kind & JS_FUNC_ASYNC)) {
        if (next_token(s))
            return -1;
        if (is_using(s)) {
            tok = TOK_USING;
            is_await_using = TRUE;
            s->cur_func->has_await = TRUE;
        } else {
            return js_parse_error(s, "'using' expected");
        }
    } else if (tok == TOK_IDENT && token_is_pseudo_keyword(s, JS_ATOM_using)) {
        int tok1 = peek_token(s, TRUE);
        if (tok1 != '\n' && tok1 != TOK_OF) {
            tok = TOK_USING;
        }
    }
    
    if (tok == TOK_VAR || tok == TOK_LET || tok == TOK_CONST || tok == TOK_USING) {
        if (next_token(s))
            return -1;

        if (!(s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved)) {
            if (s->token.val == '[' || s->token.val == '{') {
                if (js_parse_destructuring_element(s, tok, 0, TRUE, -1, FALSE, FALSE) < 0)
                    return -1;
                has_destructuring = TRUE;
            } else {
                return js_parse_error(s, "variable name expected");
            }
            var_name = JS_ATOM_NULL;
        } else {
            var_name = ctx->DupAtom(s->token.u.ident.atom);
            if (var_name == JS_ATOM_let &&
                (tok == TOK_LET || tok == TOK_CONST || tok == TOK_USING)) {
                s->ctx->FreeAtom(var_name);
                return js_parse_error(s, "'let' is not a valid lexical identifier");
            }
            if (next_token(s)) {
                s->ctx->FreeAtom(var_name);
                return -1;
            }
            if (js_define_var(s, var_name, tok)) {
                s->ctx->FreeAtom(var_name);
                return -1;
            }
            if (tok == TOK_USING) {
                int using_method_idx = js_add_using_method_var(s, var_name);
                if (using_method_idx < 0) {
                    s->ctx->FreeAtom(var_name);
                    return -1;
                }
                emit_op(s, OP_using_check);
                emit_u8(s, is_await_using);
                emit_op(s, OP_put_loc);
                emit_u16(s, using_method_idx);
            }
            emit_op(s, (tok == TOK_CONST || tok == TOK_LET || tok == TOK_USING) ?
                    OP_scope_put_var_init : OP_scope_put_var);
            emit_atom(s, var_name);
            emit_u16(s, fd->scope_level);
        }
    } else if (!is_async && token_is_pseudo_keyword(s, JS_ATOM_async) &&
               peek_token(s, FALSE) == TOK_OF) {
        return js_parse_error(s, "'for of' expression cannot start with 'async'");
    } else {
        int skip_bits;
        if ((s->token.val == '[' || s->token.val == '{')
        &&  ((tok1 = js_parse_skip_parens_token(s, &skip_bits, FALSE)) == TOK_IN || tok1 == TOK_OF)) {
            if (js_parse_destructuring_element(s, 0, 0, TRUE, skip_bits & SKIP_HAS_ELLIPSIS, TRUE, FALSE) < 0)
                return -1;
        } else {
            int lvalue_label;
            if (js_parse_left_hand_side_expr(s))
                return -1;
            if (get_lvalue(s, &opcode, &scope, &var_name, &lvalue_label,
                           NULL, FALSE, TOK_FOR))
                return -1;
            put_lvalue(s, opcode, scope, var_name, lvalue_label,
                       PutLValueEnum::PUT_LVALUE_NOKEEP_BOTTOM, FALSE);
        }
        var_name = JS_ATOM_NULL;
    }
    emit_goto(s, OP_goto, label_body);

    pos_expr = s->cur_func->byte_code.size;
    emit_label(s, label_expr);
    if (s->token.val == '=') {
        const uint8_t *source_ptr = s->token.ptr;
        /* XXX: potential scoping issue if inside `with` statement */
        has_initializer = TRUE;
        /* parse and evaluate initializer prior to evaluating the
           object (only used with "for in" with a non lexical variable
           in non strict mode */
        if (next_token(s) || js_parse_assign_expr2(s, 0)) {
            ctx->FreeAtom(var_name);
            return -1;
        }
        set_object_name(s, var_name);
        emit_source_pos(s, source_ptr);
        if (var_name != JS_ATOM_NULL) {
            emit_op(s, OP_scope_put_var);
            emit_atom(s, var_name);
            emit_u16(s, fd->scope_level);
        }
    }
    ctx->FreeAtom(var_name);

    if (token_is_pseudo_keyword(s, JS_ATOM_of)) {
        is_for_of = TRUE;
        if (has_initializer)
            goto initializer_error;
    } else if (s->token.val == TOK_IN) {
        if (is_async)
            return js_parse_error(s, "'for await' loop should be used with 'of'");
        if (tok == TOK_USING)
            return js_parse_error(s, "using declaration not allowed in for-in");
        if (has_initializer &&
            (tok != TOK_VAR || (fd->js_mode & JS_MODE_STRICT) ||
             has_destructuring)) {
        initializer_error:
            return js_parse_error(s, "a declaration in the head of a for-%s loop can't have an initializer",
                                  is_for_of ? "of" : "in");
        }
    } else {
        return js_parse_error(s, "expected 'of' or 'in' in for control expression");
    }
    if (next_token(s))
        return -1;
    if (is_for_of) {
        if (js_parse_assign_expr(s))
            return -1;
    } else {
        if (js_parse_expr(s))
            return -1;
    }
    /* close the scope after having evaluated the expression so that
       the TDZ values are in the closures */
    close_scopes(s, s->cur_func->scope_level, block_scope_level);
    if (is_for_of) {
        /* set has_iterator after the iterable expression is parsed so
           that a yield in the expression does not try to close a
           not-yet-created iterator */
        break_entry.has_iterator = TRUE;
        break_entry.is_async_iterator = is_async;
        break_entry.drop_count += 2;
        if (is_async)
            emit_op(s, OP_for_await_of_start);
        else
            emit_op(s, OP_for_of_start);
        /* on stack: enum_rec */
    } else {
        emit_op(s, OP_for_in_start);
        /* on stack: enum_obj */
    }
    emit_goto(s, OP_goto, label_cont);

    if (js_parse_expect(s, ')'))
        return -1;

    if (OPTIMIZE) {
        /* move the `next` code here */
        DynBuf *bc = &s->cur_func->byte_code;
        int chunk_size = pos_expr - pos_next;
        int offset = bc->size - pos_next;
        int i;
        if (dbuf_claim(bc, chunk_size))
            return -1;
        dbuf_put(bc, bc->buf + pos_next, chunk_size);
        memset(bc->buf + pos_next, OP_nop, chunk_size);
        /* `next` part ends with a goto */
        s->cur_func->last_opcode_pos = bc->size - 5;
        /* relocate labels */
        for (i = label_cont; i < s->cur_func->label_count; i++) {
            LabelSlot *ls = &s->cur_func->label_slots[i];
            if (ls->pos >= pos_next && ls->pos < pos_expr)
                ls->pos += offset;
        }
    }

    emit_label(s, label_body);

    {
        BlockEnv using_be;

        if (tok == TOK_USING) {
            push_break_entry(fd, &using_be, JS_ATOM_NULL, -1, -1, 0);
            js_add_using_catch(s, is_await_using);
        }

        if (js_parse_statement(s))
            return -1;

        if (tok == TOK_USING) {
            pop_break_entry(s);
        }
    }
    
    close_scopes(s, s->cur_func->scope_level, block_scope_level);

    emit_label(s, label_cont);
    if (is_for_of) {
        if (is_async) {
            /* stack: iter_obj next catch_offset */
            /* call the next method */
            emit_op(s, OP_for_await_of_next); 
            /* get the result of the promise */
            emit_op(s, OP_await);
            /* unwrap the value and done values */
            emit_op(s, OP_iterator_get_value_done);
        } else {
            emit_op(s, OP_for_of_next);
            emit_u8(s, 0);
        }
    } else {
        emit_op(s, OP_for_in_next);
    }
    /* on stack: enum_rec / enum_obj value bool */
    emit_goto(s, OP_if_false, label_next);
    /* drop the undefined value from for_xx_next */
    emit_op(s, OP_drop);

    emit_label(s, label_break);
    if (is_for_of) {
        /* close and drop enum_rec */
        emit_iterator_close(s, is_async, FALSE);
    } else {
        emit_op(s, OP_drop);
    }
    pop_break_entry(s);
    pop_scope(s);
    return 0;
}

static void set_eval_ret_undefined(JSParseState *s)
{
    if (s->cur_func->eval_ret_idx >= 0) {
        emit_op(s, OP_undefined);
        emit_op(s, OP_put_loc);
        emit_u16(s, s->cur_func->eval_ret_idx);
    }
}

/* after the declaration of exported names inside a namespace body: copy the
   variables created since 'first' onto the namespace object (argument 0) */
static __exception int js_namespace_export_sync(JSParseState *s, int first)
{
    JSFunctionDef *fd = s->cur_func;
    int i;
    for (i = first; i < fd->var_count; i++) {
        JSAtom a = fd->vars[i].var_name;
        int j;
        BOOL dup = FALSE;
        if (a == JS_ATOM_NULL || a == JS_ATOM__default_ || a == JS_ATOM_this ||
            a == JS_ATOM_new_target || a == JS_ATOM_arguments)
            continue;
        {
            char buf[8];
            const char *nm = JS_AtomGetStr(s->ctx, buf, sizeof(buf), a);
            /* hidden compiler variables: <class_fields_init>, <brand>, #private, *default* */
            if (nm[0] == '<' || nm[0] == '#' || nm[0] == '*')
                continue;
        }
        for (j = first; j < i; j++)
            if (fd->vars[j].var_name == a)
                dup = TRUE;
        if (dup)
            continue;
        fd->vars[i].is_ns_export = 1;
        emit_op(s, OP_get_arg);
        emit_u16(s, 0);
        emit_op(s, OP_scope_get_var);
        emit_atom(s, a);
        emit_u16(s, fd->scope_level);
        emit_op(s, OP_define_field);
        emit_atom(s, a);
        emit_op(s, OP_drop);
    }
    return 0;
}

/* 'namespace N { ... }' ("use types" mode): lowered to a var N and a call of an
   arrow function taking N || (N = {}). The current token is the name N. Dotted
   names are handled by the function parser. Exported declarations of the body
   are copied onto the namespace object. */
static __exception int js_parse_namespace_decl(JSParseState *s, BOOL export_flag)
{
    JSContext *ctx = s->ctx;
    JSFunctionDef *fd = s->cur_func;
    JSAtom name;
    int label_have;

    if (s->token.val != TOK_IDENT || s->token.u.ident.is_reserved)
        return js_parse_error(s, "namespace name expected");
    name = ctx->DupAtom(s->token.u.ident.atom);
    if (js_define_var(s, name, TOK_VAR)) {
        ctx->FreeAtom(name);
        return -1;
    }
    s->ns_pending = TRUE;
    if (js_parse_function_decl2(s, JSParseFunctionEnum::JS_PARSE_FUNC_ARROW, JS_FUNC_NORMAL,
                                JS_ATOM_NULL, s->token.ptr,
                                JSParseExportEnum::JS_PARSE_EXPORT_NONE, NULL)) {
        s->ns_pending = FALSE;
        ctx->FreeAtom(name);
        return -1;
    }
    label_have = new_label(s);
    emit_op(s, OP_scope_get_var);
    emit_atom(s, name);
    emit_u16(s, fd->scope_level);
    emit_op(s, OP_dup);
    emit_goto(s, OP_if_true, label_have);
    emit_op(s, OP_drop);
    emit_op(s, OP_object);
    emit_op(s, OP_dup);
    emit_op(s, OP_scope_put_var);
    emit_atom(s, name);
    emit_u16(s, fd->scope_level);
    emit_label(s, label_have);
    emit_op(s, OP_call);
    emit_u16(s, 1);
    emit_op(s, OP_drop);
    if (export_flag) {
        emit_op(s, OP_get_arg);
        emit_u16(s, 0);
        emit_op(s, OP_scope_get_var);
        emit_atom(s, name);
        emit_u16(s, fd->scope_level);
        emit_op(s, OP_define_field);
        emit_atom(s, name);
        emit_op(s, OP_drop);
    }
    ctx->FreeAtom(name);
    return 0;
}

/* 'enum Name { A, B = 5, C }' ("use types" mode): lowered to a const holding
   an object with one property per member. Members without initializer count
   up from the previous integer literal. Numeric members also get the TypeScript
   reverse mapping (E[E["A"] = 0] = "A"): always for a literal or implicit
   value, decided at run time with typeof for a computed value, never for a
   string literal. The current token is 'enum'. */
static __exception int js_parse_enum_decl(JSParseState *s, BOOL export_flag)
{
    JSContext *ctx = s->ctx;
    JSFunctionDef *fd = s->cur_func;
    JSAtom name = JS_ATOM_NULL, member;
    BOOL known = TRUE;
    int rev;
    int32_t next_val = 0;

    if (next_token(s))
        return -1;
    if (s->token.val != TOK_IDENT || s->token.u.ident.is_reserved)
        return js_parse_error(s, "enum name expected");
    name = ctx->DupAtom(s->token.u.ident.atom);
    /* a 'var' like in TypeScript: a later declaration of the same name adds members to the
       same object */
    if (next_token(s) || js_define_var(s, name, TOK_VAR))
        goto fail;
    if (export_flag &&
        !add_export_entry(s, fd->module, name, name, JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL))
        goto fail;
    if (js_parse_expect(s, '{'))
        goto fail;
    {
        int label_have = new_label(s);
        emit_op(s, OP_scope_get_var);
        emit_atom(s, name);
        emit_u16(s, fd->scope_level);
        emit_op(s, OP_dup);
        emit_goto(s, OP_if_true, label_have);
        emit_op(s, OP_drop);
        emit_op(s, OP_object);
        emit_op(s, OP_dup);
        emit_op(s, OP_scope_put_var);
        emit_atom(s, name);
        emit_u16(s, fd->scope_level);
        emit_label(s, label_have);
    }
    while (s->token.val != '}') {
        if (s->token.val == TOK_IDENT) {
            member = ctx->DupAtom(s->token.u.ident.atom);
        } else if (s->token.val == TOK_STRING) {
            member = ctx->ValueToAtom(s->token.u.str.str);
            if (member == JS_ATOM_NULL)
                goto fail;
        } else {
            js_parse_error(s, "enum member name expected");
            goto fail;
        }
        if (next_token(s)) {
            ctx->FreeAtom(member);
            goto fail;
        }
        rev = 1;
        if (s->token.val == '=') {
            if (next_token(s)) {
                ctx->FreeAtom(member);
                goto fail;
            }
            known = FALSE;
            rev = 2;
            if (s->token.val == TOK_STRING) {
                int t2 = peek_token(s, FALSE);
                if (t2 == ',' || t2 == '}')
                    rev = 0;
            }
            if (s->token.val == TOK_NUMBER && s->token.u.num.val.tag() == JS_TAG_INT) {
                int t = peek_token(s, FALSE);
                if (t == ',' || t == '}') {
                    known = TRUE;
                    rev = 1;
                    next_val = s->token.u.num.val.as_int();
                }
            }
            if (js_parse_assign_expr(s)) {
                ctx->FreeAtom(member);
                goto fail;
            }
        } else {
            if (!known) {
                ctx->FreeAtom(member);
                js_parse_error(s, "an enum member after a computed value needs an initializer");
                goto fail;
            }
            emit_op(s, OP_push_i32);
            emit_u32(s, next_val);
        }
        if (known) {
            if (next_val == INT32_MAX)
                known = FALSE;
            else
                next_val++;
        }
        if (rev == 1) {
            /* obj val -> obj val ; obj[val] = "member" */
            emit_op(s, OP_push_atom_value);
            emit_atom(s, member);
            emit_op(s, OP_define_array_el);
        } else if (rev == 2) {
            int label_skip = new_label(s);
            emit_op(s, OP_dup);
            emit_op(s, OP_typeof);
            emit_op(s, OP_push_atom_value);
            emit_atom(s, JS_ATOM_number);
            emit_op(s, OP_strict_eq);
            emit_goto(s, OP_if_false, label_skip);
            emit_op(s, OP_push_atom_value);
            emit_atom(s, member);
            emit_op(s, OP_define_array_el);
            emit_label(s, label_skip);
        }
        emit_op(s, OP_define_field);
        emit_atom(s, member);
        ctx->FreeAtom(member);
        if (s->token.val != ',')
            break;
        if (next_token(s))
            goto fail;
    }
    if (js_parse_expect(s, '}'))
        goto fail;
    emit_op(s, OP_drop);
    ctx->FreeAtom(name);
    return 0;
 fail:
    ctx->FreeAtom(name);
    return -1;
}

static __exception int js_parse_statement_or_decl(JSParseState *s,
                                                  int decl_mask)
{
    JSContext *ctx = s->ctx;
    JSAtom label_name;
    int tok;

    /* specific label handling */
    /* XXX: support multiple labels on loop statements */
    label_name = JS_ATOM_NULL;
    if (is_label(s)) {
        BlockEnv *be;

        label_name = ctx->DupAtom(s->token.u.ident.atom);

        for (be = s->cur_func->top_break; be; be = be->prev) {
            if (be->label_name == label_name) {
                js_parse_error(s, "duplicate label name");
                goto fail;
            }
        }

        if (next_token(s))
            goto fail;
        if (js_parse_expect(s, ':'))
            goto fail;
        if (s->token.val != TOK_FOR
        &&  s->token.val != TOK_DO
        &&  s->token.val != TOK_WHILE) {
            /* labelled regular statement */
            int label_break, mask;
            BlockEnv break_entry;

            label_break = new_label(s);
            push_break_entry(s->cur_func, &break_entry,
                             label_name, label_break, -1, 0);
            break_entry.is_regular_stmt = TRUE;
            if (!(s->cur_func->js_mode & JS_MODE_STRICT) &&
                (decl_mask & DECL_MASK_FUNC_WITH_LABEL)) {
                mask = DECL_MASK_FUNC | DECL_MASK_FUNC_WITH_LABEL;
            } else {
                mask = 0;
            }
            if (js_parse_statement_or_decl(s, mask))
                goto fail;
            emit_label(s, label_break);
            pop_break_entry(s);
            goto done;
        }
    }

    switch(tok = s->token.val) {
    case '{':
        if (js_parse_block(s))
            goto fail;
        break;
    case TOK_RETURN:
        {
            const uint8_t *op_token_ptr;
            if (s->cur_func->is_eval) {
                js_parse_error(s, "return not in a function");
                goto fail;
            }
            if (s->cur_func->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT) {
                js_parse_error(s, "return in a static initializer block");
                goto fail;
            }
            op_token_ptr = s->token.ptr;
            if (next_token(s))
                goto fail;
            if (s->token.val != ';' && s->token.val != '}' && !s->got_lf) {
                if (js_parse_expr(s))
                    goto fail;
                emit_source_pos(s, op_token_ptr);
                emit_return(s, TRUE);
            } else {
                emit_source_pos(s, op_token_ptr);
                emit_return(s, FALSE);
            }
            if (js_parse_expect_semi(s))
                goto fail;
        }
        break;
    case TOK_THROW:
        {
            const uint8_t *op_token_ptr;
            op_token_ptr = s->token.ptr;
            if (next_token(s))
                goto fail;
            if (s->got_lf) {
                js_parse_error(s, "line terminator not allowed after throw");
                goto fail;
            }
            if (js_parse_expr(s))
                goto fail;
            emit_source_pos(s, op_token_ptr);
            emit_op(s, OP_throw);
            if (js_parse_expect_semi(s))
                goto fail;
        }
        break;
    case TOK_AWAIT:
        /* Check for 'await using' declaration */
        {
            int ret = check_await_using(s);
            if (ret < 0)
                goto fail;
            if (ret) {
                if (!(decl_mask & DECL_MASK_USING)) {
                    js_parse_error(s, "using declaration is not allowed in this context");
                    goto fail;
                }
                s->cur_func->has_await = TRUE;
                if (next_token(s)) /* skip 'using' */
                    goto fail;
                if (js_parse_var(s, PF_IN_ACCEPTED, TOK_USING, /*export_flag*/FALSE, TRUE))
                    goto fail;
                if (js_parse_expect_semi(s))
                    goto fail;
                break;
            }
        }
        goto hasexpr;
    case TOK_LET:
    case TOK_CONST:
        if (tok == TOK_CONST && (s->cur_func->js_mode & JS_MODE_TYPES) &&
            peek_token(s, FALSE) == TOK_ENUM) {
            /* 'const enum' is treated as a plain enum */
            if (!(decl_mask & DECL_MASK_OTHER)) {
                js_parse_error(s, "lexical declarations can't appear in single-statement context");
                goto fail;
            }
            if (next_token(s) || js_parse_enum_decl(s, FALSE))
                goto fail;
            break;
        }
    haslet:
        if (!(decl_mask & DECL_MASK_OTHER)) {
            js_parse_error(s, "lexical declarations can't appear in single-statement context");
            goto fail;
        }
        /* fall thru */
    case TOK_VAR:
        if (next_token(s))
            goto fail;
        if (js_parse_var(s, TRUE, tok, FALSE, FALSE))
            goto fail;
        if (js_parse_expect_semi(s))
            goto fail;
        break;
    case TOK_IF:
        {
            int label1, label2, mask;
            if (next_token(s))
                goto fail;
            /* create a new scope for `let f;if(1) function f(){}` */
            if (push_scope(s) < 0)
                goto fail;
            set_eval_ret_undefined(s);
            if (js_parse_expr_paren(s))
                goto fail;
            label1 = emit_goto(s, OP_if_false, -1);
            if (s->cur_func->js_mode & JS_MODE_STRICT)
                mask = 0;
            else
                mask = DECL_MASK_FUNC; /* Annex B.3.4 */

            if (js_parse_statement_or_decl(s, mask))
                goto fail;

            if (s->token.val == TOK_ELSE) {
                label2 = emit_goto(s, OP_goto, -1);
                if (next_token(s))
                    goto fail;

                emit_label(s, label1);
                if (js_parse_statement_or_decl(s, mask))
                    goto fail;

                label1 = label2;
            }
            emit_label(s, label1);
            pop_scope(s);
        }
        break;
    case TOK_WHILE:
        {
            int label_cont, label_break;
            BlockEnv break_entry;

            label_cont = new_label(s);
            label_break = new_label(s);

            push_break_entry(s->cur_func, &break_entry,
                             label_name, label_break, label_cont, 0);

            if (next_token(s))
                goto fail;

            set_eval_ret_undefined(s);

            emit_label(s, label_cont);
            if (js_parse_expr_paren(s))
                goto fail;
            emit_goto(s, OP_if_false, label_break);

            if (js_parse_statement(s))
                goto fail;
            emit_goto(s, OP_goto, label_cont);

            emit_label(s, label_break);

            pop_break_entry(s);
        }
        break;
    case TOK_DO:
        {
            int label_cont, label_break, label1;
            BlockEnv break_entry;

            label_cont = new_label(s);
            label_break = new_label(s);
            label1 = new_label(s);

            push_break_entry(s->cur_func, &break_entry,
                             label_name, label_break, label_cont, 0);

            if (next_token(s))
                goto fail;

            emit_label(s, label1);

            set_eval_ret_undefined(s);

            if (js_parse_statement(s))
                goto fail;

            emit_label(s, label_cont);
            if (js_parse_expect(s, TOK_WHILE))
                goto fail;
            if (js_parse_expr_paren(s))
                goto fail;
            /* Insert semicolon if missing */
            if (s->token.val == ';') {
                if (next_token(s))
                    goto fail;
            }
            emit_goto(s, OP_if_true, label1);

            emit_label(s, label_break);

            pop_break_entry(s);
        }
        break;
    case TOK_FOR:
        {
            int label_cont, label_break, label_body, label_test;
            int pos_cont, pos_body, block_scope_level, is_await_using = FALSE;
            BlockEnv break_entry;
            int tok, bits;
            BOOL is_async;

            if (next_token(s))
                goto fail;

            set_eval_ret_undefined(s);
            bits = 0;
            is_async = FALSE;
            if (s->token.val == '(') {
                js_parse_skip_parens_token(s, &bits, FALSE);
            } else if (s->token.val == TOK_AWAIT) {
                if (!(s->cur_func->func_kind & JS_FUNC_ASYNC)) {
                    js_parse_error(s, "for await is only valid in asynchronous functions");
                    goto fail;
                }
                is_async = TRUE;
                if (next_token(s))
                    goto fail;
                s->cur_func->has_await = TRUE;
            }
            if (js_parse_expect(s, '('))
                goto fail;

            if (!(bits & SKIP_HAS_SEMI)) {
                /* parse for/in or for/of */
                if (js_parse_for_in_of(s, label_name, is_async))
                    goto fail;
                break;
            }
            block_scope_level = s->cur_func->scope_level;

            /* create scope for the lexical variables declared in the initial,
               test and increment expressions */
            if (push_scope(s) < 0)
                goto fail;

            label_cont = new_label(s);
            label_break = new_label(s);
            push_break_entry(s->cur_func, &break_entry,
                             label_name, label_break, label_cont, 0);

            /* initial expression */
            tok = s->token.val;
            if (tok != ';') {
                switch (is_let(s, DECL_MASK_OTHER)) {
                case TRUE:
                    tok = TOK_LET;
                    break;
                case FALSE:
                    break;
                default:
                    goto fail;
                }
                if (tok == TOK_AWAIT) {
                    int ret = check_await_using(s);
                    if (ret < 0)
                        goto fail;
                    if (ret) {
                        tok = TOK_USING;
                        is_await_using = TRUE;
                        s->cur_func->has_await = TRUE;
                    }
                } else if (tok == TOK_IDENT && is_using(s)) {
                    tok = TOK_USING;
                }
                
                if (tok == TOK_VAR || tok == TOK_LET || tok == TOK_CONST || tok == TOK_USING) {
                    if (next_token(s))
                        goto fail;
                    if (js_parse_var(s, FALSE, tok, FALSE, is_await_using))
                        goto fail;
                } else {
                    if (js_parse_expr2(s, FALSE))
                        goto fail;
                    emit_op(s, OP_drop);
                }

                /* close the closures before the first iteration */
                close_scopes(s, s->cur_func->scope_level, block_scope_level);
            }
            if (js_parse_expect(s, ';'))
                goto fail;

            label_test = new_label(s);
            label_body = new_label(s);

            /* test expression */
            if (s->token.val == ';') {
                /* no test expression */
                label_test = label_body;
            } else {
                emit_label(s, label_test);
                if (js_parse_expr(s))
                    goto fail;
                emit_goto(s, OP_if_false, label_break);
            }
            if (js_parse_expect(s, ';'))
                goto fail;

            if (s->token.val == ')') {
                /* no end expression */
                break_entry.label_cont = label_cont = label_test;
                pos_cont = 0; /* avoid warning */
            } else {
                /* skip the end expression */
                emit_goto(s, OP_goto, label_body);

                pos_cont = s->cur_func->byte_code.size;
                emit_label(s, label_cont);
                if (js_parse_expr(s))
                    goto fail;
                emit_op(s, OP_drop);
                if (label_test != label_body)
                    emit_goto(s, OP_goto, label_test);
            }
            if (js_parse_expect(s, ')'))
                goto fail;

            pos_body = s->cur_func->byte_code.size;
            emit_label(s, label_body);
            if (js_parse_statement(s))
                goto fail;

            /* close the closures before the next iteration */
            /* XXX: check continue case */
            close_scopes(s, s->cur_func->scope_level, block_scope_level);

            if (OPTIMIZE && label_test != label_body && label_cont != label_test) {
                /* move the increment code here */
                DynBuf *bc = &s->cur_func->byte_code;
                int chunk_size = pos_body - pos_cont;
                int offset = bc->size - pos_cont;
                int i;
                if (dbuf_claim(bc, chunk_size))
                    goto fail;
                dbuf_put(bc, bc->buf + pos_cont, chunk_size);
                memset(bc->buf + pos_cont, OP_nop, chunk_size);
                /* increment part ends with a goto */
                s->cur_func->last_opcode_pos = bc->size - 5;
                /* relocate labels */
                for (i = label_cont; i < s->cur_func->label_count; i++) {
                    LabelSlot *ls = &s->cur_func->label_slots[i];
                    if (ls->pos >= pos_cont && ls->pos < pos_body)
                        ls->pos += offset;
                }
            } else {
                emit_goto(s, OP_goto, label_cont);
            }

            emit_label(s, label_break);

            pop_break_entry(s);
            pop_scope(s);
        }
        break;
    case TOK_BREAK:
    case TOK_CONTINUE:
        {
            int is_cont = s->token.val - TOK_BREAK;
            int label;

            if (next_token(s))
                goto fail;
            if (!s->got_lf && s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved)
                label = s->token.u.ident.atom;
            else
                label = JS_ATOM_NULL;
            if (emit_break(s, label, is_cont))
                goto fail;
            if (label != JS_ATOM_NULL) {
                if (next_token(s))
                    goto fail;
            }
            if (js_parse_expect_semi(s))
                goto fail;
        }
        break;
    case TOK_SWITCH:
        {
            int label_case, label_break, label1;
            int default_label_pos;
            BlockEnv break_entry;

            if (next_token(s))
                goto fail;

            set_eval_ret_undefined(s);
            if (js_parse_expr_paren(s))
                goto fail;

            if (push_scope(s) < 0)
                goto fail;
            label_break = new_label(s);
            push_break_entry(s->cur_func, &break_entry,
                             label_name, label_break, -1, 1);

            if (js_parse_expect(s, '{'))
                goto fail;

            default_label_pos = -1;
            label_case = -1;
            while (s->token.val != '}') {
                if (s->token.val == TOK_CASE) {
                    label1 = -1;
                    if (label_case >= 0) {
                        /* skip the case if needed */
                        label1 = emit_goto(s, OP_goto, -1);
                    }
                    emit_label(s, label_case);
                    label_case = -1;
                    for (;;) {
                        /* parse a sequence of case clauses */
                        if (next_token(s))
                            goto fail;
                        emit_op(s, OP_dup);
                        if (js_parse_expr(s))
                            goto fail;
                        if (js_parse_expect(s, ':'))
                            goto fail;
                        emit_op(s, OP_strict_eq);
                        if (s->token.val == TOK_CASE) {
                            label1 = emit_goto(s, OP_if_true, label1);
                        } else {
                            label_case = emit_goto(s, OP_if_false, -1);
                            emit_label(s, label1);
                            break;
                        }
                    }
                } else if (s->token.val == TOK_DEFAULT) {
                    if (next_token(s))
                        goto fail;
                    if (js_parse_expect(s, ':'))
                        goto fail;
                    if (default_label_pos >= 0) {
                        js_parse_error(s, "duplicate default");
                        goto fail;
                    }
                    if (label_case < 0) {
                        /* falling thru direct from switch expression */
                        label_case = emit_goto(s, OP_goto, -1);
                    }
                    /* Emit a dummy label opcode. Label will be patched after
                       the end of the switch body. Do not use emit_label(s, 0)
                       because it would clobber label 0 address, preventing
                       proper optimizer operation.
                     */
                    emit_op(s, OP_label);
                    emit_u32(s, 0);
                    default_label_pos = s->cur_func->byte_code.size - 4;
                } else {
                    if (label_case < 0) {
                        /* falling thru direct from switch expression */
                        js_parse_error(s, "invalid switch statement");
                        goto fail;
                    }
                    if (js_parse_statement_or_decl(s, DECL_MASK_ALL & ~DECL_MASK_USING))
                        goto fail;
                }
            }
            if (js_parse_expect(s, '}'))
                goto fail;
            if (default_label_pos >= 0) {
                /* Ugly patch for the `default` label, shameful and risky */
                put_u32(s->cur_func->byte_code.buf + default_label_pos,
                        label_case);
                s->cur_func->label_slots[label_case].pos = default_label_pos + 4;
            } else {
                emit_label(s, label_case);
            }
            emit_label(s, label_break);
            emit_op(s, OP_drop); /* drop the switch expression */

            pop_break_entry(s);
            pop_scope(s);
        }
        break;
    case TOK_TRY:
        {
            int label_catch, label_catch2, label_finally, label_end;
            JSAtom name;
            BlockEnv block_env;

            if (next_token(s))
                goto fail;
            label_catch = new_label(s);
            label_catch2 = new_label(s);
            label_finally = new_label(s);
            label_end = new_label(s);

            emit_goto(s, OP_catch, label_catch);

            push_break_entry(s->cur_func, &block_env,
                             JS_ATOM_NULL, -1, -1, 1);
            block_env.label_finally = label_finally;

            set_eval_ret_undefined(s);
            if (js_parse_block(s))
                goto fail;

            pop_break_entry(s);

            if (js_is_live_code(s)) {
                /* drop the catch offset */
                emit_op(s, OP_drop);
                /* must push dummy value to keep same stack size */
                emit_op(s, OP_undefined);
                emit_goto(s, OP_gosub, label_finally);
                emit_op(s, OP_drop);

                emit_goto(s, OP_goto, label_end);
            }

            if (s->token.val == TOK_CATCH) {
                if (next_token(s))
                    goto fail;

                if (push_scope(s) < 0)  /* catch variable */
                    goto fail;
                emit_label(s, label_catch);

                if (s->token.val == '{') {
                    /* support optional-catch-binding feature */
                    emit_op(s, OP_drop);    /* pop the exception object */
                } else {
                    if (js_parse_expect(s, '('))
                        goto fail;
                    if (!(s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved)) {
                        if (s->token.val == '[' || s->token.val == '{') {
                            /* XXX: TOK_LET is not completely correct */
                            if (js_parse_destructuring_element(s, TOK_LET, 0, TRUE, -1, TRUE, FALSE) < 0)
                                goto fail;
                        } else {
                            js_parse_error(s, "identifier expected");
                            goto fail;
                        }
                    } else {
                        name = ctx->DupAtom(s->token.u.ident.atom);
                        if (next_token(s)
                        ||  ((s->cur_func->js_mode & JS_MODE_TYPES) && s->token.val == ':' &&
                             js_skip_colon_type(s))
                        ||  js_define_var(s, name, TOK_CATCH) < 0) {
                            ctx->FreeAtom(name);
                            goto fail;
                        }
                        /* store the exception value in the catch variable */
                        emit_op(s, OP_scope_put_var);
                        emit_u32(s, name);
                        emit_u16(s, s->cur_func->scope_level);
                    }
                    if (js_parse_expect(s, ')'))
                        goto fail;
                }
                /* XXX: should keep the address to nop it out if there is no finally block */
                emit_goto(s, OP_catch, label_catch2);

                if (push_scope(s) < 0)  /* catch block */
                    goto fail;
                push_break_entry(s->cur_func, &block_env, JS_ATOM_NULL,
                                 -1, -1, 1);
                block_env.label_finally = label_finally;

                set_eval_ret_undefined(s);
                if (js_parse_block(s))
                    goto fail;

                pop_break_entry(s);
                pop_scope(s);  /* catch block */
                pop_scope(s);  /* catch variable */

                if (js_is_live_code(s)) {
                    /* drop the catch2 offset */
                    emit_op(s, OP_drop);
                    /* XXX: should keep the address to nop it out if there is no finally block */
                    /* must push dummy value to keep same stack size */
                    emit_op(s, OP_undefined);
                    emit_goto(s, OP_gosub, label_finally);
                    emit_op(s, OP_drop);
                    emit_goto(s, OP_goto, label_end);
                }
                /* catch exceptions thrown in the catch block to execute the
                 * finally clause and rethrow the exception */
                emit_label(s, label_catch2);
                /* catch value is at TOS, no need to push undefined */
                emit_goto(s, OP_gosub, label_finally);
                emit_op(s, OP_throw);

            } else if (s->token.val == TOK_FINALLY) {
                /* finally without catch : execute the finally clause
                 * and rethrow the exception */
                emit_label(s, label_catch);
                /* catch value is at TOS, no need to push undefined */
                emit_goto(s, OP_gosub, label_finally);
                emit_op(s, OP_throw);
            } else {
                js_parse_error(s, "expecting catch or finally");
                goto fail;
            }
            emit_label(s, label_finally);
            if (s->token.val == TOK_FINALLY) {
                int saved_eval_ret_idx = 0; /* avoid warning */

                if (next_token(s))
                    goto fail;
                /* on the stack: ret_value gosub_ret_value */
                push_break_entry(s->cur_func, &block_env, JS_ATOM_NULL,
                                 -1, -1, 2);

                if (s->cur_func->eval_ret_idx >= 0) {
                    /* 'finally' updates eval_ret only if not a normal
                       termination */
                    saved_eval_ret_idx =
                        add_var(s->ctx, s->cur_func, JS_ATOM__ret_);
                    if (saved_eval_ret_idx < 0)
                        goto fail;
                    emit_op(s, OP_get_loc);
                    emit_u16(s, s->cur_func->eval_ret_idx);
                    emit_op(s, OP_put_loc);
                    emit_u16(s, saved_eval_ret_idx);
                    set_eval_ret_undefined(s);
                }

                if (js_parse_block(s))
                    goto fail;

                if (s->cur_func->eval_ret_idx >= 0) {
                    emit_op(s, OP_get_loc);
                    emit_u16(s, saved_eval_ret_idx);
                    emit_op(s, OP_put_loc);
                    emit_u16(s, s->cur_func->eval_ret_idx);
                }
                pop_break_entry(s);
            }
            emit_op(s, OP_ret);
            emit_label(s, label_end);
        }
        break;
    case ';':
        /* empty statement */
        if (next_token(s))
            goto fail;
        break;
    case TOK_WITH:
        if (s->cur_func->js_mode & JS_MODE_STRICT) {
            js_parse_error(s, "invalid keyword: with");
            goto fail;
        } else {
            int with_idx;

            if (next_token(s))
                goto fail;

            if (js_parse_expr_paren(s))
                goto fail;

            if (push_scope(s) < 0)
                goto fail;
            with_idx = define_var(s, s->cur_func, JS_ATOM__with_,
                                  JSVarDefEnum::JS_VAR_DEF_WITH);
            if (with_idx < 0)
                goto fail;
            emit_op(s, OP_to_object);
            emit_op(s, OP_put_loc);
            emit_u16(s, with_idx);

            set_eval_ret_undefined(s);
            if (js_parse_statement(s))
                goto fail;

            /* Popping scope drops lexical context for the with object variable */
            pop_scope(s);
        }
        break;
    case TOK_FUNCTION:
        /* ES6 Annex B.3.2 and B.3.3 semantics */
        if (!(decl_mask & DECL_MASK_FUNC))
            goto func_decl_error;
        if (!(decl_mask & DECL_MASK_OTHER) && peek_token(s, FALSE) == '*')
            goto func_decl_error;
        goto parse_func_var;
    case TOK_INTERFACE:
        /* a strict mode reserved word: only 'interface Name' in "use types" mode */
        if (!(s->cur_func->js_mode & JS_MODE_TYPES) || peek_token(s, TRUE) != TOK_IDENT) {
            js_parse_error(s, "unexpected token in expression: 'interface'");
            goto fail;
        }
        if (js_parse_interface_decl(s))
            goto fail;
        break;
    case TOK_IDENT:
        if ((s->cur_func->js_mode & JS_MODE_TYPES) && peek_token(s, TRUE) == TOK_IDENT) {
            /* declarations that only exist for the type system */
            if (s->token.u.ident.atom == JS_ATOM_type) {
                if (js_parse_type_alias_decl(s))
                    goto fail;
                break;
            }
            if (s->token.u.ident.atom == JS_ATOM_interface) {
                if (js_parse_interface_decl(s))
                    goto fail;
                break;
            }
            if (s->token.u.ident.atom == JS_ATOM_abstract) {
                /* abstract class: the modifier is erased */
                const uint8_t *save_ptr = s->token.ptr;
                (void)save_ptr;
                if (!(decl_mask & DECL_MASK_OTHER)) {
                    js_parse_error(s, "class declarations can't appear in single-statement context");
                    goto fail;
                }
                if (next_token(s))
                    goto fail;
                if (s->token.val != TOK_CLASS) {
                    js_parse_error(s, "'class' expected after 'abstract'");
                    goto fail;
                }
                if (js_parse_class(s, FALSE, JSParseExportEnum::JS_PARSE_EXPORT_NONE))
                    return -1;
                break;
            }
        }
        if ((s->cur_func->js_mode & JS_MODE_TYPES) &&
            s->token.u.ident.atom == JS_ATOM_namespace &&
            peek_token(s, TRUE) == TOK_IDENT) {
            if (next_token(s) || js_parse_namespace_decl(s, FALSE))
                goto fail;
            break;
        }
        if ((s->cur_func->js_mode & JS_MODE_TYPES) &&
            s->token.u.ident.atom == JS_ATOM_declare) {
            int t = peek_token(s, TRUE);
            if (t == TOK_IDENT || t == TOK_FUNCTION || t == TOK_CONST ||
                t == TOK_VAR || t == TOK_CLASS || t == TOK_ENUM ||
                t == TOK_INTERFACE) {
                if (js_parse_declare(s))
                    goto fail;
                break;
            }
        }
        if (s->token.u.ident.is_reserved) {
            js_parse_error_reserved_identifier(s);
            goto fail;
        }
        /* Determine if `let` introduces a Declaration or an ExpressionStatement */
        switch (is_let(s, decl_mask)) {
        case TRUE:
            tok = TOK_LET;
            goto haslet;
        case FALSE:
            break;
        default:
            goto fail;
        }
        if (token_is_pseudo_keyword(s, JS_ATOM_async) &&
            peek_token(s, TRUE) == TOK_FUNCTION) {
            if (!(decl_mask & DECL_MASK_OTHER)) {
            func_decl_error:
                js_parse_error(s, "function declarations can't appear in single-statement context");
                goto fail;
            }
        parse_func_var:
            if (js_parse_function_decl(s, JSParseFunctionEnum::JS_PARSE_FUNC_VAR,
                                       JS_FUNC_NORMAL, JS_ATOM_NULL,
                                       s->token.ptr))
                goto fail;
            break;
        } else if (is_using(s)) {
            JSFunctionDef *fd = s->cur_func;
            if (!(decl_mask & DECL_MASK_USING)) {
                js_parse_error(s, "using declaration is not allowed in this context");
                goto fail;
            }
            if (fd->is_eval &&
                (fd->eval_type == JS_EVAL_TYPE_GLOBAL ||
                 fd->eval_type == JS_EVAL_TYPE_DIRECT ||
                 fd->eval_type == JS_EVAL_TYPE_INDIRECT) &&
                fd->scope_level == fd->body_scope) {
                js_parse_error(s, "using declaration is not allowed at the top level of a script");
                goto fail;
            }
            if (next_token(s))
                goto fail;
            if (js_parse_var(s, PF_IN_ACCEPTED, TOK_USING, /*export_flag*/FALSE, FALSE))
                goto fail;
            if (js_parse_expect_semi(s))
                goto fail;
            break;
        }
        goto hasexpr;

    case '@':
        if (s->cur_func->js_mode & JS_MODE_TYPES) {
            if (js_parse_decorators(s))
                goto fail;
            if (s->token.val != TOK_CLASS) {
                if (s->token.val == TOK_EXPORT && s->cur_func->module) {
                    if (js_parse_export(s))
                        goto fail;
                    break;
                }
                js_parse_error(s, "a decorator must be followed by a class");
                goto fail;
            }
        }
        /* fall through */
    case TOK_CLASS:
        if (!(decl_mask & DECL_MASK_OTHER)) {
            js_parse_error(s, "class declarations can't appear in single-statement context");
            goto fail;
        }
        if (js_parse_class(s, FALSE, JSParseExportEnum::JS_PARSE_EXPORT_NONE))
            return -1;
        break;

    case TOK_DEBUGGER:
        /* currently no debugger, so just skip the keyword */
        if (next_token(s))
            goto fail;
        if (js_parse_expect_semi(s))
            goto fail;
        break;

    case TOK_ENUM:
        if (s->cur_func->js_mode & JS_MODE_TYPES) {
            if (!(decl_mask & DECL_MASK_OTHER)) {
                js_parse_error(s, "lexical declarations can't appear in single-statement context");
                goto fail;
            }
            if (js_parse_enum_decl(s, FALSE))
                goto fail;
            break;
        }
        js_unsupported_keyword(s, s->token.u.ident.atom);
        goto fail;
    case TOK_EXPORT:
        if ((s->cur_func->js_mode & JS_MODE_TYPES) && s->cur_func->is_namespace) {
            int first = s->cur_func->var_count;
            if (next_token(s))
                goto fail;
            if (s->token.val == TOK_IDENT && s->token.u.ident.atom == JS_ATOM_namespace &&
                peek_token(s, TRUE) == TOK_IDENT) {
                if (next_token(s) || js_parse_namespace_decl(s, TRUE))
                    goto fail;
                break;
            }
            if (js_parse_statement_or_decl(s, DECL_MASK_ALL))
                goto fail;
            if (js_namespace_export_sync(s, first))
                goto fail;
            if (js_expand_array(s->ctx, &s->cur_func->ns_ranges, &s->cur_func->ns_range_size,
                                2 * s->cur_func->ns_range_count + 2))
                goto fail;
            s->cur_func->ns_ranges[2 * s->cur_func->ns_range_count] = first;
            s->cur_func->ns_ranges[2 * s->cur_func->ns_range_count + 1] = s->cur_func->var_count;
            s->cur_func->ns_range_count++;
            break;
        }
        return js_parse_error(s, "export is only valid at the top level of a module");
    case TOK_EXTENDS:
        js_unsupported_keyword(s, s->token.u.ident.atom);
        goto fail;

    default:
    hasexpr:
        emit_source_pos(s, s->token.ptr);
        if (js_parse_expr(s))
            goto fail;
        if (s->cur_func->eval_ret_idx >= 0) {
            /* store the expression value so that it can be returned
               by eval() */
            emit_op(s, OP_put_loc);
            emit_u16(s, s->cur_func->eval_ret_idx);
        } else {
            emit_op(s, OP_drop); /* drop the result */
        }
        if (js_parse_expect_semi(s))
            goto fail;
        break;
    }
done:
    ctx->FreeAtom(label_name);
    return 0;
fail:
    ctx->FreeAtom(label_name);
    return -1;
}
