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
static int js_direct_finish(JSContext *ctx, JSFunctionDef *fd)
{
    IRFunc *f = fd->direct->ir;
    int n = 0;
    LineNumberSlot *sl = (LineNumberSlot *)ctx->Malloc(js_array_size(f->ninsts + 1, sizeof(*sl)));
    if (!sl)
        return -1;
    for (uint32_t i = 0; i < f->ninsts; i++) {
        uint32_t pos = f->insts[i].src_pc;
        if (pos == 0)
            continue;
        sl[n].pc = i;
        sl[n].source_pos = pos - 1;
        f->insts[i].src_pc = i;
        n++;
    }
    ctx->Free(fd->line_number_slots);
    fd->line_number_slots = sl;
    fd->line_number_count = n;
    ctx->Free(fd->label_slots);
    fd->label_slots = NULL;
    ctx->Free(fd->jump_slots);
    fd->jump_slots = NULL;
    compute_pc2line_info(fd);
    ctx->Free(fd->line_number_slots);
    fd->line_number_slots = NULL;
    dbuf_free(&fd->byte_code);
    js_dbuf_init(ctx, &fd->byte_code);
    /* the pc of an instruction is its index: the buffer only has to cover the indexes */
    for (uint32_t i = 0; i < f->ninsts + 2; i++)
        dbuf_putc(&fd->byte_code, OP_return_undef);
    fd->use_short_opcodes = TRUE;
    return 0;
}

/* create a function object from a function definition. The function
   definition is freed. All the child functions are also created. It
   must be done this way to resolve all the variables. */
