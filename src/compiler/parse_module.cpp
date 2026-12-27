/*
 * QuickJS Javascript Engine
 *
 * import and export parser
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

#define MOD_TYPES(s) (((s)->currentFunction->jsMode & JS_MODE_TYPES) != 0)

/* a type-only import or export ("use types" mode): skipped up to its module
   specifier or its closing brace. The current token is the one after 'type'. */
static __exception int jsSkipTypeOnlyModuleClause(JSParseState *s)
{
    for (;;) {
        int token = s->token.value;
        if (token == TOK_EOF)
            return jsParseError(s, "unexpected end of input");
        if (token == TOK_STRING) {
            if (nextToken(s))
                return -1;
            if (s->token.value == TOK_WITH) {
                JSValue attributes = jsParseWithClause(s);
                if (JS_IsException(attributes))
                    return -1;
                s->context->FreeValue(attributes);
            }
            break;
        }
        if (token == '{') {
            int depth = 0;
            do {
                if (s->token.value == '{')
                    depth++;
                else if (s->token.value == '}')
                    depth--;
                else if (s->token.value == TOK_EOF)
                    return jsParseError(s, "unexpected end of input");
                if (nextToken(s))
                    return -1;
            } while (depth > 0);
            if (!tokenIsPseudoKeyword(s, JS_ATOM_from))
                break;
            continue;
        }
        if (token == ';')
            break;
        if (nextToken(s))
            return -1;
    }
    return jsParseExpectSemi(s);
}

/* in an import or export list: skip a 'type' modifier before a specifier */
static __exception int jsSkipSpecifierTypeModifier(JSParseState *s, BOOL *ptypeOnly)
{
    JSParsePos position;
    *ptypeOnly = FALSE;
    if (!MOD_TYPES(s) || !tokenIsPseudoKeyword(s, JS_ATOM_type))
        return 0;
    jsParseGetPosition(s, &position);
    if (nextToken(s))
        return -1;
    if ((s->token.value == TOK_IDENT && !tokenIsPseudoKeyword(s, JS_ATOM_as)) ||
        s->token.value == TOK_STRING) {
        *ptypeOnly = TRUE;
        return 0;
    }
    return jsParseSeekToken(s, &position);
}

