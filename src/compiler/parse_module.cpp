/*
 * QuickJS Javascript Engine
 *
 * import and export parser
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

#define MOD_TYPES(s) (((s)->cur_func->js_mode & JS_MODE_TYPES) != 0)

/* a type-only import or export ("use types" mode): skipped up to its module
   specifier or its closing brace. The current token is the one after 'type'. */
static __exception int js_skip_type_only_module_clause(JSParseState *s)
{
    for (;;) {
        int tok = s->token.val;
        if (tok == TOK_EOF)
            return js_parse_error(s, "unexpected end of input");
        if (tok == TOK_STRING) {
            if (next_token(s))
                return -1;
            if (s->token.val == TOK_WITH) {
                JSValue attributes = js_parse_with_clause(s);
                if (JS_IsException(attributes))
                    return -1;
                s->ctx->FreeValue(attributes);
            }
            break;
        }
        if (tok == '{') {
            int depth = 0;
            do {
                if (s->token.val == '{')
                    depth++;
                else if (s->token.val == '}')
                    depth--;
                else if (s->token.val == TOK_EOF)
                    return js_parse_error(s, "unexpected end of input");
                if (next_token(s))
                    return -1;
            } while (depth > 0);
            if (!token_is_pseudo_keyword(s, JS_ATOM_from))
                break;
            continue;
        }
        if (tok == ';')
            break;
        if (next_token(s))
            return -1;
    }
    return js_parse_expect_semi(s);
}

/* in an import or export list: skip a 'type' modifier before a specifier */
static __exception int js_skip_specifier_type_modifier(JSParseState *s, BOOL *ptype_only)
{
    JSParsePos pos;
    *ptype_only = FALSE;
    if (!MOD_TYPES(s) || !token_is_pseudo_keyword(s, JS_ATOM_type))
        return 0;
    js_parse_get_pos(s, &pos);
    if (next_token(s))
        return -1;
    if ((s->token.val == TOK_IDENT && !token_is_pseudo_keyword(s, JS_ATOM_as)) ||
        s->token.val == TOK_STRING) {
        *ptype_only = TRUE;
        return 0;
    }
    return js_parse_seek_token(s, &pos);
}