static JSValue js_create_function(JSContext *ctx, JSFunctionDef *fd)
{
    JSValue func_obj;
    JSFunctionBytecode *b;
    struct list_head *el, *el1;
    int stack_size, scope, idx;
    int function_size, byte_code_offset, cpool_offset;
    int closure_var_offset, vardefs_offset;
    BOOL strip_var_debug;
    
    /* recompute scope linkage */
    for (scope = 0; scope < fd->scope_count; scope++) {
        fd->scopes[scope].first = -1;
    }
    if (fd->has_parameter_expressions) {
        /* special end of variable list marker for the argument scope */
        fd->scopes[ARG_SCOPE_INDEX].first = ARG_SCOPE_END;
    }
    for (idx = 0; idx < fd->var_count; idx++) {
        JSVarDef *vd = &fd->vars[idx];
        vd->scope_next = fd->scopes[vd->scope_level].first;
        fd->scopes[vd->scope_level].first = idx;
    }
    for (scope = 2; scope < fd->scope_count; scope++) {
        JSVarScope *sd = &fd->scopes[scope];
        if (sd->first < 0)
            sd->first = fd->scopes[sd->parent].first;
    }
    for (idx = 0; idx < fd->var_count; idx++) {
        JSVarDef *vd = &fd->vars[idx];
        if (vd->scope_next < 0 && vd->scope_level > 1) {
            scope = fd->scopes[vd->scope_level].parent;
            vd->scope_next = fd->scopes[scope].first;
        }
    }

    /* if the function contains an eval call, the closure variables
       are used to compile the eval and they must be ordered by scope,
       so it is necessary to create the closure variables before any
       other variable lookup is done. */
    if (fd->has_eval_call) {
        if (add_eval_variables(ctx, fd))
            goto fail;
    }

    /* add the module global variables in the closure */
    if (fd->is_eval) {
        if (add_global_variables(ctx, fd))
            goto fail;
    } 

    /* first create all the child functions */
    list_for_each_safe(el, el1, &fd->child_list) {
        JSFunctionDef *fd1;
        int cpool_idx;

        fd1 = list_entry(el, JSFunctionDef, link);
        cpool_idx = fd1->parent_cpool_idx;
        func_obj = js_create_function(ctx, fd1);
        if (JS_IsException(func_obj))
            goto fail;
        /* save it in the constant pool */
        assert(cpool_idx >= 0);
        fd->cpool[cpool_idx] = func_obj;
    }

#if defined(DUMP_BYTECODE) && (DUMP_BYTECODE & 4)
    if (!fd->strip_debug) {
        printf("pass 1\n");
        dump_byte_code(ctx, 1, fd->byte_code.buf, fd->byte_code.size,
                       NULL, fd->args, fd->arg_count, fd->vars, fd->var_count,
                       fd->closure_var, fd->closure_var_count,
                       fd->cpool, fd->cpool_count, fd->source,
                       fd->label_slots, NULL);
        printf("\n");
    }
#endif

    if (js_direct_build(ctx, fd) < 0)
        goto fail;

    if (ctx->rt->direct == 3 && fd->direct && fd->direct->ir &&
        fd->var_count == fd->direct->nlocals && fd->arg_count == fd->direct->nargs) {
        if (js_direct_finish(ctx, fd))
            goto fail;
        stack_size = 0;
    } else {
    if (ctx->rt->direct == 3) {
        /* no stack fallback: a construct direct emission cannot compile is an error */
        ctx->ThrowSyntaxError("unsupported construct in direct emission (%s)", js_reg_stats.last_why ? js_reg_stats.last_why : "?");
        goto fail;
    }
    if (resolve_variables(ctx, fd))
        goto fail;

#if defined(DUMP_BYTECODE) && (DUMP_BYTECODE & 2)
    if (!fd->strip_debug) {
        printf("pass 2\n");
        dump_byte_code(ctx, 2, fd->byte_code.buf, fd->byte_code.size,
                       NULL, fd->args, fd->arg_count, fd->vars, fd->var_count,
                       fd->closure_var, fd->closure_var_count,
                       fd->cpool, fd->cpool_count, fd->source,
                       fd->label_slots, NULL);
        printf("\n");
    }
#endif

    if (resolve_labels(ctx, fd))
        goto fail;

    if (compute_stack_size(ctx, fd, &stack_size) < 0)
        goto fail;

    if (js_resolve_types(ctx, fd, stack_size) < 0)
        goto fail;
    }

    if (fd->strip_debug) {
        function_size = offsetof(JSFunctionBytecode, debug);
    } else {
        function_size = sizeof(*b);
    }
    cpool_offset = function_size;
    function_size += fd->cpool_count * sizeof(*fd->cpool);
    vardefs_offset = function_size;
    function_size += (fd->arg_count + fd->var_count) * sizeof(*b->vardefs);
    closure_var_offset = function_size;
    function_size += fd->closure_var_count * sizeof(*fd->closure_var);
    byte_code_offset = function_size;
    function_size += fd->byte_code.size;

    b = (JSFunctionBytecode *)ctx->Mallocz(function_size);
    if (!b)
        goto fail;
    js_rc(b)->ref_count = 1;

    b->byte_code_buf = (uint8_t *)(void *)((uint8_t*)b + byte_code_offset);
    b->byte_code_len = fd->byte_code.size;
    memcpy(b->byte_code_buf, fd->byte_code.buf, fd->byte_code.size);
    ctx->Free(fd->byte_code.buf);
    fd->byte_code.buf = NULL;

    strip_var_debug = fd->strip_debug && !fd->has_eval_call; /* XXX: check */
    b->func_name = fd->func_name;
    if (fd->arg_count + fd->var_count > 0) {
        int i;
        b->vardefs = (JSBytecodeVarDef *)(void *)((uint8_t*)b + vardefs_offset);
        for(i = 0; i < fd->arg_count; i++) {
            JSVarDef *vd = &fd->args[i];
            JSBytecodeVarDef *vd1 = &b->vardefs[i];
            if (strip_var_debug) {
                ctx->FreeAtom(vd->var_name);
                vd1->var_name = JS_ATOM_NULL;
            } else {
                vd1->var_name = vd->var_name;
            }
            vd1->has_scope = (vd->scope_level != 0);
            vd1->scope_next = vd->scope_next;
            vd1->is_const = vd->is_const;
            vd1->is_lexical = vd->is_lexical;
            vd1->is_captured = vd->is_captured;
            vd1->var_kind = vd->var_kind;
            vd1->var_type = vd->var_type;
            vd1->var_ref_idx = vd->var_ref_idx;
        }
        
        for(i = 0; i < fd->var_count; i++) {
            JSVarDef *vd = &fd->vars[i];
            JSBytecodeVarDef *vd1 = &b->vardefs[i + fd->arg_count];
            if (strip_var_debug) {
                ctx->FreeAtom(vd->var_name);
                vd1->var_name = JS_ATOM_NULL;
            } else {
                vd1->var_name = vd->var_name;
            }
            vd1->has_scope = (vd->scope_level != 0);
            vd1->scope_next = vd->scope_next;
            vd1->is_const = vd->is_const;
            vd1->is_lexical = vd->is_lexical;
            vd1->is_captured = vd->is_captured;
            vd1->var_kind = vd->var_kind;
            vd1->var_type = vd->var_type;
            vd1->var_ref_idx = vd->var_ref_idx;
        }
        b->var_count = fd->var_count;
        b->arg_count = fd->arg_count;
        b->defined_arg_count = fd->defined_arg_count;
        b->var_ref_count = fd->var_ref_count;
        ctx->Free(fd->args);
        ctx->Free(fd->vars);
    }
    b->cpool_count = fd->cpool_count;
    if (b->cpool_count) {
        b->cpool = (JSValue *)(void *)((uint8_t*)b + cpool_offset);
        memcpy(b->cpool, fd->cpool, b->cpool_count * sizeof(*b->cpool));
    }
    ctx->Free(fd->cpool);
    fd->cpool = NULL;

    b->stack_size = stack_size;

    if (fd->strip_debug) {
        ctx->FreeAtom(fd->filename);
        dbuf_free(&fd->pc2line);    // probably useless
    } else {
        /* XXX: source and pc2line info should be packed at the end of the
           JSFunctionBytecode structure, avoiding allocation overhead
         */
        b->has_debug = 1;
        b->debug.filename = fd->filename;

        //DynBuf pc2line;
        //compute_pc2line_info(fd, &pc2line);
        //ctx->Free(fd->line_number_slots)
        b->debug.pc2line_buf = (uint8_t *)ctx->Realloc(fd->pc2line.buf, fd->pc2line.size);
        if (!b->debug.pc2line_buf)
            b->debug.pc2line_buf = fd->pc2line.buf;
        b->debug.pc2line_len = fd->pc2line.size;
        b->debug.source = fd->source;
        b->debug.source_len = fd->source_len;
    }
    if (fd->scopes != fd->def_scope_array)
        ctx->Free(fd->scopes);

    b->closure_var_count = fd->closure_var_count;
    if (b->closure_var_count) {
        if (strip_var_debug) {
            int i;
            for(i = 0; i < fd->closure_var_count; i++) {
                JSClosureVar *cv = &fd->closure_var[i];
                if (cv->closure_type != JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF &&
                    cv->closure_type != JSClosureTypeEnum::JS_CLOSURE_GLOBAL_DECL &&
                    cv->closure_type != JSClosureTypeEnum::JS_CLOSURE_GLOBAL &&
                    cv->closure_type != JSClosureTypeEnum::JS_CLOSURE_MODULE_DECL &&
                    cv->closure_type != JSClosureTypeEnum::JS_CLOSURE_MODULE_IMPORT) {
                    ctx->FreeAtom(cv->var_name);
                    cv->var_name = JS_ATOM_NULL;
                }
            }
        }
        b->closure_var = (JSClosureVar *)(void *)((uint8_t*)b + closure_var_offset);
        memcpy(b->closure_var, fd->closure_var, b->closure_var_count * sizeof(*b->closure_var));
    }
    ctx->Free(fd->closure_var);
    fd->closure_var = NULL;

    if (fd->direct) {
        JSDirect *D = fd->direct;
        if (D->ir && D->nlocals == fd->var_count && D->nargs == fd->arg_count) {
            b->direct_ir = D->ir;
            D->ir = NULL;
            b->direct_atoms = (uint32_t *)D->atoms;
            b->direct_natoms = (uint32_t)D->natoms;
            D->atoms = NULL;
            D->natoms = 0;
        }
        js_direct_free(ctx, D, false);
        fd->direct = NULL;
    }

    if (!b->direct_ir) {
        /* census of the functions that run from converted stack code */
        static const char *kn[] = { "stack: stmt", "stack: var", "stack: expr", "stack: arrow", "stack: getter", "stack: setter", "stack: method", "stack: static init", "stack: constructor", "stack: derived constructor" };
        js_reg_note_direct(NULL, fd->is_eval ? "stack: eval code" : !fd->parent ? "stack: top level" : fd->parent_cpool_idx < 0 ? "stack: no parent slot" : kn[(int)fd->func_type]);
    }

    b->has_prototype = fd->has_prototype;
    b->has_simple_parameter_list = fd->has_simple_parameter_list;
    b->js_mode = fd->js_mode;
    b->is_derived_class_constructor = fd->is_derived_class_constructor;
    b->func_kind = fd->func_kind;
    b->need_home_object = (fd->home_object_var_idx >= 0 ||
                           fd->need_home_object);
    b->new_target_allowed = fd->new_target_allowed;
    b->super_call_allowed = fd->super_call_allowed;
    b->super_allowed = fd->super_allowed;
    b->arguments_allowed = fd->arguments_allowed;
    b->is_direct_or_indirect_eval = (fd->eval_type == JS_EVAL_TYPE_DIRECT ||
                                     fd->eval_type == JS_EVAL_TYPE_INDIRECT);
    b->realm = ctx->DupContext();

    add_gc_object(ctx->rt, &b->header, JS_GC_OBJ_TYPE_FUNCTION_BYTECODE);

#if defined(DUMP_BYTECODE) && (DUMP_BYTECODE & 1)
    if (!fd->strip_debug) {
        js_dump_function_bytecode(ctx, b);
    }
#endif

    if (fd->parent) {
        /* remove from parent list */
        list_del(&fd->link);
    }

    ctx->Free(fd);
    return JS_MKPTR(JS_TAG_FUNCTION_BYTECODE, b);
 fail:
    js_free_function_def(ctx, fd);
    return JS_EXCEPTION;
}