static __exception int jsParseExport(JSParseState *s)
{
    JSContext *context = s->context;
    JSModuleDef *m = s->currentFunction->module;
    JSAtom local_name, export_name;
    int firstExport, index, i, token;
    BOOL hasStringBinding;
    JSExportEntry *me;

    if (nextToken(s))
        return -1;

    if (MOD_TYPES(s) && s->token.value == '@') {
        if (jsParseDecorators(s))
            return -1;
        if (s->token.value != TOK_CLASS)
            return jsParseError(s, "a decorator must be followed by a class");
    }
    token = s->token.value;
    if (MOD_TYPES(s) && token == TOK_IDENT) {
        JSAtom a = s->token.u.identifier.atom;
        int nt = peekToken(s, TRUE);
        if (a == JS_ATOM_declare && nt != '=')
            return jsParseDeclare(s);
        if (a == JS_ATOM_as && nt == TOK_IDENT) {
            /* 'export as namespace Name;' declares a UMD global: type information only */
            if (nextToken(s))
                return -1;
            if (s->token.u.identifier.atom != JS_ATOM_namespace || peekToken(s, TRUE) != TOK_IDENT)
                return jsParseError(s, "'namespace' expected");
            if (nextToken(s) || nextToken(s))
                return -1;
            return jsParseExpectSemi(s);
        }
        if (a == JS_ATOM_abstract && nt == TOK_IDENT) {
            if (nextToken(s))
                return -1;
            if (s->token.value != TOK_CLASS)
                return jsParseError(s, "'class' expected after 'abstract'");
            return jsParseClass(s, FALSE, JSParseExportEnum::JS_PARSE_EXPORT_NAMED);
        }
        if (a == JS_ATOM_type && (nt == '{' || nt == '*')) {
            if (nextToken(s))
                return -1;
            return jsSkipTypeOnlyModuleClause(s);
        }
        if (a == JS_ATOM_namespace && nt == TOK_IDENT) {
            JSAtom nm;
            if (nextToken(s))
                return -1;
            nm = context->DupAtom(s->token.u.identifier.atom);
            if (jsParseNamespaceDeclaration(s, FALSE)) {
                context->FreeAtom(nm);
                return -1;
            }
            me = addExportEntry(s, m, nm, nm, JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL);
            context->FreeAtom(nm);
            return me ? 0 : -1;
        }
    }
    if ((s->currentFunction->jsMode & JS_MODE_TYPES) &&
        (token == TOK_INTERFACE ||
         (token == TOK_IDENT && peekToken(s, TRUE) == TOK_IDENT &&
          (s->token.u.identifier.atom == JS_ATOM_type ||
           s->token.u.identifier.atom == JS_ATOM_interface)))) {
        /* 'export type' and 'export interface' only exist for the type system */
        if (token == TOK_INTERFACE || s->token.u.identifier.atom == JS_ATOM_interface)
            return jsParseInterfaceDeclaration(s);
        return jsParseTypeAliasDeclaration(s);
    }
    if ((s->currentFunction->jsMode & JS_MODE_TYPES) &&
        (token == TOK_ENUM ||
         (token == TOK_CONST && peekToken(s, FALSE) == TOK_ENUM))) {
        if (token == TOK_CONST && nextToken(s))
            return -1;
        return jsParseEnumDeclaration(s, TRUE);
    }
    if (token == TOK_CLASS) {
        return jsParseClass(s, FALSE, JSParseExportEnum::JS_PARSE_EXPORT_NAMED);
    } else if (token == TOK_FUNCTION ||
               (tokenIsPseudoKeyword(s, JS_ATOM_async) &&
                peekToken(s, TRUE) == TOK_FUNCTION)) {
        return jsParseFunctionDecl2(s, JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT,
                                       JS_FUNC_NORMAL, JS_ATOM_NULL,
                                       s->token.pointer,
                                       JSParseExportEnum::JS_PARSE_EXPORT_NAMED, NULL);
    }

    if (nextToken(s))
        return -1;

    switch(token) {
    case '{':
        firstExport = m->exportEntriesCount;
        hasStringBinding = FALSE;
        while (s->token.value != '}') {
            BOOL typeOnly;
            if (jsSkipSpecifierTypeModifier(s, &typeOnly))
                return -1;
            if (s->token.value == TOK_STRING) {
                if (jsStringFindInvalidCodepoint(JS_VALUE_GET_STRING(s->token.u.str.str)) >= 0) {
                    return jsParseError(s, "contains unpaired surrogate");
                }
                local_name = s->context->ValueToAtom(s->token.u.str.str);
                if (local_name == JS_ATOM_NULL)
                    return -1;
                hasStringBinding = TRUE;
            } else {
                if (!tokenIsIdentifier(s->token.value)) {
                    jsParseError(s, "identifier or string expected");
                    return -1;
                }
                local_name = context->DupAtom(s->token.u.identifier.atom);
            }
            export_name = JS_ATOM_NULL;
            if (nextToken(s))
                goto fail;
            if (tokenIsPseudoKeyword(s, JS_ATOM_as)) {
                if (nextToken(s))
                    goto fail;
                if (s->token.value == TOK_STRING) {
                    if (jsStringFindInvalidCodepoint(JS_VALUE_GET_STRING(s->token.u.str.str)) >= 0) {
                        jsParseError(s, "contains unpaired surrogate");
                        goto fail;
                    }
                    export_name = s->context->ValueToAtom(s->token.u.str.str);
                    if (export_name == JS_ATOM_NULL)
                        goto fail;
                } else {
                    if (!tokenIsIdentifier(s->token.value)) {
                        jsParseError(s, "identifier or string expected");
                        goto fail;
                    }
                    export_name = context->DupAtom(s->token.u.identifier.atom);
                }
                if (nextToken(s)) {
                fail:
                    context->FreeAtom(local_name);
                fail1:
                    context->FreeAtom(export_name);
                    return -1;
                }
            } else {
                export_name = context->DupAtom(local_name);
            }
            if (typeOnly) {
                me = NULL;
            } else {
                me = addExportEntry(s, m, local_name, export_name,
                                      JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL);
            }
            context->FreeAtom(local_name);
            context->FreeAtom(export_name);
            if (!me && !typeOnly)
                return -1;
            if (s->token.value != ',')
                break;
            if (nextToken(s))
                return -1;
        }
        if (jsParseExpect(s, '}'))
            return -1;
        if (tokenIsPseudoKeyword(s, JS_ATOM_from)) {
            index = jsParseFromClause(s, m);
            if (index < 0)
                return -1;
            for(i = firstExport; i < m->exportEntriesCount; i++) {
                me = &m->exportEntries[i];
                me->exportType = JSExportTypeEnum::JS_EXPORT_TYPE_INDIRECT;
                me->u.reqModuleIndex = index;
            }
        } else if (hasStringBinding) {
            return jsParseError(s, "string export name only allowed with 'from' clause");
        }
        break;
    case '*':
        if (tokenIsPseudoKeyword(s, JS_ATOM_as)) {
            /* export ns from */
            if (nextToken(s))
                return -1;
            if (s->token.value == TOK_STRING) {
                if (jsStringFindInvalidCodepoint(JS_VALUE_GET_STRING(s->token.u.str.str)) >= 0) {
                    jsParseError(s, "contains unpaired surrogate");
                    return -1;
                }
                export_name = s->context->ValueToAtom(s->token.u.str.str);
                if (export_name == JS_ATOM_NULL)
                    return -1;
            } else {
                if (!tokenIsIdentifier(s->token.value)) {
                    jsParseError(s, "identifier or string expected");
                    return -1;
                }
                export_name = context->DupAtom(s->token.u.identifier.atom);
            }
            if (nextToken(s))
                goto fail1;
            index = jsParseFromClause(s, m);
            if (index < 0)
                goto fail1;
            me = addExportEntry(s, m, JS_ATOM__star_, export_name,
                                  JSExportTypeEnum::JS_EXPORT_TYPE_INDIRECT);
            context->FreeAtom(export_name);
            if (!me)
                return -1;
            me->u.reqModuleIndex = index;
        } else {
            index = jsParseFromClause(s, m);
            if (index < 0)
                return -1;
            if (addStarExportEntry(context, m, index) < 0)
                return -1;
        }
        break;
    case '=':
        /* 'export = expr' is the default export */
        if (!MOD_TYPES(s))
            return jsParseError(s, "invalid export syntax");
        /* fall through */
    case TOK_DEFAULT:
        if (MOD_TYPES(s) && s->token.value == TOK_IDENT &&
            s->token.u.identifier.atom == JS_ATOM_abstract && peekToken(s, TRUE) == TOK_IDENT) {
            if (nextToken(s))
                return -1;
            if (s->token.value != TOK_CLASS)
                return jsParseError(s, "'class' expected after 'abstract'");
        }
        if (s->token.value == TOK_CLASS) {
            return jsParseClass(s, FALSE, JSParseExportEnum::JS_PARSE_EXPORT_DEFAULT);
        } else if (s->token.value == TOK_FUNCTION ||
                   (tokenIsPseudoKeyword(s, JS_ATOM_async) &&
                    peekToken(s, TRUE) == TOK_FUNCTION)) {
            return jsParseFunctionDecl2(s, JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT,
                                           JS_FUNC_NORMAL, JS_ATOM_NULL,
                                           s->token.pointer,
                                           JSParseExportEnum::JS_PARSE_EXPORT_DEFAULT, NULL);
        } else {
            if (jsParseAssignExpression(s))
                return -1;
        }
        /* set the name of anonymous functions */
        setObjectName(s, JS_ATOM_default);

        /* store the value in the _default_ global variable and export
           it */
        local_name = JS_ATOM__default_;
        if (defineVariable(s, s->currentFunction, local_name, JSVarDefEnum::JS_VAR_DEF_LET) < 0)
            return -1;
        emitU16(s, 0);

        if (!addExportEntry(s, m, local_name, JS_ATOM_default,
                              JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL))
            return -1;
        if (token == '=') {
            /* 'export =' is also exported as "export=", which 'import x = require()' looks for */
            JSAtom en = context->NewAtomLen("export=", 7);
            JSExportEntry *ee;
            if (en == JS_ATOM_NULL)
                return -1;
            ee = addExportEntry(s, m, local_name, en, JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL);
            context->FreeAtom(en);
            if (!ee)
                return -1;
        }
        break;
    case TOK_VAR:
    case TOK_LET:
    case TOK_CONST:
        return jsParseVariable(s, TRUE, token, TRUE, FALSE);
    default:
        return jsParseError(s, "invalid export syntax");
    }
    return jsParseExpectSemi(s);
}

