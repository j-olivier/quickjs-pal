/*
 * QuickJS Javascript Engine
 *
 * function definitions
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

static JSFunctionDef *js_new_function_def(JSContext *ctx,
                                          JSFunctionDef *parent,
                                          BOOL is_eval,
                                          BOOL is_func_expr,
                                          const char *filename,
                                          const uint8_t *source_ptr,
                                          GetLineColCache *get_line_col_cache)
{
    JSFunctionDef *fd;

    fd = (JSFunctionDef *)ctx->Mallocz(sizeof(*fd));
    if (!fd)
        return NULL;

    fd->ctx = ctx;
    init_list_head(&fd->child_list);

    /* insert in parent list */
    fd->parent = parent;
    fd->parent_cpool_idx = -1;
    if (parent) {
        list_add_tail(&fd->link, &parent->child_list);
        fd->js_mode = parent->js_mode;
        fd->parent_scope_level = parent->scope_level;
    }
    fd->strip_debug = ((ctx->rt->strip_flags & JS_STRIP_DEBUG) != 0);
    fd->strip_source = ((ctx->rt->strip_flags & (JS_STRIP_DEBUG | JS_STRIP_SOURCE)) != 0);

    fd->is_eval = is_eval;
    fd->is_func_expr = is_func_expr;
    js_dbuf_bytecode_init(ctx, &fd->byte_code);
    fd->last_opcode_pos = -1;
    fd->func_name = JS_ATOM_NULL;
    fd->var_object_idx = -1;
    fd->arg_var_object_idx = -1;
    fd->arguments_var_idx = -1;
    fd->arguments_arg_idx = -1;
    fd->func_var_idx = -1;
    fd->eval_ret_idx = -1;
    fd->this_var_idx = -1;
    fd->new_target_var_idx = -1;
    fd->this_active_func_var_idx = -1;
    fd->home_object_var_idx = -1;

    /* XXX: should distinguish arg, var and var object and body scopes */
    fd->scopes = fd->def_scope_array;
    fd->scope_size = countof(fd->def_scope_array);
    fd->scope_count = 1;
    fd->scopes[0].first = -1;
    fd->scopes[0].parent = -1;
    fd->scope_level = 0;  /* 0: var/arg scope */
    fd->scope_first = -1;
    fd->body_scope = -1;

    fd->filename = ctx->NewAtom(CString::FromNul(filename, CSTRING_MAX_LEN));
    fd->source_pos = source_ptr - get_line_col_cache->buf_start;
    fd->get_line_col_cache = get_line_col_cache;
    
    js_dbuf_init(ctx, &fd->pc2line);
    //fd->pc2line_last_line_num = line_num;
    //fd->pc2line_last_pc = 0;
    fd->last_opcode_source_ptr = source_ptr;
    return fd;
}

static void free_bytecode_atoms(JSRuntime *rt,
                                ByteSpan bc,
                                BOOL use_short_opcodes)
{
    size_t pos, len;
    int op;
    JSAtom atom;
    const JSOpCode *oi;

    pos = 0;
    while (pos < bc.size()) {
        op = bc[pos];
        if (use_short_opcodes)
            oi = &short_opcode_info(op);
        else
            oi = &opcode_info[op];

        len = oi->size;
        switch(oi->fmt) {
        case OP_FMT_atom:
        case OP_FMT_atom_u8:
        case OP_FMT_atom_u16:
        case OP_FMT_atom_label_u8:
        case OP_FMT_atom_label_u16:
            if ((pos + 1 + 4) > bc.size())
                break; /* may happen if there is not enough memory when emiting bytecode */
            atom = span_get_u32(bc, pos + 1);
            rt->FreeAtom(atom);
            break;
        default:
            break;
        }
        pos += len;
    }
}

static void js_codegen_free(JSContext *ctx, struct JSCodegen *D, bool keep_atoms);

static void js_free_function_def(JSContext *ctx, JSFunctionDef *fd)
{
    int i;
    struct list_head *el, *el1;

    js_codegen_free(ctx, fd->codegen, false);
    fd->codegen = NULL;

    /* free the child functions */
    list_for_each_safe(el, el1, &fd->child_list) {
        JSFunctionDef *fd1;
        fd1 = list_entry(el, JSFunctionDef, link);
        js_free_function_def(ctx, fd1);
    }

    free_bytecode_atoms(ctx->rt, ByteSpan(fd->byte_code.buf, fd->byte_code.size),
                        fd->use_short_opcodes);
    dbuf_free(&fd->byte_code);
    for(i = 0; i < fd->field_mark_count; i++)
    {
        ctx->FreeAtom(fd->field_marks[i].var_name);
        ctx->FreeAtom(fd->field_marks[i].name);
    }
    ctx->Free(fd->field_marks);
    for (int i = 0; i < fd->hid_count; i++)
        ctx->FreeAtom(fd->hid[i]);
    ctx->Free(fd->hid);
    ctx->Free(fd->ns_ranges);
    ctx->Free(fd->jump_slots);
    ctx->Free(fd->label_slots);
    ctx->Free(fd->line_number_slots);

    for(i = 0; i < fd->cpool_count; i++) {
        ctx->FreeValue(fd->cpool[i]);
    }
    ctx->Free(fd->cpool);

    ctx->FreeAtom(fd->func_name);

    for(i = 0; i < fd->var_count; i++) {
        ctx->FreeAtom(fd->vars[i].var_name);
    }
    ctx->Free(fd->vars);
    for(i = 0; i < fd->arg_count; i++) {
        ctx->FreeAtom(fd->args[i].var_name);
    }
    ctx->Free(fd->args);

    for(i = 0; i < fd->global_var_count; i++) {
        ctx->FreeAtom(fd->global_vars[i].var_name);
    }
    ctx->Free(fd->global_vars);
    for(i = 0; i < fd->gsig_count; i++)
        ctx->FreeAtom(fd->gsig_name[i]);
    ctx->Free(fd->gsig_name);
    ctx->Free(fd->gsig);

    for(i = 0; i < fd->closure_var_count; i++) {
        JSClosureVar *cv = &fd->closure_var[i];
        ctx->FreeAtom(cv->var_name);
    }
    ctx->Free(fd->closure_var);

    if (fd->scopes != fd->def_scope_array)
        ctx->Free(fd->scopes);

    ctx->FreeAtom(fd->filename);
    dbuf_free(&fd->pc2line);

    ctx->Free(fd->source);

    if (fd->parent) {
        /* remove in parent list */
        list_del(&fd->link);
    }
    ctx->Free(fd);
}