static __exception int js_parse_export(JSParseState *s)
{
    JSContext *ctx = s->ctx;
    JSModuleDef *m = s->cur_func->module;
    JSAtom local_name, export_name;
    int first_export, idx, i, tok;
    BOOL has_string_binding;
    JSExportEntry *me;

    if (next_token(s))
        return -1;

    if (MOD_TYPES(s) && s->token.val == '@') {
        if (js_parse_decorators(s))
            return -1;
        if (s->token.val != TOK_CLASS)
            return js_parse_error(s, "a decorator must be followed by a class");
    }
    tok = s->token.val;
    if (MOD_TYPES(s) && tok == TOK_IDENT) {
        JSAtom a = s->token.u.ident.atom;
        int nt = peek_token(s, TRUE);
        if (a == JS_ATOM_declare && nt != '=')
            return js_parse_declare(s);
        if (a == JS_ATOM_as && nt == TOK_IDENT) {
            /* 'export as namespace Name;' declares a UMD global: type information only */
            if (next_token(s))
                return -1;
            if (s->token.u.ident.atom != JS_ATOM_namespace || peek_token(s, TRUE) != TOK_IDENT)
                return js_parse_error(s, "'namespace' expected");
            if (next_token(s) || next_token(s))
                return -1;
            return js_parse_expect_semi(s);
        }
        if (a == JS_ATOM_abstract && nt == TOK_IDENT) {
            if (next_token(s))
                return -1;
            if (s->token.val != TOK_CLASS)
                return js_parse_error(s, "'class' expected after 'abstract'");
            return js_parse_class(s, FALSE, JSParseExportEnum::JS_PARSE_EXPORT_NAMED);
        }
        if (a == JS_ATOM_type && (nt == '{' || nt == '*')) {
            if (next_token(s))
                return -1;
            return js_skip_type_only_module_clause(s);
        }
        if (a == JS_ATOM_namespace && nt == TOK_IDENT) {
            JSAtom nm;
            if (next_token(s))
                return -1;
            nm = ctx->DupAtom(s->token.u.ident.atom);
            if (js_parse_namespace_decl(s, FALSE)) {
                ctx->FreeAtom(nm);
                return -1;
            }
            me = add_export_entry(s, m, nm, nm, JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL);
            ctx->FreeAtom(nm);
            return me ? 0 : -1;
        }
    }
    if ((s->cur_func->js_mode & JS_MODE_TYPES) &&
        (tok == TOK_INTERFACE ||
         (tok == TOK_IDENT && peek_token(s, TRUE) == TOK_IDENT &&
          (s->token.u.ident.atom == JS_ATOM_type ||
           s->token.u.ident.atom == JS_ATOM_interface)))) {
        /* 'export type' and 'export interface' only exist for the type system */
        if (tok == TOK_INTERFACE || s->token.u.ident.atom == JS_ATOM_interface)
            return js_parse_interface_decl(s);
        return js_parse_type_alias_decl(s);
    }
    if ((s->cur_func->js_mode & JS_MODE_TYPES) &&
        (tok == TOK_ENUM ||
         (tok == TOK_CONST && peek_token(s, FALSE) == TOK_ENUM))) {
        if (tok == TOK_CONST && next_token(s))
            return -1;
        return js_parse_enum_decl(s, TRUE);
    }
    if (tok == TOK_CLASS) {
        return js_parse_class(s, FALSE, JSParseExportEnum::JS_PARSE_EXPORT_NAMED);
    } else if (tok == TOK_FUNCTION ||
               (token_is_pseudo_keyword(s, JS_ATOM_async) &&
                peek_token(s, TRUE) == TOK_FUNCTION)) {
        return js_parse_function_decl2(s, JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT,
                                       JS_FUNC_NORMAL, JS_ATOM_NULL,
                                       s->token.ptr,
                                       JSParseExportEnum::JS_PARSE_EXPORT_NAMED, NULL);
    }

    if (next_token(s))
        return -1;

    switch(tok) {
    case '{':
        first_export = m->export_entries_count;
        has_string_binding = FALSE;
        while (s->token.val != '}') {
            BOOL type_only;
            if (js_skip_specifier_type_modifier(s, &type_only))
                return -1;
            if (s->token.val == TOK_STRING) {
                if (js_string_find_invalid_codepoint(JS_VALUE_GET_STRING(s->token.u.str.str)) >= 0) {
                    return js_parse_error(s, "contains unpaired surrogate");
                }
                local_name = s->ctx->ValueToAtom(s->token.u.str.str);
                if (local_name == JS_ATOM_NULL)
                    return -1;
                has_string_binding = TRUE;
            } else {
                if (!token_is_ident(s->token.val)) {
                    js_parse_error(s, "identifier or string expected");
                    return -1;
                }
                local_name = ctx->DupAtom(s->token.u.ident.atom);
            }
            export_name = JS_ATOM_NULL;
            if (next_token(s))
                goto fail;
            if (token_is_pseudo_keyword(s, JS_ATOM_as)) {
                if (next_token(s))
                    goto fail;
                if (s->token.val == TOK_STRING) {
                    if (js_string_find_invalid_codepoint(JS_VALUE_GET_STRING(s->token.u.str.str)) >= 0) {
                        js_parse_error(s, "contains unpaired surrogate");
                        goto fail;
                    }
                    export_name = s->ctx->ValueToAtom(s->token.u.str.str);
                    if (export_name == JS_ATOM_NULL)
                        goto fail;
                } else {
                    if (!token_is_ident(s->token.val)) {
                        js_parse_error(s, "identifier or string expected");
                        goto fail;
                    }
                    export_name = ctx->DupAtom(s->token.u.ident.atom);
                }
                if (next_token(s)) {
                fail:
                    ctx->FreeAtom(local_name);
                fail1:
                    ctx->FreeAtom(export_name);
                    return -1;
                }
            } else {
                export_name = ctx->DupAtom(local_name);
            }
            if (type_only) {
                me = NULL;
            } else {
                me = add_export_entry(s, m, local_name, export_name,
                                      JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL);
            }
            ctx->FreeAtom(local_name);
            ctx->FreeAtom(export_name);
            if (!me && !type_only)
                return -1;
            if (s->token.val != ',')
                break;
            if (next_token(s))
                return -1;
        }
        if (js_parse_expect(s, '}'))
            return -1;
        if (token_is_pseudo_keyword(s, JS_ATOM_from)) {
            idx = js_parse_from_clause(s, m);
            if (idx < 0)
                return -1;
            for(i = first_export; i < m->export_entries_count; i++) {
                me = &m->export_entries[i];
                me->export_type = JSExportTypeEnum::JS_EXPORT_TYPE_INDIRECT;
                me->u.req_module_idx = idx;
            }
        } else if (has_string_binding) {
            return js_parse_error(s, "string export name only allowed with 'from' clause");
        }
        break;
    case '*':
        if (token_is_pseudo_keyword(s, JS_ATOM_as)) {
            /* export ns from */
            if (next_token(s))
                return -1;
            if (s->token.val == TOK_STRING) {
                if (js_string_find_invalid_codepoint(JS_VALUE_GET_STRING(s->token.u.str.str)) >= 0) {
                    js_parse_error(s, "contains unpaired surrogate");
                    return -1;
                }
                export_name = s->ctx->ValueToAtom(s->token.u.str.str);
                if (export_name == JS_ATOM_NULL)
                    return -1;
            } else {
                if (!token_is_ident(s->token.val)) {
                    js_parse_error(s, "identifier or string expected");
                    return -1;
                }
                export_name = ctx->DupAtom(s->token.u.ident.atom);
            }
            if (next_token(s))
                goto fail1;
            idx = js_parse_from_clause(s, m);
            if (idx < 0)
                goto fail1;
            me = add_export_entry(s, m, JS_ATOM__star_, export_name,
                                  JSExportTypeEnum::JS_EXPORT_TYPE_INDIRECT);
            ctx->FreeAtom(export_name);
            if (!me)
                return -1;
            me->u.req_module_idx = idx;
        } else {
            idx = js_parse_from_clause(s, m);
            if (idx < 0)
                return -1;
            if (add_star_export_entry(ctx, m, idx) < 0)
                return -1;
        }
        break;
    case '=':
        /* 'export = expr' is the default export */
        if (!MOD_TYPES(s))
            return js_parse_error(s, "invalid export syntax");
        /* fall through */
    case TOK_DEFAULT:
        if (MOD_TYPES(s) && s->token.val == TOK_IDENT &&
            s->token.u.ident.atom == JS_ATOM_abstract && peek_token(s, TRUE) == TOK_IDENT) {
            if (next_token(s))
                return -1;
            if (s->token.val != TOK_CLASS)
                return js_parse_error(s, "'class' expected after 'abstract'");
        }
        if (s->token.val == TOK_CLASS) {
            return js_parse_class(s, FALSE, JSParseExportEnum::JS_PARSE_EXPORT_DEFAULT);
        } else if (s->token.val == TOK_FUNCTION ||
                   (token_is_pseudo_keyword(s, JS_ATOM_async) &&
                    peek_token(s, TRUE) == TOK_FUNCTION)) {
            return js_parse_function_decl2(s, JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT,
                                           JS_FUNC_NORMAL, JS_ATOM_NULL,
                                           s->token.ptr,
                                           JSParseExportEnum::JS_PARSE_EXPORT_DEFAULT, NULL);
        } else {
            if (js_parse_assign_expr(s))
                return -1;
        }
        /* set the name of anonymous functions */
        set_object_name(s, JS_ATOM_default);

        /* store the value in the _default_ global variable and export
           it */
        local_name = JS_ATOM__default_;
        if (define_var(s, s->cur_func, local_name, JSVarDefEnum::JS_VAR_DEF_LET) < 0)
            return -1;
        emit_u16(s, 0);

        if (!add_export_entry(s, m, local_name, JS_ATOM_default,
                              JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL))
            return -1;
        if (tok == '=') {
            /* 'export =' is also exported as "export=", which 'import x = require()' looks for */
            JSAtom en = ctx->NewAtomLen("export=", 7);
            JSExportEntry *ee;
            if (en == JS_ATOM_NULL)
                return -1;
            ee = add_export_entry(s, m, local_name, en, JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL);
            ctx->FreeAtom(en);
            if (!ee)
                return -1;
        }
        break;
    case TOK_VAR:
    case TOK_LET:
    case TOK_CONST:
        return js_parse_var(s, TRUE, tok, TRUE, FALSE);
    default:
        return js_parse_error(s, "invalid export syntax");
    }
    return js_parse_expect_semi(s);
}