static int addClosureVariable(JSContext *context, JSFunctionDef *s,
                           JSClosureTypeEnum closureType,
                           int variableIndex, JSAtom var_name,
                           BOOL is_const, BOOL isLexical,
                           JSVarKindEnum variableKind);

static int addImport(JSParseState *s, JSModuleDef *m,
                      JSAtom local_name, JSAtom importName, BOOL isStar)
{
    JSContext *context = s->context;
    int i, variableIndex;
    JSImportEntry *mi;

    if (local_name == JS_ATOM_arguments || local_name == JS_ATOM_eval)
        return jsParseError(s, "invalid import binding");

    if (local_name != JS_ATOM_default) {
        for (i = 0; i < s->currentFunction->closureVariableCount; i++) {
            if (s->currentFunction->closureVariable[i].var_name == local_name)
                return jsParseError(s, "duplicate import binding");
        }
    }

    variableIndex = addClosureVariable(context, s->currentFunction,
                              isStar ? JSClosureTypeEnum::JS_CLOSURE_MODULE_DECL : JSClosureTypeEnum::JS_CLOSURE_MODULE_IMPORT,
                              m->importEntriesCount,
                              local_name, TRUE, TRUE, JSVarKindEnum::JS_VAR_NORMAL);
    if (variableIndex < 0)
        return -1;
    if (jsExpandArray(context, &m->importEntries,
                        &m->importEntriesSize,
                        m->importEntriesCount + 1))
        return -1;
    mi = &m->importEntries[m->importEntriesCount++];
    mi->importName = context->DupAtom(importName);
    mi->variableIndex = variableIndex;
    mi->isStar = isStar;
    return 0;
}