static void free_function_bytecode(JSRuntime *rt, JSFunctionBytecode *b)
{
    int i;

#if 0
    {
        char buf[ATOM_GET_STR_BUF_SIZE];
        printf("freeing %s\n",
               rt->AtomGetStr(buf, sizeof(buf), b->func_name));
    }
#endif
    js_reg_free(rt, b);
    if (b->direct_ir) {
        b->direct_ir->destroy();
        rt->Free(b->direct_ir);
    }
    for (i = 0; i < (int)b->direct_natoms; i++)
        rt->FreeAtom(b->direct_atoms[i]);
    rt->Free(b->direct_atoms);
    if (b->byte_code_buf)
        free_bytecode_atoms(rt, ByteSpan(b->byte_code_buf, b->byte_code_len), TRUE);

    if (b->vardefs) {
        for(i = 0; i < b->arg_count + b->var_count; i++) {
            rt->FreeAtom(b->vardefs[i].var_name);
        }
    }
    for(i = 0; i < b->cpool_count; i++)
        rt->FreeValue(b->cpool[i]);

    for(i = 0; i < b->closure_var_count; i++) {
        JSClosureVar *cv = &b->closure_var[i];
        rt->FreeAtom(cv->var_name);
    }
    if (b->realm)
        JS_FreeContext(b->realm);

    rt->FreeAtom(b->func_name);
    if (b->has_debug) {
        rt->FreeAtom(b->debug.filename);
        rt->Free(b->debug.pc2line_buf);
        rt->Free(b->debug.source);
    }

    remove_gc_object(&b->header);
    if (rt->gc_phase == JSGCPhaseEnum::JS_GC_PHASE_REMOVE_CYCLES && js_rc(b)->ref_count != 0) {
        list_add_tail(&b->header.link, &rt->gc_zero_ref_count_list);
    } else {
        rt->Free(b);
    }
}

static __exception int js_parse_directives(JSParseState *s)
{
    char str[20];
    JSParsePos pos;
    BOOL has_semi;

    if (s->token.val != TOK_STRING)
        return 0;

    js_parse_get_pos(s, &pos);

    while(s->token.val == TOK_STRING) {
        /* Copy actual source string representation */
        snprintf(str, sizeof str, "%.*s",
                 (int)(s->buf_ptr - s->token.ptr - 2), s->token.ptr + 1);

        if (next_token(s))
            return -1;

        has_semi = FALSE;
        switch (s->token.val) {
        case ';':
            if (next_token(s))
                return -1;
            has_semi = TRUE;
            break;
        case '}':
        case TOK_EOF:
            has_semi = TRUE;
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
            if (s->got_lf)
                has_semi = TRUE;
            break;
        default:
            break;
        }
        if (!has_semi)
            break;
        if (!strcmp(str, "use strict")) {
            s->cur_func->has_use_strict = TRUE;
            s->cur_func->js_mode |= JS_MODE_STRICT;
        } else if (!strcmp(str, "use types")) {
            /* typed mode implies strict mode */
            s->cur_func->has_use_strict = TRUE;
            s->cur_func->js_mode |= JS_MODE_STRICT | JS_MODE_TYPES;
        }
    }
    return js_parse_seek_token(s, &pos);
}

/* return TRUE if the keyword is forbidden only in strict mode */
static BOOL is_strict_future_keyword(JSAtom atom)
{
    return (atom >= JS_ATOM_LAST_KEYWORD + 1 && atom <= JS_ATOM_LAST_STRICT_KEYWORD);
}

static int js_parse_function_check_names(JSParseState *s, JSFunctionDef *fd,
                                         JSAtom func_name)
{
    JSAtom name;
    int i, idx;

    if (fd->js_mode & JS_MODE_STRICT) {
        if (!fd->has_simple_parameter_list && fd->has_use_strict) {
            return js_parse_error(s, "\"use strict\" not allowed in function with default or destructuring parameter");
        }
        if (func_name == JS_ATOM_eval || func_name == JS_ATOM_arguments ||
            is_strict_future_keyword(func_name)) {
            return js_parse_error(s, "invalid function name in strict code");
        }
        for (idx = 0; idx < fd->arg_count; idx++) {
            name = fd->args[idx].var_name;

            if (name == JS_ATOM_eval || name == JS_ATOM_arguments ||
                is_strict_future_keyword(name)) {
                return js_parse_error(s, "invalid argument name in strict code");
            }
        }
    }
    /* check async_generator case */
    if ((fd->js_mode & JS_MODE_STRICT)
    ||  !fd->has_simple_parameter_list
    ||  (fd->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_METHOD && fd->func_kind == JS_FUNC_ASYNC)
    ||  fd->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW
    ||  fd->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_METHOD) {
        for (idx = 0; idx < fd->arg_count; idx++) {
            name = fd->args[idx].var_name;
            if (name != JS_ATOM_NULL) {
                for (i = 0; i < idx; i++) {
                    if (fd->args[i].var_name == name)
                        goto duplicate;
                }
                /* Check if argument name duplicates a destructuring parameter */
                /* XXX: should have a flag for such variables */
                for (i = 0; i < fd->var_count; i++) {
                    if (fd->vars[i].var_name == name &&
                        fd->vars[i].scope_level == 0)
                        goto duplicate;
                }
            }
        }
    }
    return 0;

duplicate:
    return js_parse_error(s, "duplicate argument names not allowed in this context");
}

/* create a function to initialize class fields */
static JSFunctionDef *js_parse_function_class_fields_init(JSParseState *s)
{
    JSFunctionDef *fd;

    fd = js_new_function_def(s->ctx, s->cur_func, FALSE, FALSE,
                             s->filename, s->buf_start,
                             &s->get_line_col_cache);
    if (!fd)
        return NULL;
    fd->func_name = JS_ATOM_NULL;
    fd->has_prototype = FALSE;
    fd->has_home_object = TRUE;

    fd->has_arguments_binding = FALSE;
    fd->has_this_binding = TRUE;
    fd->is_derived_class_constructor = FALSE;
    fd->new_target_allowed = TRUE;
    fd->super_call_allowed = FALSE;
    fd->super_allowed = fd->has_home_object;
    fd->arguments_allowed = FALSE;

    fd->func_kind = JS_FUNC_NORMAL;
    fd->func_type = JSParseFunctionEnum::JS_PARSE_FUNC_METHOD;
    fd->scope_count0 = fd->scope_count;
    return fd;
}

/* func_name must be JS_ATOM_NULL for JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT and
   JSParseFunctionEnum::JS_PARSE_FUNC_EXPR, JSParseFunctionEnum::JS_PARSE_FUNC_ARROW and JSParseFunctionEnum::JS_PARSE_FUNC_VAR */