static int add_closure_var(JSContext *ctx, JSFunctionDef *s,
                           JSClosureTypeEnum closure_type,
                           int var_idx, JSAtom var_name,
                           BOOL is_const, BOOL is_lexical,
                           JSVarKindEnum var_kind);

static int add_import(JSParseState *s, JSModuleDef *m,
                      JSAtom local_name, JSAtom import_name, BOOL is_star)
{
    JSContext *ctx = s->ctx;
    int i, var_idx;
    JSImportEntry *mi;

    if (local_name == JS_ATOM_arguments || local_name == JS_ATOM_eval)
        return js_parse_error(s, "invalid import binding");

    if (local_name != JS_ATOM_default) {
        for (i = 0; i < s->cur_func->closure_var_count; i++) {
            if (s->cur_func->closure_var[i].var_name == local_name)
                return js_parse_error(s, "duplicate import binding");
        }
    }

    var_idx = add_closure_var(ctx, s->cur_func,
                              is_star ? JSClosureTypeEnum::JS_CLOSURE_MODULE_DECL : JSClosureTypeEnum::JS_CLOSURE_MODULE_IMPORT,
                              m->import_entries_count,
                              local_name, TRUE, TRUE, JSVarKindEnum::JS_VAR_NORMAL);
    if (var_idx < 0)
        return -1;
    if (js_expand_array(ctx, &m->import_entries,
                        &m->import_entries_size,
                        m->import_entries_count + 1))
        return -1;
    mi = &m->import_entries[m->import_entries_count++];
    mi->import_name = ctx->DupAtom(import_name);
    mi->var_idx = var_idx;
    mi->is_star = is_star;
    return 0;
}