static __exception int jsParseImport(JSParseState *s)
{
    JSContext *context = s->context;
    JSModuleDef *m = s->currentFunction->module;
    JSAtom local_name, importName, module_name;
    int firstImport, i, index;

    if (nextToken(s))
        return -1;

    if (MOD_TYPES(s) && tokenIsPseudoKeyword(s, JS_ATOM_type)) {
        int nt = peekToken(s, TRUE);
        BOOL typeOnly = (nt == '{' || nt == '*');
        if (nt == TOK_IDENT) {
            /* 'import type X from' but 'import type from "m"' imports 'type' */
            JSParsePos position;
            jsParseGetPosition(s, &position);
            if (nextToken(s))
                return -1;
            typeOnly = !(tokenIsPseudoKeyword(s, JS_ATOM_from) &&
                          peekToken(s, TRUE) == TOK_STRING);
            if (jsParseSeekToken(s, &position))
                return -1;
        }
        if (typeOnly) {
            if (nextToken(s))
                return -1;
            return jsSkipTypeOnlyModuleClause(s);
        }
    }
    if (MOD_TYPES(s) && s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved &&
        peekToken(s, TRUE) == '=') {
        /* 'import A = N.b': an alias, lowered to a var */
        JSAtom alias = context->DupAtom(s->token.u.identifier.atom);
        if (nextToken(s) || nextToken(s))
            goto aliasFail;
        if (s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_require &&
            peekToken(s, TRUE) == '(') {
            /* 'import A = require("m")' is a namespace import */
            JSAtom module_name;
            int ridx;
            if (nextToken(s) || jsParseExpect(s, '('))
                goto aliasFail;
            if (s->token.value != TOK_STRING) {
                jsParseError(s, "module name expected");
                goto aliasFail;
            }
            module_name = context->ValueToAtom(s->token.u.str.str);
            if (module_name == JS_ATOM_NULL)
                goto aliasFail;
            if (nextToken(s) || jsParseExpect(s, ')')) {
                context->FreeAtom(module_name);
                goto aliasFail;
            }
            ridx = addReqModuleEntry(context, m, module_name, JS_UNDEFINED);
            context->FreeAtom(module_name);
            {
                /* the namespace goes to a hidden binding; the alias is a variable set from it */
                char nb[96], an[48];
                JSAtom hid;
                snprintf(nb, sizeof(nb), "<require:%s>", JS_AtomGetStr(context, an, sizeof(an), alias));
                hid = context->NewAtomLen(nb, strlen(nb));
                if (ridx < 0 || hid == JS_ATOM_NULL || addImport(s, m, hid, JS_ATOM__star_, TRUE)) {
                    if (hid != JS_ATOM_NULL)
                        context->FreeAtom(hid);
                    goto aliasFail;
                }
                context->FreeAtom(hid);
                if (jsDefineVariable(s, alias, TOK_VAR))
                    goto aliasFail;
            }
            m->importEntries[m->importEntriesCount - 1].reqModuleIndex = ridx;
            context->FreeAtom(alias);
            return jsParseExpectSemi(s);
        }
        if (jsDefineVariable(s, alias, TOK_VAR) || jsParseAssignExpression(s))
            goto aliasFail;
        emitU16(s, s->currentFunction->scopeLevel);
        context->FreeAtom(alias);
        return jsParseExpectSemi(s);
    aliasFail:
        context->FreeAtom(alias);
        return -1;
    }

    firstImport = m->importEntriesCount;
    if (s->token.value == TOK_STRING) {
        JSValue attributes;
        module_name = context->ValueToAtom(s->token.u.str.str);
        if (module_name == JS_ATOM_NULL)
            return -1;
        if (nextToken(s)) {
            context->FreeAtom(module_name);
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
        index = addReqModuleEntry(context, m, module_name, attributes);
        context->FreeAtom(module_name);
        context->FreeValue(attributes);
        if (index < 0)
            return -1;
    } else {
        if (s->token.value == TOK_IDENT) {
            if (s->token.u.identifier.isReserved) {
                return jsParseErrorReservedIdentifier(s);
            }
            /* "default" import */
            local_name = context->DupAtom(s->token.u.identifier.atom);
            importName = JS_ATOM_default;
            if (nextToken(s))
                goto fail;
            if (addImport(s, m, local_name, importName, FALSE))
                goto fail;
            context->FreeAtom(local_name);

            if (s->token.value != ',')
                goto endImportClause;
            if (nextToken(s))
                return -1;
        }

        if (s->token.value == '*') {
            /* name space import */
            if (nextToken(s))
                return -1;
            if (!tokenIsPseudoKeyword(s, JS_ATOM_as))
                return jsParseError(s, "expecting 'as'");
            if (nextToken(s))
                return -1;
            if (!tokenIsIdentifier(s->token.value)) {
                jsParseError(s, "identifier expected");
                return -1;
            }
            local_name = context->DupAtom(s->token.u.identifier.atom);
            importName = JS_ATOM__star_;
            if (nextToken(s))
                goto fail;
            if (addImport(s, m, local_name, importName, TRUE))
                goto fail;
            context->FreeAtom(local_name);
        } else if (s->token.value == '{') {
            if (nextToken(s))
                return -1;

            while (s->token.value != '}') {
                BOOL isString, typeOnly;
                if (jsSkipSpecifierTypeModifier(s, &typeOnly))
                    return -1;
                if (s->token.value == TOK_STRING) {
                    isString = TRUE;
                    if (jsStringFindInvalidCodepoint(JS_VALUE_GET_STRING(s->token.u.str.str)) >= 0) {
                        jsParseError(s, "contains unpaired surrogate");
                        return -1;
                    }
                    importName = s->context->ValueToAtom(s->token.u.str.str);
                    if (importName == JS_ATOM_NULL)
                        return -1;
                } else {
                    isString = FALSE;
                    if (!tokenIsIdentifier(s->token.value)) {
                        jsParseError(s, "identifier expected");
                        return -1;
                    }
                    importName = context->DupAtom(s->token.u.identifier.atom);
                }
                local_name = JS_ATOM_NULL;
                if (nextToken(s))
                    goto fail;
                if (tokenIsPseudoKeyword(s, JS_ATOM_as)) {
                    if (nextToken(s))
                        goto fail;
                    if (!tokenIsIdentifier(s->token.value)) {
                        jsParseError(s, "identifier expected");
                        goto fail;
                    }
                    local_name = context->DupAtom(s->token.u.identifier.atom);
                    if (nextToken(s))
                        goto fail;
                } else {
                    if (isString) {
                        jsParseError(s, "expecting 'as'");
                    fail:
                        context->FreeAtom(local_name);
                        context->FreeAtom(importName);
                        return -1;
                    }
                    local_name = context->DupAtom(importName);
                }
                if (!typeOnly && addImport(s, m, local_name, importName, FALSE))
                    goto fail;
                context->FreeAtom(local_name);
                context->FreeAtom(importName);
                if (s->token.value != ',')
                    break;
                if (nextToken(s))
                    return -1;
            }
            if (jsParseExpect(s, '}'))
                return -1;
        }
    endImportClause:
        index = jsParseFromClause(s, m);
        if (index < 0)
            return -1;
    }
    for(i = firstImport; i < m->importEntriesCount; i++)
        m->importEntries[i].reqModuleIndex = index;

    return jsParseExpectSemi(s);
}

static __exception int jsParseSourceElement(JSParseState *s)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    int token;

    if (s->token.value == TOK_FUNCTION ||
        (tokenIsPseudoKeyword(s, JS_ATOM_async) &&
         peekToken(s, TRUE) == TOK_FUNCTION)) {
        if (jsParseFunctionDeclaration(s, JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT,
                                   JS_FUNC_NORMAL, JS_ATOM_NULL,
                                   s->token.pointer))
            return -1;
    } else if (s->token.value == TOK_EXPORT && functionDefinition->module) {
        if (jsParseExport(s))
            return -1;
    } else if (s->token.value == TOK_IMPORT && functionDefinition->module &&
               ((token = peekToken(s, FALSE)) != '(' && token != '.'))  {
        /* the peek_token is needed to avoid confusion with ImportCall
           (dynamic import) or import.meta */
        if (jsParseImport(s))
            return -1;
    } else {
        if (jsParseStatementOrDeclaration(s, DECL_MASK_ALL))
            return -1;
    }
    return 0;
}