static __exception int js_parse_function_decl2(JSParseState *s,
                                               JSParseFunctionEnum func_type,
                                               JSFunctionKindEnum func_kind,
                                               JSAtom func_name,
                                               const uint8_t *ptr,
                                               JSParseExportEnum export_flag,
                                               JSFunctionDef **pfd)
{
    JSContext *ctx = s->ctx;
    JSFunctionDef *fd = s->cur_func;
    BOOL is_expr;
    int func_idx, lexical_func_idx = -1;
    BOOL has_opt_arg;
    JSParsePos direct_start = {};
    JSParsePos direct_pstart = {};
    BOOL direct_has_pstart = FALSE;
    int direct_arg_scope = 0;
    int direct_scope0 = 0;
    BOOL create_func_var = FALSE;

    is_expr = (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT &&
               func_type != JSParseFunctionEnum::JS_PARSE_FUNC_VAR);

    if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT ||
        func_type == JSParseFunctionEnum::JS_PARSE_FUNC_VAR ||
        func_type == JSParseFunctionEnum::JS_PARSE_FUNC_EXPR) {
        if (func_kind == JS_FUNC_NORMAL &&
            token_is_pseudo_keyword(s, JS_ATOM_async) &&
            peek_token(s, TRUE) != '\n') {
            if (next_token(s))
                return -1;
            func_kind = JS_FUNC_ASYNC;
        }
        if (next_token(s))
            return -1;
        if (s->token.val == '*') {
            if (next_token(s))
                return -1;
            func_kind = (JSFunctionKindEnum)(func_kind | JS_FUNC_GENERATOR);
        }

        if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_EXPR) {
            /* in function expressions, the function name must be
               parsed in the function context */
            reparse_ident_token(s, func_kind);
        }
        
        if (s->token.val == TOK_IDENT) {
            if (s->token.u.ident.is_reserved)
                return js_parse_error_reserved_identifier(s);
            func_name = ctx->DupAtom(s->token.u.ident.atom);
            if (next_token(s)) {
                ctx->FreeAtom(func_name);
                return -1;
            }
        } else {
            if (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_EXPR &&
                export_flag != JSParseExportEnum::JS_PARSE_EXPORT_DEFAULT) {
                return js_parse_error(s, "function name expected");
            }
        }
    } else if (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW) {
        func_name = ctx->DupAtom(func_name);
    }

    if (!is_expr && (fd->js_mode & JS_MODE_TYPES) &&
        (s->token.val == '(' || s->token.val == '<')) {
        /* TypeScript overload signature 'function f(a: T): U;': erased */
        int r = js_signature_without_body(s);
        if (r > 0) {
            JSStaticType t;
            if (s->token.val == '<' && js_skip_type_params(s))
                r = -1;
            else if (js_skip_type_group(s, 0) ||
                     (s->token.val == ':' && js_parse_type(s, &t)) ||
                     js_parse_expect_semi(s))
                r = -1;
            ctx->FreeAtom(func_name);
            if (pfd)
                *pfd = NULL;
            return r < 0 ? -1 : 0;
        }
        if (r < 0) {
            ctx->FreeAtom(func_name);
            return -1;
        }
    }

    if (fd->is_eval && fd->eval_type == JS_EVAL_TYPE_MODULE &&
        (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT || func_type == JSParseFunctionEnum::JS_PARSE_FUNC_VAR)) {
        JSGlobalVar *hf;
        hf = find_global_var(fd, func_name);
        /* XXX: should check scope chain */
        if (hf && hf->scope_level == fd->scope_level) {
            js_parse_error(s, "invalid redefinition of global identifier in module code");
            ctx->FreeAtom(func_name);
            return -1;
        }
    }

    if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_VAR) {
        if (!(fd->js_mode & JS_MODE_STRICT)
        && func_kind == JS_FUNC_NORMAL
        &&  find_lexical_decl(ctx, fd, func_name, fd->scope_first, FALSE) < 0
        &&  !((func_idx = find_var(ctx, fd, func_name)) >= 0 && (func_idx & ARGUMENT_VAR_OFFSET))
        &&  !(func_name == JS_ATOM_arguments && fd->has_arguments_binding)) {
            create_func_var = TRUE;
        }
        /* Create the lexical name here so that the function closure
           contains it */
        if (fd->is_eval &&
            (fd->eval_type == JS_EVAL_TYPE_GLOBAL ||
             fd->eval_type == JS_EVAL_TYPE_MODULE) &&
            fd->scope_level == fd->body_scope) {
            /* avoid creating a lexical variable in the global
               scope. XXX: check annex B */
            JSGlobalVar *hf;
            hf = find_global_var(fd, func_name);
            /* XXX: should check scope chain */
            if (hf && hf->scope_level == fd->scope_level) {
                js_parse_error(s, "invalid redefinition of global identifier");
                ctx->FreeAtom(func_name);
                return -1;
            }
        } else {
            /* Always create a lexical name, fail if at the same scope as
               existing name */
            /* Lexical variable will be initialized upon entering scope */
            lexical_func_idx = define_var(s, fd, func_name,
                                          func_kind != JS_FUNC_NORMAL ?
                                          JSVarDefEnum::JS_VAR_DEF_NEW_FUNCTION_DECL :
                                          JSVarDefEnum::JS_VAR_DEF_FUNCTION_DECL);
            if (lexical_func_idx < 0) {
                ctx->FreeAtom(func_name);
                return -1;
            }
        }
    }

    fd = js_new_function_def(ctx, fd, FALSE, is_expr,
                             s->filename, ptr,
                             &s->get_line_col_cache);
    if (!fd) {
        ctx->FreeAtom(func_name);
        return -1;
    }
    if (pfd)
        *pfd = fd;
    s->cur_func = fd;
    fd->func_name = func_name;
    fd->annexb_var = create_func_var;
    fd->is_namespace = s->ns_pending;
    s->ns_pending = FALSE;
    /* XXX: test !fd->is_generator is always false */
    fd->has_prototype = (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT ||
                         func_type == JSParseFunctionEnum::JS_PARSE_FUNC_VAR ||
                         func_type == JSParseFunctionEnum::JS_PARSE_FUNC_EXPR) &&
                        func_kind == JS_FUNC_NORMAL;
    fd->has_home_object = (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_METHOD ||
                           func_type == JSParseFunctionEnum::JS_PARSE_FUNC_GETTER ||
                           func_type == JSParseFunctionEnum::JS_PARSE_FUNC_SETTER ||
                           func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR ||
                           func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR);
    fd->has_arguments_binding = (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW &&
                                 func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT);
    fd->has_this_binding = fd->has_arguments_binding;
    fd->is_derived_class_constructor = (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR);
    if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW) {
        fd->new_target_allowed = fd->parent->new_target_allowed;
        fd->super_call_allowed = fd->parent->super_call_allowed;
        fd->super_allowed = fd->parent->super_allowed;
        fd->arguments_allowed = fd->parent->arguments_allowed;
    } else if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT) {
        fd->new_target_allowed = TRUE; // although new.target === undefined
        fd->super_call_allowed = FALSE;
        fd->super_allowed = TRUE;
        fd->arguments_allowed = FALSE;
    } else {
        fd->new_target_allowed = TRUE;
        fd->super_call_allowed = fd->is_derived_class_constructor;
        fd->super_allowed = fd->has_home_object;
        fd->arguments_allowed = TRUE;
    }

    /* fd->in_function_body == FALSE prevents yield/await during the parsing
       of the arguments in generator/async functions. They are parsed as
       regular identifiers for other function kinds. */
    fd->func_kind = func_kind;
    fd->func_type = func_type;

    if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR ||
        func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR) {
        /* error if not invoked as a constructor */
        emit_op(s, OP_check_ctor);
    }

    if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR) {
        emit_class_field_init(s);
    }

    /* parse arguments */
    fd->has_simple_parameter_list = TRUE;
    fd->has_parameter_expressions = FALSE;
    has_opt_arg = FALSE;

    if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW) {
        /* reparse the potential arrow first parameter in the function context */
        reparse_ident_token(s, -1);
    }
    
    if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW && s->token.val == TOK_IDENT) {
        JSAtom name;
        if (s->token.u.ident.is_reserved) {
            js_parse_error_reserved_identifier(s);
            goto fail;
        }
        name = s->token.u.ident.atom;
        if (add_arg(ctx, fd, name) < 0)
            goto fail;
        fd->defined_arg_count = 1;
    } else if (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT) {
        if (s->token.val == '<' && (fd->js_mode & JS_MODE_TYPES)) {
            /* type parameters of a generic function: erased */
            if (js_skip_type_params(s))
                goto fail;
        }
        if (s->token.val == '(') {
            int skip_bits;
            /* if there is an '=' inside the parameter list, we
               consider there is a parameter expression inside */
            js_parse_skip_parens_token(s, &skip_bits, FALSE);
            if (skip_bits & SKIP_HAS_ASSIGNMENT)
                fd->has_parameter_expressions = TRUE;
            if (next_token(s))
                goto fail;
        } else {
            if (js_parse_expect(s, '('))
                goto fail;
        }
        js_parse_get_pos(s, &direct_pstart);
        direct_has_pstart = TRUE;

        if (fd->has_parameter_expressions) {
            fd->scope_level = -1; /* force no parent scope */
            if (push_scope(s) < 0)
                return -1;
            direct_arg_scope = fd->scope_level;
        }

        while (s->token.val != ')') {
            JSAtom name;
            BOOL rest = FALSE, is_param_prop = FALSE;
            int idx, has_initializer;

            if (fd->js_mode & JS_MODE_TYPES) {
                if (s->token.val == TOK_THIS) {
                    /* TypeScript 'this' parameter: erased */
                    JSStaticType t;
                    if (next_token(s))
                        goto fail;
                    if (s->token.val == ':' && js_parse_type(s, &t))
                        goto fail;
                    if (s->token.val == ')')
                        break;
                    if (js_parse_expect(s, ','))
                        goto fail;
                    continue;
                } else {
                    /* parameter property modifiers of a constructor */
                    const uint8_t *p0 = s->token.ptr;
                    int mflags = 0;
                    if (js_skip_member_modifiers(s, &mflags))
                        goto fail;
                    if (s->token.ptr != p0) {
                        if (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR &&
                            func_type != JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR) {
                            js_parse_error(s, "a parameter property is only allowed in a constructor");
                            goto fail;
                        }
                        is_param_prop = TRUE;
                    }
                }
            }
            if (s->token.val == TOK_ELLIPSIS) {
                if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_SETTER)
                    goto fail_accessor;
                fd->has_simple_parameter_list = FALSE;
                rest = TRUE;
                if (next_token(s))
                    goto fail;
            }
            if (s->token.val == '[' || s->token.val == '{') {
                if (is_param_prop) {
                    js_parse_error(s, "a parameter property cannot be a binding pattern");
                    goto fail;
                }
                fd->has_simple_parameter_list = FALSE;
                if (rest) {
                    emit_op(s, OP_rest);
                    emit_u16(s, fd->arg_count);
                } else {
                    /* unnamed arg for destructuring */
                    idx = add_arg(ctx, fd, JS_ATOM_NULL);
                    if (idx < 0)
                        goto fail;
                    emit_op(s, OP_get_arg);
                    emit_u16(s, idx);
                }
                has_initializer = js_parse_destructuring_element(s, fd->has_parameter_expressions ? TOK_LET : TOK_VAR, 1, TRUE, -1, TRUE, FALSE);
                if (has_initializer < 0)
                    goto fail;
                if (has_initializer || rest)
                    has_opt_arg = TRUE;
                if (!has_opt_arg)
                    fd->defined_arg_count++;
            } else if (s->token.val == TOK_IDENT) {
                if (s->token.u.ident.is_reserved) {
                    js_parse_error_reserved_identifier(s);
                    goto fail;
                }
                BOOL optional_arg = FALSE;
                name = s->token.u.ident.atom;
                if (fd->has_parameter_expressions) {
                    if (js_parse_check_duplicate_parameter(s, name))
                        goto fail;
                    if (define_var(s, fd, name, JSVarDefEnum::JS_VAR_DEF_LET) < 0)
                        goto fail;
                }
                /* XXX: could avoid allocating an argument if rest is true */
                idx = add_arg(ctx, fd, name);
                if (idx < 0)
                    goto fail;
                if (is_param_prop) {
                    if (rest) {
                        js_parse_error(s, "a parameter property cannot be a rest parameter");
                        goto fail;
                    }
                    fd->args[idx].is_param_prop = TRUE;
                    fd->has_param_props = TRUE;
                }
                if (next_token(s))
                    goto fail;
                if (s->token.val == '?' && !rest) {
                    /* optional parameter ("use types" is checked later): it can be
                       undefined, so its type is not checked */
                    optional_arg = TRUE;
                    fd->has_typed_args = TRUE;
                    if (next_token(s))
                        goto fail;
                }
                if (s->token.val == ':') {
                    /* type annotation (checked later: needs "use types") */
                    JSStaticType arg_type;
                    if (js_parse_type(s, &arg_type))
                        goto fail;
                    /* rest parameters and parameters after a default value keep
                       their annotation erased: it is not checked */
                    if (rest || fd->has_parameter_expressions || optional_arg)
                        arg_type = JSStaticType::JS_TYPE_NONE;
                    fd->args[idx].var_type = arg_type;
                    fd->has_typed_args = TRUE;
                }
                if (rest) {
                    emit_op(s, OP_rest);
                    emit_u16(s, idx);
                    if (fd->has_parameter_expressions) {
                        emit_op(s, OP_dup);
                        emit_op(s, OP_scope_put_var_init);
                        emit_atom(s, name);
                        emit_u16(s, fd->scope_level);
                    }
                    emit_op(s, OP_put_arg);
                    emit_u16(s, idx);
                    fd->has_simple_parameter_list = FALSE;
                    has_opt_arg = TRUE;
                } else if (s->token.val == '=') {
                    int label;

                    fd->has_simple_parameter_list = FALSE;
                    has_opt_arg = TRUE;

                    if (next_token(s))
                        goto fail;

                    label = new_label(s);
                    emit_op(s, OP_get_arg);
                    emit_u16(s, idx);
                    emit_op(s, OP_dup);
                    emit_op(s, OP_undefined);
                    emit_op(s, OP_strict_eq);
                    emit_goto(s, OP_if_false, label);
                    emit_op(s, OP_drop);
                    if (js_parse_assign_expr(s))
                        goto fail;
                    set_object_name(s, name);
                    emit_op(s, OP_dup);
                    emit_op(s, OP_put_arg);
                    emit_u16(s, idx);
                    emit_label(s, label);
                    emit_op(s, OP_scope_put_var_init);
                    emit_atom(s, name);
                    emit_u16(s, fd->scope_level);
                } else {
                    if (!has_opt_arg) {
                        fd->defined_arg_count++;
                    }
                    if (fd->has_parameter_expressions) {
                        /* copy the argument to the argument scope */
                        emit_op(s, OP_get_arg);
                        emit_u16(s, idx);
                        emit_op(s, OP_scope_put_var_init);
                        emit_atom(s, name);
                        emit_u16(s, fd->scope_level);
                    }
                }
            } else {
                js_parse_error(s, "missing formal parameter");
                goto fail;
            }
            if (rest && s->token.val != ')') {
                js_parse_expect(s, ')');
                goto fail;
            }
            if (s->token.val == ')')
                break;
            if (js_parse_expect(s, ','))
                goto fail;
        }
        if ((func_type == JSParseFunctionEnum::JS_PARSE_FUNC_GETTER && fd->arg_count != 0) ||
            (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_SETTER && fd->arg_count != 1)) {
        fail_accessor:
            js_parse_error(s, "invalid number of arguments for getter or setter");
            goto fail;
        }
    }

    if (fd->has_parameter_expressions) {
        int idx;

        /* Copy the variables in the argument scope to the variable
           scope (see FunctionDeclarationInstantiation() in spec). The
           normal arguments are already present, so no need to copy
           them. */
        idx = fd->scopes[fd->scope_level].first;
        while (idx >= 0) {
            JSVarDef *vd = &fd->vars[idx];
            if (vd->scope_level != fd->scope_level)
                break;
            if (find_var(ctx, fd, vd->var_name) < 0) {
                if (add_var(ctx, fd, vd->var_name) < 0)
                    goto fail;
                vd = &fd->vars[idx]; /* fd->vars may have been reallocated */
                emit_op(s, OP_scope_get_var);
                emit_atom(s, vd->var_name);
                emit_u16(s, fd->scope_level);
                emit_op(s, OP_scope_put_var);
                emit_atom(s, vd->var_name);
                emit_u16(s, 0);
            }
            idx = vd->scope_next;
        }

        /* the argument scope has no parent, hence we don't use pop_scope(s) */
        emit_op(s, OP_leave_scope);
        emit_u16(s, fd->scope_level);

        /* set the variable scope as the current scope */
        fd->scope_level = 0;
        fd->scope_first = fd->scopes[fd->scope_level].first;
    }

    if (fd->has_param_props && func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR)
        emit_param_props(s);

    if (next_token(s))
        goto fail;

    if (s->token.val == ':' &&
        (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW || (fd->js_mode & JS_MODE_TYPES))) {
        /* return type annotation (checked later: needs "use types"). The
           return type of generator and async functions is not checked. */
        JSStaticType ret_type;
        if (js_parse_type(s, &ret_type))
            goto fail;
        if (func_kind == JS_FUNC_NORMAL)
            fd->ret_type = ret_type;
    }

    /* generator function: yield after the parameters are evaluated */
    if (func_kind == JS_FUNC_GENERATOR ||
        func_kind == JS_FUNC_ASYNC_GENERATOR)
        emit_op(s, OP_initial_yield);

    /* in generators, yield expression is forbidden during the parsing
       of the arguments */
    fd->in_function_body = TRUE;
    if (push_scope(s) < 0)  /* enter body scope */
        goto fail;
    fd->body_scope = fd->scope_level;

    if (s->token.val == TOK_ARROW && func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW) {
        if (next_token(s))
            goto fail;

        if (s->token.val != '{') {
            if (js_parse_function_check_names(s, fd, func_name))
                goto fail;
            if (js_parse_typed_prologue(s, fd))
                goto fail;

            js_parse_get_pos(s, &direct_start);
            direct_scope0 = fd->scope_count;
            if (js_parse_assign_expr(s))
                goto fail;
            if (js_direct_function(s, fd, &direct_start, direct_scope0,
                                   direct_has_pstart ? &direct_pstart : NULL, direct_arg_scope, TRUE) < 0)
                goto fail;

            if (fd->ret_type != JSStaticType::JS_TYPE_NONE)
                tp_put_check(&fd->byte_code, fd->ret_type);
            if (func_kind != JS_FUNC_NORMAL)
                emit_op(s, OP_return_async);
            else
                emit_op(s, OP_return);

            if (!fd->strip_source) {
                /* save the function source code */
                /* the end of the function source code is after the last
                   token of the function source stored into s->last_ptr */
                fd->source_len = s->last_ptr - ptr;
                fd->source = ctx->Strdup(CString((const char *)ptr, fd->source_len));
                if (!fd->source)
                    goto fail;
            }
            goto done;
        }
    }

    if (fd->is_namespace && s->token.val == '.') {
        /* 'namespace A.B { }': B is an exported namespace inside A */
        if (next_token(s))
            goto fail;
        js_parse_get_pos(s, &direct_start);
        direct_scope0 = fd->scope_count;
        if (js_parse_namespace_decl(s, TRUE))
            goto fail;
        fd->ns_dotted = TRUE;
        if (js_direct_function(s, fd, &direct_start, direct_scope0, NULL, 0, FALSE) < 0)
            goto fail;
        goto namespace_dotted;
    }
    if (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT) {
        if (js_parse_expect(s, '{'))
            goto fail;
    }

    if (js_parse_directives(s))
        goto fail;

    /* in strict_mode, check function and argument names */
    if (js_parse_function_check_names(s, fd, func_name))
        goto fail;
    if (js_parse_typed_prologue(s, fd))
        goto fail;

    {
        BlockEnv using_be;
        
        js_parse_get_pos(s, &direct_start);
        direct_scope0 = fd->scope_count;
        /* new BlockEnv for potential 'using' declarations */
        push_break_entry(s->cur_func, &using_be,
                         JS_ATOM_NULL, -1, -1, 0);
        while (s->token.val != '}') {
            if (js_parse_source_element(s))
                goto fail;
        }
        pop_break_entry(s);
    }
    
    if (!fd->strip_source) {
        /* save the function source code */
        fd->source_len = s->buf_ptr - ptr;
        fd->source = ctx->Strdup(CString((const char *)ptr, fd->source_len));
        if (!fd->source)
            goto fail;
    }

    if (js_direct_function(s, fd, &direct_start, direct_scope0,
                           direct_has_pstart ? &direct_pstart : NULL, direct_arg_scope, FALSE) < 0)
        goto fail;

    if (next_token(s)) {
        /* consume the '}' */
        goto fail;
    }
 namespace_dotted:

    /* in case there is no return, add one */
    if (js_is_live_code(s)) {
        emit_return(s, FALSE);
    }
 done:
    s->cur_func = fd->parent;

    /* Reparse identifiers after the function is terminated so that
       the token is parsed in the englobing function. It could be done
       by just using next_token() here for normal functions, but it is
       necessary for arrow functions with an expression body. */
    reparse_ident_token(s, -1);
    fd->end_ptr = s->token.ptr;
    fd->end_got_lf = s->got_lf;

    /* create the function object */
    {
        int idx;
        JSAtom func_name = fd->func_name;

        /* the real object will be set at the end of the compilation */
        idx = cpool_add(s, JS_NULL);
        fd->parent_cpool_idx = idx;

        if (is_expr) {
            /* for constructors, no code needs to be generated here */
            if (func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR &&
                func_type != JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR) {
                /* OP_fclosure creates the function object from the bytecode
                   and adds the scope information */
                emit_op(s, OP_fclosure);
                emit_u32(s, idx);
                if (func_name == JS_ATOM_NULL) {
                    emit_op(s, OP_set_name);
                    emit_u32(s, JS_ATOM_NULL);
                }
            }
        } else if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_VAR) {
            emit_op(s, OP_fclosure);
            emit_u32(s, idx);
            if (create_func_var) {
                if (s->cur_func->is_global_var) {
                    JSGlobalVar *hf;
                    /* the global variable must be defined at the start of the
                       function */
                    hf = add_global_var(ctx, s->cur_func, func_name);
                    if (!hf)
                        goto fail;
                    /* it is considered as defined at the top level
                       (needed for annex B.3.3.4 and B.3.3.5
                       checks) */
                    hf->scope_level = 0;
                    hf->force_init = ((s->cur_func->js_mode & JS_MODE_STRICT) != 0);
                    /* store directly into global var, bypass lexical scope */
                    emit_op(s, OP_dup);
                    emit_op(s, OP_scope_put_var);
                    emit_atom(s, func_name);
                    emit_u16(s, 0);
                } else {
                    /* do not call define_var to bypass lexical scope check */
                    func_idx = find_var(ctx, s->cur_func, func_name);
                    if (func_idx < 0) {
                        func_idx = add_var(ctx, s->cur_func, func_name);
                        if (func_idx < 0)
                            goto fail;
                    }
                    /* store directly into local var, bypass lexical catch scope */
                    emit_op(s, OP_dup);
                    emit_op(s, OP_scope_put_var);
                    emit_atom(s, func_name);
                    emit_u16(s, 0);
                }
            }
            if (lexical_func_idx >= 0) {
                /* lexical variable will be initialized upon entering scope */
                s->cur_func->vars[lexical_func_idx].func_pool_idx = idx;
                emit_op(s, OP_drop);
            } else {
                /* store function object into its lexical name */
                /* XXX: could use OP_put_loc directly */
                emit_op(s, OP_scope_put_var_init);
                emit_atom(s, func_name);
                emit_u16(s, s->cur_func->scope_level);
            }
        } else {
            if (!s->cur_func->is_global_var) {
                int var_idx = define_var(s, s->cur_func, func_name, JSVarDefEnum::JS_VAR_DEF_VAR);

                if (var_idx < 0)
                    goto fail;
                /* the variable will be assigned at the top of the function */
                if (var_idx & ARGUMENT_VAR_OFFSET) {
                    s->cur_func->args[var_idx - ARGUMENT_VAR_OFFSET].func_pool_idx = idx;
                } else {
                    s->cur_func->vars[var_idx].func_pool_idx = idx;
                    if (s->cur_func->js_mode & JS_MODE_TYPES) {
                        /* a typed function declaration cannot be reassigned, so
                           its signature is known where it is called */
                        s->cur_func->vars[var_idx].sig = tp_pack_sig(fd);
                        if (s->cur_func->vars[var_idx].sig)
                            s->cur_func->vars[var_idx].is_const = 1;
                    }
                }
            } else {
                JSAtom func_var_name;
                JSGlobalVar *hf;
                if (func_name == JS_ATOM_NULL)
                    func_var_name = JS_ATOM__default_; /* export default */
                else
                    func_var_name = func_name;
                /* the variable will be assigned at the top of the function */
                hf = add_global_var(ctx, s->cur_func, func_var_name);
                if (!hf)
                    goto fail;
                hf->cpool_idx = idx;
                if ((s->cur_func->js_mode & JS_MODE_TYPES) && !s->cur_func->module &&
                    func_name != JS_ATOM_NULL) {
                    /* A typed global function is a lexical constant of the
                       script, so it cannot be reassigned nor replaced and its
                       signature is known where it is called. */
                    uint64_t sig = tp_pack_sig(fd);
                    if (sig) {
                        JSFunctionDef *sf = s->cur_func;
                        JSAtom *names = (JSAtom *)ctx->Realloc(sf->gsig_name, (sf->gsig_count + 1) * sizeof(names[0]));
                        if (!names)
                            goto fail;
                        sf->gsig_name = names;
                        uint64_t *sigs = (uint64_t *)ctx->Realloc(sf->gsig, (sf->gsig_count + 1) * sizeof(sigs[0]));
                        if (!sigs)
                            goto fail;
                        sf->gsig = sigs;
                        sf->gsig_name[sf->gsig_count] = ctx->DupAtom(func_name);
                        sf->gsig[sf->gsig_count++] = sig;
                        hf->is_lexical = 1;
                        hf->is_const = 1;
                    }
                }
                if (export_flag != JSParseExportEnum::JS_PARSE_EXPORT_NONE) {
                    if (!add_export_entry(s, s->cur_func->module, func_var_name,
                                          export_flag == JSParseExportEnum::JS_PARSE_EXPORT_NAMED ? func_var_name : JS_ATOM_default, JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL))
                        goto fail;
                }
            }
        }
    }
    return 0;
 fail:
    s->cur_func = fd->parent;
    js_free_function_def(ctx, fd);
    if (pfd)
        *pfd = NULL;
    return -1;
}