static __exception int js_parse_import(JSParseState *s)
{
    JSContext *ctx = s->ctx;
    JSModuleDef *m = s->cur_func->module;
    JSAtom local_name, import_name, module_name;
    int first_import, i, idx;

    if (next_token(s))
        return -1;

    if (MOD_TYPES(s) && token_is_pseudo_keyword(s, JS_ATOM_type)) {
        int nt = peek_token(s, TRUE);
        BOOL type_only = (nt == '{' || nt == '*');
        if (nt == TOK_IDENT) {
            /* 'import type X from' but 'import type from "m"' imports 'type' */
            JSParsePos pos;
            js_parse_get_pos(s, &pos);
            if (next_token(s))
                return -1;
            type_only = !(token_is_pseudo_keyword(s, JS_ATOM_from) &&
                          peek_token(s, TRUE) == TOK_STRING);
            if (js_parse_seek_token(s, &pos))
                return -1;
        }
        if (type_only) {
            if (next_token(s))
                return -1;
            return js_skip_type_only_module_clause(s);
        }
    }
    if (MOD_TYPES(s) && s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved &&
        peek_token(s, TRUE) == '=') {
        /* 'import A = N.b': an alias, lowered to a var */
        JSAtom alias = ctx->DupAtom(s->token.u.ident.atom);
        if (next_token(s) || next_token(s))
            goto alias_fail;
        if (s->token.val == TOK_IDENT && s->token.u.ident.atom == JS_ATOM_require &&
            peek_token(s, TRUE) == '(') {
            /* 'import A = require("m")' is a namespace import */
            JSAtom module_name;
            int ridx;
            if (next_token(s) || js_parse_expect(s, '('))
                goto alias_fail;
            if (s->token.val != TOK_STRING) {
                js_parse_error(s, "module name expected");
                goto alias_fail;
            }
            module_name = ctx->ValueToAtom(s->token.u.str.str);
            if (module_name == JS_ATOM_NULL)
                goto alias_fail;
            if (next_token(s) || js_parse_expect(s, ')')) {
                ctx->FreeAtom(module_name);
                goto alias_fail;
            }
            ridx = add_req_module_entry(ctx, m, module_name, JS_UNDEFINED);
            ctx->FreeAtom(module_name);
            {
                /* the namespace goes to a hidden binding; the alias is a variable set from it */
                char nb[96], an[48];
                JSAtom hid;
                snprintf(nb, sizeof(nb), "<require:%s>", JS_AtomGetStr(ctx, an, sizeof(an), alias));
                hid = ctx->NewAtomLen(nb, strlen(nb));
                if (ridx < 0 || hid == JS_ATOM_NULL || add_import(s, m, hid, JS_ATOM__star_, TRUE)) {
                    if (hid != JS_ATOM_NULL)
                        ctx->FreeAtom(hid);
                    goto alias_fail;
                }
                ctx->FreeAtom(hid);
                if (js_define_var(s, alias, TOK_VAR))
                    goto alias_fail;
            }
            m->import_entries[m->import_entries_count - 1].req_module_idx = ridx;
            ctx->FreeAtom(alias);
            return js_parse_expect_semi(s);
        }
        if (js_define_var(s, alias, TOK_VAR) || js_parse_assign_expr(s))
            goto alias_fail;
        emit_u16(s, s->cur_func->scope_level);
        ctx->FreeAtom(alias);
        return js_parse_expect_semi(s);
    alias_fail:
        ctx->FreeAtom(alias);
        return -1;
    }

    first_import = m->import_entries_count;
    if (s->token.val == TOK_STRING) {
        JSValue attributes;
        module_name = ctx->ValueToAtom(s->token.u.str.str);
        if (module_name == JS_ATOM_NULL)
            return -1;
        if (next_token(s)) {
            ctx->FreeAtom(module_name);
            return -1;
        }
        attributes = JS_UNDEFINED;
        if (s->token.val == TOK_WITH) {
            attributes = js_parse_with_clause(s);
            if (JS_IsException(attributes)) {
                s->ctx->FreeAtom(module_name);
                return -1;
            }
        }
        idx = add_req_module_entry(ctx, m, module_name, attributes);
        ctx->FreeAtom(module_name);
        ctx->FreeValue(attributes);
        if (idx < 0)
            return -1;
    } else {
        if (s->token.val == TOK_IDENT) {
            if (s->token.u.ident.is_reserved) {
                return js_parse_error_reserved_identifier(s);
            }
            /* "default" import */
            local_name = ctx->DupAtom(s->token.u.ident.atom);
            import_name = JS_ATOM_default;
            if (next_token(s))
                goto fail;
            if (add_import(s, m, local_name, import_name, FALSE))
                goto fail;
            ctx->FreeAtom(local_name);

            if (s->token.val != ',')
                goto end_import_clause;
            if (next_token(s))
                return -1;
        }

        if (s->token.val == '*') {
            /* name space import */
            if (next_token(s))
                return -1;
            if (!token_is_pseudo_keyword(s, JS_ATOM_as))
                return js_parse_error(s, "expecting 'as'");
            if (next_token(s))
                return -1;
            if (!token_is_ident(s->token.val)) {
                js_parse_error(s, "identifier expected");
                return -1;
            }
            local_name = ctx->DupAtom(s->token.u.ident.atom);
            import_name = JS_ATOM__star_;
            if (next_token(s))
                goto fail;
            if (add_import(s, m, local_name, import_name, TRUE))
                goto fail;
            ctx->FreeAtom(local_name);
        } else if (s->token.val == '{') {
            if (next_token(s))
                return -1;

            while (s->token.val != '}') {
                BOOL is_string, type_only;
                if (js_skip_specifier_type_modifier(s, &type_only))
                    return -1;
                if (s->token.val == TOK_STRING) {
                    is_string = TRUE;
                    if (js_string_find_invalid_codepoint(JS_VALUE_GET_STRING(s->token.u.str.str)) >= 0) {
                        js_parse_error(s, "contains unpaired surrogate");
                        return -1;
                    }
                    import_name = s->ctx->ValueToAtom(s->token.u.str.str);
                    if (import_name == JS_ATOM_NULL)
                        return -1;
                } else {
                    is_string = FALSE;
                    if (!token_is_ident(s->token.val)) {
                        js_parse_error(s, "identifier expected");
                        return -1;
                    }
                    import_name = ctx->DupAtom(s->token.u.ident.atom);
                }
                local_name = JS_ATOM_NULL;
                if (next_token(s))
                    goto fail;
                if (token_is_pseudo_keyword(s, JS_ATOM_as)) {
                    if (next_token(s))
                        goto fail;
                    if (!token_is_ident(s->token.val)) {
                        js_parse_error(s, "identifier expected");
                        goto fail;
                    }
                    local_name = ctx->DupAtom(s->token.u.ident.atom);
                    if (next_token(s))
                        goto fail;
                } else {
                    if (is_string) {
                        js_parse_error(s, "expecting 'as'");
                    fail:
                        ctx->FreeAtom(local_name);
                        ctx->FreeAtom(import_name);
                        return -1;
                    }
                    local_name = ctx->DupAtom(import_name);
                }
                if (!type_only && add_import(s, m, local_name, import_name, FALSE))
                    goto fail;
                ctx->FreeAtom(local_name);
                ctx->FreeAtom(import_name);
                if (s->token.val != ',')
                    break;
                if (next_token(s))
                    return -1;
            }
            if (js_parse_expect(s, '}'))
                return -1;
        }
    end_import_clause:
        idx = js_parse_from_clause(s, m);
        if (idx < 0)
            return -1;
    }
    for(i = first_import; i < m->import_entries_count; i++)
        m->import_entries[i].req_module_idx = idx;

    return js_parse_expect_semi(s);
}

static __exception int js_parse_source_element(JSParseState *s)
{
    JSFunctionDef *fd = s->cur_func;
    int tok;

    if (s->token.val == TOK_FUNCTION ||
        (token_is_pseudo_keyword(s, JS_ATOM_async) &&
         peek_token(s, TRUE) == TOK_FUNCTION)) {
        if (js_parse_function_decl(s, JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT,
                                   JS_FUNC_NORMAL, JS_ATOM_NULL,
                                   s->token.ptr))
            return -1;
    } else if (s->token.val == TOK_EXPORT && fd->module) {
        if (js_parse_export(s))
            return -1;
    } else if (s->token.val == TOK_IMPORT && fd->module &&
               ((tok = peek_token(s, FALSE)) != '(' && tok != '.'))  {
        /* the peek_token is needed to avoid confusion with ImportCall
           (dynamic import) or import.meta */
        if (js_parse_import(s))
            return -1;
    } else {
        if (js_parse_statement_or_decl(s, DECL_MASK_ALL))
            return -1;
    }
    return 0;
}