static __exception int js_parse_function_decl(JSParseState *s,
                                              JSParseFunctionEnum func_type,
                                              JSFunctionKindEnum func_kind,
                                              JSAtom func_name,
                                              const uint8_t *ptr)
{
    return js_parse_function_decl2(s, func_type, func_kind, func_name, ptr,
                                   JSParseExportEnum::JS_PARSE_EXPORT_NONE, NULL);
}

static __exception int js_parse_program(JSParseState *s)
{
    JSFunctionDef *fd = s->cur_func;
    BlockEnv using_be;
    JSParsePos direct_start = {};
    int idx, direct_scope0;

    if (next_token(s))
        return -1;

    if (js_parse_directives(s))
        return -1;

    fd->is_global_var = (fd->eval_type == JS_EVAL_TYPE_GLOBAL) ||
        (fd->eval_type == JS_EVAL_TYPE_MODULE) ||
        !(fd->js_mode & JS_MODE_STRICT);

    if (!s->is_module) {
        /* hidden variable for the return value */
        fd->eval_ret_idx = idx = add_var(s->ctx, fd, JS_ATOM__ret_);
        if (idx < 0)
            return -1;
    }

    /* new BlockEnv for potential 'using' declarations */
    push_break_entry(s->cur_func, &using_be,
                     JS_ATOM_NULL, -1, -1, 0);
    js_parse_get_pos(s, &direct_start);
    direct_scope0 = fd->scope_count;
    while (s->token.val != TOK_EOF) {
        if (js_parse_source_element(s))
            return -1;
    }
    if (js_direct_function(s, fd, &direct_start, direct_scope0, NULL, 0, false) < 0)
        return -1;

    pop_break_entry(s);
    
    if (!s->is_module) {
        /* return the value of the hidden variable eval_ret_idx  */
        if (fd->func_kind == JS_FUNC_ASYNC) {
            /* wrap the return value in an object so that promises can
               be safely returned */
            emit_op(s, OP_object);
            emit_op(s, OP_dup);

            emit_op(s, OP_get_loc);
            emit_u16(s, fd->eval_ret_idx);

            emit_op(s, OP_put_field);
            emit_atom(s, JS_ATOM_value);
        } else {
            emit_op(s, OP_get_loc);
            emit_u16(s, fd->eval_ret_idx);
        }
        emit_return(s, TRUE);
    } else {
        emit_return(s, FALSE);
    }

    return 0;
}

static void js_parse_init(JSContext *ctx, JSParseState *s,
                          const char *input, size_t input_len,
                          const char *filename)
{
    memset(s, 0, sizeof(*s));
    s->ctx = ctx;
    s->filename = filename;
    s->buf_start = s->buf_ptr = (const uint8_t *)input;
    s->buf_end = s->buf_ptr + input_len;
    s->token.val = ' ';
    s->token.ptr = s->buf_ptr;

    s->get_line_col_cache.ptr = s->buf_start;
    s->get_line_col_cache.buf_start = s->buf_start;
    s->get_line_col_cache.line_num = 0;
    s->get_line_col_cache.col_num = 0;
}

static JSValue JS_EvalFunctionInternal(JSContext *ctx, JSValue fun_obj,
                                       JSValueConst this_obj,
                                       JSVarRef **var_refs, JSStackFrame *sf)
{
    JSValue ret_val;
    uint32_t tag;

    tag = fun_obj.tag();
    if (tag == JS_TAG_FUNCTION_BYTECODE) {
        fun_obj = js_closure(ctx, fun_obj, var_refs, sf, TRUE);
        if (JS_IsException(fun_obj))
            return JS_EXCEPTION;
        ret_val = JS_CallFree(ctx, fun_obj, this_obj, 0, NULL);
    } else if (tag == JS_TAG_MODULE) {
        JSModuleDef *m;
        m = (JSModuleDef *)fun_obj.as_ptr();
        /* the module refcount should be >= 2 */
        ctx->FreeValue(fun_obj);
        if (js_create_module_function(ctx, m) < 0)
            goto fail;
        if (js_link_module(ctx, m) < 0)
            goto fail;
        ret_val = js_evaluate_module(ctx, m);
        if (JS_IsException(ret_val)) {
        fail:
            return JS_EXCEPTION;
        }
    } else {
        ctx->FreeValue(fun_obj);
        ret_val = ctx->ThrowTypeError("bytecode function expected");
    }
    return ret_val;
}

JSValue JSContext::EvalFunction(JSValue fun_obj)
{
    JSContext *ctx = this;
    return JS_EvalFunctionInternal(ctx, fun_obj, ctx->global_obj, NULL, NULL);
}

/* 'input' must be zero terminated i.e. input[input_len] = '\0'. */
JSValue __JS_EvalInternal(JSContext *ctx, JSValueConst this_obj,
                                 const char *input, size_t input_len,
                                 const char *filename, int flags, int scope_idx)
{
    JSParseState s1, *s = &s1;
    int err, js_mode, eval_type;
    JSValue fun_obj, ret_val;
    JSStackFrame *sf;
    JSVarRef **var_refs;
    JSFunctionBytecode *b;
    JSFunctionDef *fd;
    JSModuleDef *m;

    js_parse_init(ctx, s, input, input_len, filename);
    skip_shebang(&s->buf_ptr, s->buf_end);

    eval_type = flags & JS_EVAL_TYPE_MASK;
    m = NULL;
    if (eval_type == JS_EVAL_TYPE_DIRECT) {
        JSObject *p;
        sf = ctx->rt->current_stack_frame;
        assert(sf != NULL);
        assert(sf->cur_func.tag() == JS_TAG_OBJECT);
        p = JS_VALUE_GET_OBJ(sf->cur_func);
        assert(js_class_has_bytecode(p->class_id));
        b = p->u.func.function_bytecode;
        var_refs = p->u.func.var_refs;
        js_mode = b->js_mode;
    } else {
        sf = NULL;
        b = NULL;
        var_refs = NULL;
        js_mode = 0;
        if (flags & JS_EVAL_FLAG_STRICT)
            js_mode |= JS_MODE_STRICT;
        if (eval_type == JS_EVAL_TYPE_MODULE) {
            JSAtom module_name = ctx->NewAtom(CString::FromNul(filename, CSTRING_MAX_LEN));
            if (module_name == JS_ATOM_NULL)
                return JS_EXCEPTION;
            m = js_new_module_def(ctx, module_name);
            if (!m)
                return JS_EXCEPTION;
            js_mode |= JS_MODE_STRICT;
        }
    }
    fd = js_new_function_def(ctx, NULL, TRUE, FALSE, filename,
                             s->buf_start, &s->get_line_col_cache);
    if (!fd)
        goto fail1;
    s->cur_func = fd;
    fd->eval_type = eval_type;
    fd->has_this_binding = (eval_type != JS_EVAL_TYPE_DIRECT);
    if (eval_type == JS_EVAL_TYPE_DIRECT) {
        fd->new_target_allowed = b->new_target_allowed;
        fd->super_call_allowed = b->super_call_allowed;
        fd->super_allowed = b->super_allowed;
        fd->arguments_allowed = b->arguments_allowed;
    } else {
        fd->new_target_allowed = FALSE;
        fd->super_call_allowed = FALSE;
        fd->super_allowed = FALSE;
        fd->arguments_allowed = TRUE;
    }
    fd->js_mode = js_mode;
    fd->func_name = ctx->DupAtom(JS_ATOM__eval_);
    if (b) {
        if (add_closure_variables(ctx, fd, b, scope_idx))
            goto fail;
    }
    fd->module = m;
    if (m != NULL || (flags & JS_EVAL_FLAG_ASYNC)) {
        fd->in_function_body = TRUE;
        fd->func_kind = JS_FUNC_ASYNC;
    }
    s->is_module = (m != NULL);
    s->allow_html_comments = !s->is_module;

    if (push_scope(s) < 0) /* body scope */
        goto fail;
    fd->body_scope = fd->scope_level;

    err = js_parse_program(s);
    js_free_type_aliases(s);
    if (err) {
    fail:
        free_token(s, &s->token);
        js_free_function_def(ctx, fd);
        goto fail1;
    }

    if (m != NULL)
        m->has_tla = fd->has_await;

    /* create the function object and all the enclosed functions */
    fun_obj = js_create_function(ctx, fd);
    if (JS_IsException(fun_obj))
        goto fail1;
    /* Could add a flag to avoid resolution if necessary */
    if (m) {
        m->func_obj = fun_obj;
        if (js_resolve_module(ctx, m) < 0)
            goto fail1;
        fun_obj = JS_NewModuleValue(ctx, m);
    }
    if (flags & JS_EVAL_FLAG_COMPILE_ONLY) {
        ret_val = fun_obj;
    } else {
        ret_val = JS_EvalFunctionInternal(ctx, fun_obj, this_obj, var_refs, sf);
    }
    return ret_val;
 fail1:
    /* XXX: should free all the unresolved dependencies */
    if (m)
        ctx->FreeValue(JS_MKPTR(JS_TAG_MODULE, m));
    return JS_EXCEPTION;
}

/* the indirection is needed to make 'eval' optional */
static JSValue JS_EvalInternal(JSContext *ctx, JSValueConst this_obj,
                               const char *input, size_t input_len,
                               const char *filename, int flags, int scope_idx)
{
    BOOL backtrace_barrier = ((flags & JS_EVAL_FLAG_BACKTRACE_BARRIER) != 0);
    int saved_js_mode = 0;
    JSValue ret;
    
    if (unlikely(!ctx->eval_internal)) {
        return ctx->ThrowTypeError("eval is not supported");
    }
    if (backtrace_barrier && ctx->rt->current_stack_frame) {
        saved_js_mode = ctx->rt->current_stack_frame->js_mode;
        ctx->rt->current_stack_frame->js_mode |= JS_MODE_BACKTRACE_BARRIER;
    }
    ret = ctx->eval_internal(ctx, this_obj, input, input_len, filename,
                             flags, scope_idx);
    if (backtrace_barrier && ctx->rt->current_stack_frame)
        ctx->rt->current_stack_frame->js_mode = saved_js_mode;
    return ret;
}

JSValue JS_EvalObject(JSContext *ctx, JSValueConst this_obj,
                             JSValueConst val, int flags, int scope_idx)
{
    JSValue ret;
    const char *str;
    size_t len;

    if (!JS_IsString(val))
        return ctx->DupValue(val);
    str = ctx->ToCStringLen(&len, val);
    if (!str)
        return JS_EXCEPTION;
    ret = JS_EvalInternal(ctx, this_obj, str, len, "<input>", flags, scope_idx);
    ctx->FreeCString(str);
    return ret;
}

JSValue JSContext::EvalThis(JSValueConst this_obj, const char *input, size_t input_len, const char *filename, int eval_flags)
{
    JSContext *ctx = this;
    int eval_type = eval_flags & JS_EVAL_TYPE_MASK;
    JSValue ret;

    assert(eval_type == JS_EVAL_TYPE_GLOBAL ||
           eval_type == JS_EVAL_TYPE_MODULE);
    ret = JS_EvalInternal(ctx, this_obj, input, input_len, filename,
                          eval_flags, -1);
    return ret;
}

JSValue JSContext::Eval(const char *input, size_t input_len, const char *filename, int eval_flags)
{
    JSContext *ctx = this;
    return ctx->EvalThis(ctx->global_obj, input, input_len, filename,
                       eval_flags);
}

int JSContext::ResolveModule(JSValueConst obj)
{
    JSContext *ctx = this;
    if (obj.tag() == JS_TAG_MODULE) {
        JSModuleDef *m = (JSModuleDef *)obj.as_ptr();
        if (js_resolve_module(ctx, m) < 0) {
            js_free_modules(ctx, JSFreeModuleEnum::JS_FREE_MODULE_NOT_RESOLVED);
            return -1;
        }
    }
    return 0;
}
