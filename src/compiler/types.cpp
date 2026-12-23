/*
 * Static types for the "use types" mode.
 *
 * See quickjs.c for the license.
 *
 * Overview:
 *
 * - A function (or a script) that starts with the "use types" directive is
 *   in strict mode and may annotate its parameters, its return value and its
 *   let/const declarations with the types 'i32' and 'f64':
 *
 *       "use types";
 *       function f(a: i32, b: f64): f64 {
 *           let x: f64 = a * b;
 *           return x;
 *       }
 *
 * - The parser and resolve_variables() make the typing sound without any
 *   analysis: every store into a typed variable and every typed return is
 *   preceded by a check_i32/check_f64 opcode which throws a TypeError if the
 *   value does not have the declared type. Typed variables cannot be assigned
 *   from a nested function, so their value always has the declared type.
 *
 * - js_resolve_types() runs on the final bytecode. It propagates the types
 *   of the stack slots with a data flow analysis (the type of a typed
 *   variable is known, literals have a type, ...) and uses them to rewrite
 *   opcodes in place: the checks which are proven useless become OP_nop and
 *   generic arithmetic opcodes become the i32/f64 specialized ones. When a
 *   type is not known the generic opcode is kept, so the analysis can always
 *   be conservative.
 *
 * Type semantic: 'i32' is a 32 bit integer: i32 + i32, i32 - i32 and
 * i32 * i32 wrap around (they are specialized to add_i32, sub_i32 and
 * mul_i32 and give an i32). 'f64' is any JS number. The other arithmetic
 * operators (including ++, --, unary - and /) on numbers give an f64, so
 * assigning their result to an i32 variable is checked at run time (it
 * throws a TypeError if the int32 range is exceeded). The bitwise operators
 * give an i32 (>>> gives an f64), so x | 0 is the conversion from f64 to
 * i32.
 */

/* ---- parsing ---- */

/* ---- TypeScript style type syntax ----
   Only i32, f64 (number), Float64Array and Int32Array have a static type.
   Every other type (boolean, string, any, T[], unions, interfaces, generics,
   object and function types) is parsed and ignored: the value stays untyped. */

static void js_free_type_aliases(JSParseState *s)
{
    int i;
    for (i = 0; i < s->alias_count; i++)
        s->ctx->FreeAtom(s->alias_name[i]);
    s->alias_count = 0;
}

static int js_add_type_alias(JSParseState *s, JSAtom name, JSStaticType type)
{
    int i;
    for (i = 0; i < s->alias_count; i++) {
        if (s->alias_name[i] == name) {
            s->alias_type[i] = type;
            return 0;
        }
    }
    if (s->alias_count >= 32)
        return js_parse_error(s, "too many type aliases");
    s->alias_name[s->alias_count] = s->ctx->DupAtom(name);
    s->alias_type[s->alias_count] = type;
    s->alias_count++;
    return 0;
}

static int js_parse_type_inner(JSParseState *s, JSStaticType *ptype, int depth);
static int js_skip_template_type(JSParseState *s, int depth);

/* skip a balanced group starting at the current token ('(', '[' or '{'),
   which is consumed with its closing token */
static int js_skip_type_group(JSParseState *s, int depth)
{
    int level = 0;
    if (depth > 32)
        return js_parse_error(s, "type too deeply nested");
    for (;;) {
        int tok = s->token.val;
        if (tok == TOK_EOF)
            return js_parse_error(s, "unterminated type");
        if (tok == TOK_TEMPLATE) {
            if (js_skip_template_type(s, depth + 1))
                return -1;
            continue;
        }
        if (tok == '(' || tok == '[' || tok == '{')
            level++;
        else if (tok == ')' || tok == ']' || tok == '}')
            level--;
        if (next_token(s))
            return -1;
        if (level == 0)
            return 0;
    }
}

/* a template literal type: `a${T}b${U}`. The current token is the first
   template part; the token after the literal is current on return. */
static int js_skip_template_type(JSParseState *s, int depth)
{
    JSStaticType t;
    while (s->token.val == TOK_TEMPLATE) {
        BOOL last = (s->token.u.str.sep == '`');
        if (next_token(s))
            return -1;
        if (last)
            return 0;
        if (js_parse_type_inner(s, &t, depth + 1))
            return -1;
        if (s->token.val != '}')
            return js_parse_error(s, "expected '}' after the template type");
        free_token(s, &s->token);
        s->got_lf = FALSE;
        if (js_parse_template_part(s, s->buf_ptr))
            return -1;
    }
    return js_parse_error(s, "unterminated template type");
}

/* the closing '>' of a type argument list; '>>' and '>>>' close several lists */
static int js_expect_type_gt(JSParseState *s)
{
    if (s->token.val == '>')
        return next_token(s);
    if (s->token.val == TOK_SAR) {
        s->token.val = '>';
        return 0;
    }
    if (s->token.val == TOK_SHR) {
        s->token.val = TOK_SAR;
        return 0;
    }
    return js_parse_error(s, "'>' expected in the type");
}

static int js_skip_type_args(JSParseState *s, int depth)
{
    JSStaticType t;
    if (next_token(s))
        return -1;
    for (;;) {
        if (js_parse_type_inner(s, &t, depth + 1))
            return -1;
        if (s->token.val == ',') {
            if (next_token(s))
                return -1;
            continue;
        }
        return js_expect_type_gt(s);
    }
}

/* type parameters of a declaration: '<' T [extends C] [= D], ... '>'. The
   current token is '<'. */
static int js_skip_type_params(JSParseState *s)
{
    JSStaticType t;
    if (next_token(s))
        return -1;
    for (;;) {
        /* modifiers: const, in, out */
        while (s->token.val == TOK_CONST ||
               ((s->token.val == TOK_IN ||
                 (s->token.val == TOK_IDENT && s->token.u.ident.atom == JS_ATOM_out)) &&
                peek_token(s, FALSE) == TOK_IDENT)) {
            if (next_token(s))
                return -1;
        }
        if (s->token.val != TOK_IDENT)
            return js_parse_error(s, "type parameter name expected");
        if (next_token(s))
            return -1;
        if (s->token.val == TOK_EXTENDS) {
            if (next_token(s) || js_parse_type_inner(s, &t, 1))
                return -1;
        }
        if (s->token.val == '=') {
            if (next_token(s) || js_parse_type_inner(s, &t, 1))
                return -1;
        }
        if (s->token.val == ',') {
            if (next_token(s))
                return -1;
            if (s->token.val == '>')
                return js_expect_type_gt(s);
            continue;
        }
        return js_expect_type_gt(s);
    }
}

/* '(' params ')' '=>' type: the current token is '(' */
static int js_skip_fn_type(JSParseState *s, int depth)
{
    JSStaticType t;
    if (s->token.val != '(')
        return js_parse_error(s, "'(' expected in the function type");
    if (js_skip_type_group(s, depth))
        return -1;
    if (s->token.val != TOK_ARROW)
        return js_parse_error(s, "'=>' expected in the function type");
    if (next_token(s))
        return -1;
    return js_parse_type_inner(s, &t, depth + 1);
}

/* qualified name and type arguments after a type name */
static int js_skip_type_tail(JSParseState *s, JSStaticType *ptype, int depth)
{
    while (s->token.val == '.' && !s->got_lf) {
        if (next_token(s))
            return -1;
        if (s->token.val != TOK_IDENT)
            return js_parse_error(s, "type name expected");
        *ptype = JSStaticType::JS_TYPE_NONE;
        if (next_token(s))
            return -1;
    }
    if (s->token.val == '<' && !s->got_lf) {
        *ptype = JSStaticType::JS_TYPE_NONE;
        if (js_skip_type_args(s, depth))
            return -1;
    }
    return 0;
}

/* can this token start a type? (distinguishes 'keyof T' from a type named keyof) */
static BOOL js_is_type_start(int tok)
{
    switch (tok) {
    case TOK_IDENT: case '(': case '{': case '[': case '<': case TOK_NEW:
    case TOK_NULL: case TOK_VOID: case TOK_THIS: case TOK_TRUE: case TOK_FALSE:
    case TOK_STRING: case TOK_NUMBER: case TOK_TYPEOF: case TOK_TEMPLATE:
    case '-': case TOK_IMPORT:
        return TRUE;
    default:
        return FALSE;
    }
}

/* 'x is T' after the subject of a type predicate; the subject is consumed */
static int js_skip_type_predicate(JSParseState *s, int depth)
{
    JSStaticType t;
    if (s->token.val == TOK_IDENT && s->token.u.ident.atom == JS_ATOM_is && !s->got_lf) {
        if (next_token(s))
            return -1;
        return js_parse_type_inner(s, &t, depth + 1);
    }
    return 0;
}

static int js_parse_type_primary(JSParseState *s, JSStaticType *ptype, int depth)
{
    JSStaticType type = JSStaticType::JS_TYPE_NONE;
    int tok = s->token.val;

    if (depth > 32)
        return js_parse_error(s, "type too deeply nested");
    if (tok == '<') {
        /* generic function type: <T>(a: T) => U */
        if (js_skip_type_params(s) || js_skip_fn_type(s, depth))
            return -1;
    } else if (tok == TOK_NEW) {
        /* constructor type: new (a: T) => U */
        if (next_token(s) || js_skip_fn_type(s, depth))
            return -1;
    } else if (tok == TOK_IDENT) {
        JSAtom atom = s->token.u.ident.atom;
        int i;
        if (atom == JS_ATOM_i32)
            type = JSStaticType::JS_TYPE_I32;
        else if (atom == JS_ATOM_f64 || atom == JS_ATOM_number)
            type = JSStaticType::JS_TYPE_F64;
        else if (atom == JS_ATOM_boolean || atom == JS_ATOM_bool)
            type = JSStaticType::JS_TYPE_BOOL;
        else if (atom == JS_ATOM_string)
            type = JSStaticType::JS_TYPE_STRING;
        else if (atom == JS_ATOM_object)
            type = JSStaticType::JS_TYPE_OBJECT;
        else if (atom == JS_ATOM_Float64Array)
            type = JSStaticType::JS_TYPE_F64ARR;
        else if (atom == JS_ATOM_Int32Array)
            type = JSStaticType::JS_TYPE_I32ARR;
        else {
            for (i = 0; i < s->alias_count; i++)
                if (s->alias_name[i] == atom)
                    type = s->alias_type[i];
        }
        if (next_token(s))
            return -1;
        if (atom == JS_ATOM_keyof || atom == JS_ATOM_readonly || atom == JS_ATOM_unique ||
            atom == JS_ATOM_infer) {
            /* prefix type operators; a type that merely has this name otherwise */
            type = JSStaticType::JS_TYPE_NONE;
            if (js_is_type_start(s->token.val) && !s->got_lf) {
                if (js_parse_type_primary(s, &type, depth + 1))
                    return -1;
                type = JSStaticType::JS_TYPE_NONE;
            }
        } else if (atom == JS_ATOM_abstract && s->token.val == TOK_NEW) {
            if (next_token(s) || js_skip_fn_type(s, depth))
                return -1;
            type = JSStaticType::JS_TYPE_NONE;
        } else if (atom == JS_ATOM_asserts && (s->token.val == TOK_IDENT || s->token.val == TOK_THIS) &&
                   !s->got_lf) {
            /* asserts x [is T] */
            if (next_token(s) || js_skip_type_predicate(s, depth))
                return -1;
            type = JSStaticType::JS_TYPE_NONE;
        } else if (s->token.val == TOK_IDENT && s->token.u.ident.atom == JS_ATOM_is && !s->got_lf) {
            /* x is T */
            if (js_skip_type_predicate(s, depth))
                return -1;
            type = JSStaticType::JS_TYPE_NONE;
        } else {
            if (js_skip_type_tail(s, &type, depth))
                return -1;
        }
    } else if (tok == '(') {
        /* function type (a: T) => U, or a parenthesized type */
        if (js_skip_type_group(s, depth))
            return -1;
        if (s->token.val == TOK_ARROW) {
            JSStaticType t;
            if (next_token(s) || js_parse_type_inner(s, &t, depth + 1))
                return -1;
        }
        type = JSStaticType::JS_TYPE_NONE;
    } else if (tok == '{' || tok == '[') {
        if (js_skip_type_group(s, depth))
            return -1;
    } else if (tok == TOK_TEMPLATE) {
        if (js_skip_template_type(s, depth))
            return -1;
    } else if (tok == '-') {
        if (next_token(s))
            return -1;
        if (s->token.val != TOK_NUMBER)
            return js_parse_error(s, "number expected in the literal type");
        if (next_token(s))
            return -1;
    } else if (tok == TOK_THIS) {
        if (next_token(s) || js_skip_type_predicate(s, depth))
            return -1;
    } else if (tok == TOK_NULL || tok == TOK_VOID || tok == TOK_TRUE ||
               tok == TOK_FALSE || tok == TOK_STRING || tok == TOK_NUMBER || tok == TOK_CONST) {
        if (next_token(s))
            return -1;
    } else if (tok == TOK_TYPEOF || tok == TOK_IMPORT) {
        if (next_token(s))
            return -1;
        if (tok == TOK_TYPEOF && s->token.val == TOK_IMPORT && next_token(s))
            return -1;
        if (s->token.val == '(') {
            if (js_skip_type_group(s, depth))
                return -1;
        } else if (s->token.val == TOK_IDENT || s->token.val == TOK_THIS) {
            if (next_token(s))
                return -1;
        } else {
            return js_parse_error(s, "name expected after typeof");
        }
        if (js_skip_type_tail(s, &type, depth))
            return -1;
        type = JSStaticType::JS_TYPE_NONE;
    } else {
        return js_parse_error(s, "type name expected");
    }
    *ptype = type;
    return 0;
}

/* parse a type; the current token is its first token */
static int js_parse_type_inner(JSParseState *s, JSStaticType *ptype, int depth)
{
    JSStaticType type, t;
    BOOL more = FALSE;

    if (depth > 32)
        return js_parse_error(s, "type too deeply nested");
    if (s->token.val == '|' || s->token.val == '&') {
        more = TRUE;
        if (next_token(s))
            return -1;
    }
    for (;;) {
        if (js_parse_type_primary(s, &type, depth))
            return -1;
        while (s->token.val == '[' && !s->got_lf) {
            /* T[] or the indexed access T[K] */
            if (next_token(s))
                return -1;
            if (s->token.val != ']') {
                if (js_parse_type_inner(s, &t, depth + 1))
                    return -1;
                if (s->token.val != ']')
                    return js_parse_error(s, "']' expected in the type");
            }
            if (next_token(s))
                return -1;
            type = JSStaticType::JS_TYPE_NONE;
        }
        if (s->token.val == '|' || s->token.val == '&') {
            more = TRUE;
            if (next_token(s))
                return -1;
            continue;
        }
        break;
    }
    if (s->token.val == TOK_EXTENDS) {
        /* conditional type: A extends B ? C : D */
        if (next_token(s) || js_parse_type_inner(s, &t, depth + 1))
            return -1;
        if (s->token.val != '?')
            return js_parse_error(s, "'?' expected in the conditional type");
        if (next_token(s) || js_parse_type_inner(s, &t, depth + 1))
            return -1;
        if (s->token.val != ':')
            return js_parse_error(s, "':' expected in the conditional type");
        if (next_token(s) || js_parse_type_inner(s, &t, depth + 1))
            return -1;
        more = TRUE;
    }
    *ptype = more ? JSStaticType::JS_TYPE_NONE : type;
    return 0;
}

/* parse the type after ':' or 'as'. The current token is that introducer. */
static int js_parse_type(JSParseState *s, JSStaticType *ptype)
{
    if (next_token(s))
        return -1;
    return js_parse_type_inner(s, ptype, 0);
}

/* 'type Name = T;' ("use types" mode). The current token is 'type'. */
static int js_parse_type_alias_decl(JSParseState *s)
{
    JSAtom name;
    JSStaticType type;
    BOOL generic = FALSE;

    if (next_token(s))
        return -1;
    name = s->ctx->DupAtom(s->token.u.ident.atom);
    if (next_token(s))
        goto fail;
    if (s->token.val == '<') {
        generic = TRUE;
        if (js_skip_type_params(s))
            goto fail;
    }
    if (s->token.val != '=') {
        js_parse_error(s, "'=' expected in the type alias");
        goto fail;
    }
    if (js_parse_type(s, &type))
        goto fail;
    if (generic)
        type = JSStaticType::JS_TYPE_NONE;
    if (js_add_type_alias(s, name, type))
        goto fail;
    s->ctx->FreeAtom(name);
    if (s->token.val == ';')
        return next_token(s);
    return 0;
 fail:
    s->ctx->FreeAtom(name);
    return -1;
}

/* 'interface Name<T> extends A, B { ... }' ("use types" mode). The current token is 'interface'. */
static int js_parse_interface_decl(JSParseState *s)
{
    if (next_token(s) || next_token(s))
        return -1;
    if (s->token.val == '<' && js_skip_type_params(s))
        return -1;
    if (s->token.val == TOK_EXTENDS) {
        JSStaticType t;
        if (next_token(s))
            return -1;
        for (;;) {
            if (js_parse_type_primary(s, &t, 0))
                return -1;
            if (s->token.val != ',')
                break;
            if (next_token(s))
                return -1;
        }
    }
    if (s->token.val != '{')
        return js_parse_error(s, "'{' expected in the interface");
    return js_skip_type_group(s, 0);
}

/* 'declare ...' ("use types" mode): an ambient declaration, skipped up to
   the closing ';', the closing '}' of its body, or the end of the line. The
   current token is 'declare'. */
static int js_parse_declare(JSParseState *s)
{
    int depth = 0, tok;
    BOOL first = TRUE;

    if (next_token(s))
        return -1;
    for (;;) {
        tok = s->token.val;
        if (tok == TOK_EOF)
            return 0;
        if (tok == ';' && depth == 0)
            return next_token(s);
        if (tok == '(' || tok == '[' || tok == '{')
            depth++;
        else if (tok == ')' || tok == ']' || tok == '}')
            depth--;
        if (next_token(s))
            return -1;
        if (depth == 0 && tok == '}')
            return 0;
        if (depth == 0 && !first && s->got_lf && s->token.val != '{')
            return 0;
        first = FALSE;
    }
}

/* class member and parameter property modifiers ("use types" mode): public,
   private, protected, readonly, override, abstract and declare. They are
   consumed and erased; abstract and declare are reported in *pflags. A word
   followed by one of ; } ( = : ? ! < , ) is the member name, not a modifier. */
#define CM_ABSTRACT (1 << 0)
#define CM_DECLARE  (1 << 1)

static int js_skip_member_modifiers(JSParseState *s, int *pflags)
{
    for (;;) {
        int tok = s->token.val, nt;
        BOOL is_mod = FALSE, is_abs = FALSE, is_decl = FALSE;
        if (tok == TOK_PUBLIC || tok == TOK_PRIVATE || tok == TOK_PROTECTED) {
            is_mod = TRUE;
        } else if (tok == TOK_IDENT) {
            JSAtom a = s->token.u.ident.atom;
            if (a == JS_ATOM_readonly || a == JS_ATOM_override)
                is_mod = TRUE;
            else if (a == JS_ATOM_abstract)
                is_mod = is_abs = TRUE;
            else if (a == JS_ATOM_declare)
                is_mod = is_decl = TRUE;
        }
        if (!is_mod)
            return 0;
        nt = peek_token(s, FALSE);
        if (nt == ';' || nt == '}' || nt == '(' || nt == '=' || nt == ':' || nt == '?' ||
            nt == '!' || nt == '<' || nt == ',' || nt == ')' || nt == 0)
            return 0;
        if (is_abs)
            *pflags |= CM_ABSTRACT;
        if (is_decl)
            *pflags |= CM_DECLARE;
        if (next_token(s))
            return -1;
    }
}

/* 'e as T' and 'e satisfies T': the current token is 'as' or 'satisfies'.
   'as i32' and 'as f64' convert the value (convert is TRUE), every other cast
   and every 'satisfies' is erased. */
static void js_emit_cast(JSParseState *s, JSStaticType type, BOOL convert, const uint8_t *as_ptr)
{
    if (!convert) {
        /* erased */
    } else if (type == JSStaticType::JS_TYPE_I32) {
        emit_op(s, OP_push_i32);
        emit_u32(s, 0);
        emit_source_pos(s, as_ptr);
        emit_op(s, OP_or);
    } else if (type == JSStaticType::JS_TYPE_F64) {
        emit_op(s, OP_plus);
    }
}

static int js_parse_as_cast(JSParseState *s, BOOL convert)
{
    JSStaticType type;
    const uint8_t *as_ptr = s->token.ptr;
    if (js_parse_type(s, &type))
        return -1;
    js_emit_cast(s, type, convert, as_ptr);
    return 0;
}

/* append the opcode(s) checking that a value has the given static type */
static inline void tp_put_check(DynBuf *bc, JSStaticType t)
{
    switch (t) {
    case JSStaticType::JS_TYPE_I32: dbuf_putc(bc, OP_check_i32); break;
    case JSStaticType::JS_TYPE_F64: dbuf_putc(bc, OP_check_f64); break;
    default:
        dbuf_putc(bc, OP_check_type);
        dbuf_putc(bc, (uint8_t)t);
        break;
    }
}

/* the current token is ':' : skip the type annotation (js_parse_type
   consumes the ':') */
static int js_skip_colon_type(JSParseState *s)
{
    JSStaticType t;
    return js_parse_type(s, &t);
}

/* parse the type annotation of a let/const declaration. The current token
   is ':'. */
static int js_parse_var_type(JSParseState *s, int tok, JSAtom name)
{
    JSFunctionDef *fd = s->cur_func;
    JSStaticType type;
    int idx;

    if (!(fd->js_mode & JS_MODE_TYPES))
        return js_parse_error(s, "type annotations require the \"use types\" directive");
    if (js_parse_type(s, &type))
        return -1;
    /* the annotation is erased (not checked) for var, for global scope
       variables and for declarations without an initializer */
    if (tok != TOK_LET && tok != TOK_CONST)
        return 0;
    idx = find_lexical_decl(s->ctx, fd, name, fd->scope_first, FALSE);
    if (idx < 0 || idx >= GLOBAL_VAR_OFFSET)
        return 0;
    if (s->token.val != '=')
        return 0;
    fd->vars[idx].var_type = type;
    return 0;
}

/* called when the function body starts (after the directives): check that
   the annotations are allowed and check the type of the arguments */
static int js_parse_typed_prologue(JSParseState *s, JSFunctionDef *fd)
{
    int i;

    if (!fd->has_typed_args && fd->ret_type == JSStaticType::JS_TYPE_NONE)
        return 0;
    if (!(fd->js_mode & JS_MODE_TYPES))
        return js_parse_error(s, "type annotations require the \"use types\" directive");
    for (i = 0; i < fd->arg_count; i++) {
        JSStaticType type = fd->args[i].var_type;
        if (type == JSStaticType::JS_TYPE_NONE)
            continue;
        emit_op(s, OP_get_arg);
        emit_u16(s, i);
        tp_put_check(&fd->byte_code, type);
        emit_op(s, OP_put_arg);
        emit_u16(s, i);
    }
    return 0;
}

/* ---- data flow analysis ---- */

/* lattice: NONE (unknown) > F64 (number) > INT (integer valued number, range
   checked when stored) > I32 */
static inline bool tp_is_int(JSStaticType t)
{
    return t == JSStaticType::JS_TYPE_I32 || t == JSStaticType::JS_TYPE_INT;
}

static inline bool tp_is_num(JSStaticType t)
{
    return t == JSStaticType::JS_TYPE_I32 || t == JSStaticType::JS_TYPE_INT ||
           t == JSStaticType::JS_TYPE_F64;
}

/* Stack values at or above TP_FUNC_BASE stand for a call target whose typed
   signature is known: TP_FUNC_BASE + index in TypePass.callee. A signature
   is packed in 32 bits: bit 31 set, the return type in bits 0-2, the number
   of parameters in bits 3-6 and the type of parameter i in bits 7+3i. */
#define TP_FUNC_BASE 16
#define TP_MAX_CALLEES 32
#define TP_SIG_MAX_ARGS 8

static inline bool tp_is_func(JSStaticType t)
{
    return (uint8_t)t >= TP_FUNC_BASE;
}

/* signature of a typed function declaration, 0 if it has none */
static uint64_t tp_pack_sig(const JSFunctionDef *fd)
{
    uint64_t sig;
    int i;
    if (!(fd->js_mode & JS_MODE_TYPES) || fd->func_kind != JS_FUNC_NORMAL ||
        !fd->has_simple_parameter_list || fd->arg_count > TP_SIG_MAX_ARGS)
        return 0;
    if (!fd->has_typed_args && fd->ret_type == JSStaticType::JS_TYPE_NONE)
        return 0;
    /* flag, 4 bits of return type, 4 bits of argument count, 4 bits per argument type */
    sig = (1ULL << 63) | (uint64_t)fd->ret_type | ((uint64_t)fd->arg_count << 4);
    for (i = 0; i < fd->arg_count; i++)
        sig |= (uint64_t)fd->args[i].var_type << (8 + 4 * i);
    return sig;
}

static inline JSStaticType type_join(JSStaticType a, JSStaticType b)
{
    if (a == b)
        return a;
    if (tp_is_int(a) && tp_is_int(b))
        return JSStaticType::JS_TYPE_INT;
    if (tp_is_num(a) && tp_is_num(b))
        return JSStaticType::JS_TYPE_F64;
    return JSStaticType::JS_TYPE_NONE;
}

typedef struct TypePass {
    JSContext *ctx;
    JSFunctionDef *fd;
    uint8_t *bc;
    int bc_len;
    int cap;                /* max stack depth + 1 */
    int32_t *leader_of_pc;  /* index in the leader tables or -1 */
    int leader_count;
    int *leader_pc;
    int *leader_depth;      /* -1 if no state yet */
    JSStaticType *leader_types;  /* cap entries per leader */
    uint8_t *queued;
    int *work;
    int work_len;
    BOOL bail;              /* the analysis gave up: do not rewrite anything */
    BOOL rewrite;
    int err_pc;             /* first proven type error, or -1 */
    int err_missing;        /* the argument err_arg is missing, not mistyped */
    JSStaticType err_ptype, err_atype; /* parameter and argument types of a mistyped argument */
    int err_arg;            /* >= 0: argument of a call to err_callee, else a store */
    JSAtom err_callee;
    uint64_t callee_sig[TP_MAX_CALLEES];
    JSAtom callee_name[TP_MAX_CALLEES];
    int ncallees;
} TypePass;

static void tp_enqueue(TypePass *p, int li)
{
    if (!p->queued[li]) {
        p->queued[li] = 1;
        p->work[p->work_len++] = li;
    }
}

/* merge a state into the leader at the given pc */
static void tp_merge(TypePass *p, int pc, int depth, const JSStaticType *st)
{
    int li, i;
    JSStaticType *lt;

    if (pc < 0 || pc >= p->bc_len || p->leader_of_pc[pc] < 0 || depth >= p->cap) {
        p->bail = TRUE;
        return;
    }
    li = p->leader_of_pc[pc];
    lt = &p->leader_types[li * p->cap];
    if (p->leader_depth[li] < 0) {
        p->leader_depth[li] = depth;
        memcpy(lt, st, depth * sizeof(st[0]));
        tp_enqueue(p, li);
    } else if (p->leader_depth[li] != depth) {
        p->bail = TRUE;
    } else {
        BOOL changed = FALSE;
        for (i = 0; i < depth; i++) {
            JSStaticType t = type_join(lt[i], st[i]);
            if (t != lt[i]) {
                lt[i] = t;
                changed = TRUE;
            }
        }
        if (changed)
            tp_enqueue(p, li);
    }
}

static JSStaticType tp_var_type(TypePass *p, BOOL is_arg, int idx)
{
    JSFunctionDef *fd = p->fd;
    if (is_arg)
        return idx < fd->arg_count ? fd->args[idx].var_type : JSStaticType::JS_TYPE_NONE;
    else
        return idx < fd->var_count ? fd->vars[idx].var_type : JSStaticType::JS_TYPE_NONE;
}

static JSStaticType tp_const_type(TypePass *p, int idx)
{
    JSFunctionDef *fd = p->fd;
    JSValue v;
    if (idx < 0 || idx >= fd->cpool_count)
        return JSStaticType::JS_TYPE_NONE;
    v = fd->cpool[idx];
    if (v.tag() == JS_TAG_INT)
        return JSStaticType::JS_TYPE_I32;
    if (JS_TAG_IS_FLOAT64(v.tag()))
        return JSStaticType::JS_TYPE_F64;
    return JSStaticType::JS_TYPE_NONE;
}

/* stack type of a call target that is the typed function declaration vd */
static JSStaticType tp_callee_type(TypePass *p, const JSVarDef *vd)
{
    int i;
    if (!vd->sig || !vd->is_const)
        return JSStaticType::JS_TYPE_NONE;
    for (i = 0; i < p->ncallees; i++)
        if (p->callee_sig[i] == vd->sig && p->callee_name[i] == vd->var_name)
            return (JSStaticType)(TP_FUNC_BASE + i);
    if (p->ncallees >= TP_MAX_CALLEES)
        return JSStaticType::JS_TYPE_NONE;
    p->callee_sig[p->ncallees] = vd->sig;
    p->callee_name[p->ncallees] = vd->var_name;
    return (JSStaticType)(TP_FUNC_BASE + p->ncallees++);
}

/* local variable 'idx' of the function being analysed */
static JSStaticType tp_loc_value(TypePass *p, int idx)
{
    JSFunctionDef *fd = p->fd;
    if (idx < 0 || idx >= fd->var_count || !(fd->js_mode & JS_MODE_TYPES))
        return JSStaticType::JS_TYPE_NONE;
    if (fd->vars[idx].var_type != JSStaticType::JS_TYPE_NONE)
        return fd->vars[idx].var_type;
    return tp_callee_type(p, &fd->vars[idx]);
}

/* closure variable 'idx': follow it up to the function declaring it */
static JSStaticType tp_ref_value(TypePass *p, int idx)
{
    JSFunctionDef *fd = p->fd;
    int depth;
    if (!(fd->js_mode & JS_MODE_TYPES))
        return JSStaticType::JS_TYPE_NONE;
    for (depth = 0; depth < 64; depth++) {
        const JSClosureVar *cv;
        if (idx < 0 || idx >= fd->closure_var_count || !fd->parent)
            return JSStaticType::JS_TYPE_NONE;
        cv = &fd->closure_var[idx];
        if (cv->closure_type == JSClosureTypeEnum::JS_CLOSURE_REF) {
            idx = cv->var_idx;
            fd = fd->parent;
            continue;
        }
        if (cv->closure_type != JSClosureTypeEnum::JS_CLOSURE_LOCAL)
            return JSStaticType::JS_TYPE_NONE;
        fd = fd->parent;
        if (cv->var_idx >= fd->var_count || !(fd->js_mode & JS_MODE_TYPES))
            return JSStaticType::JS_TYPE_NONE;
        return tp_callee_type(p, &fd->vars[cv->var_idx]);
    }
    return JSStaticType::JS_TYPE_NONE;
}

/* global variable (closure variable 'idx'): a typed function declared at the
   top level of the script being compiled has a known signature */
static JSStaticType tp_global_value(TypePass *p, int idx)
{
    JSFunctionDef *fd = p->fd;
    JSAtom name;
    int depth, i;
    if (!(fd->js_mode & JS_MODE_TYPES))
        return JSStaticType::JS_TYPE_NONE;
    if (idx < 0 || idx >= fd->closure_var_count)
        return JSStaticType::JS_TYPE_NONE;
    name = fd->closure_var[idx].var_name;
    for (depth = 0; depth < 64; depth++) {
        const JSClosureVar *cv;
        if (idx < 0 || idx >= fd->closure_var_count)
            return JSStaticType::JS_TYPE_NONE;
        cv = &fd->closure_var[idx];
        if (cv->closure_type == JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF && fd->parent) {
            idx = cv->var_idx;
            fd = fd->parent;
            continue;
        }
        if (cv->closure_type != JSClosureTypeEnum::JS_CLOSURE_GLOBAL &&
            cv->closure_type != JSClosureTypeEnum::JS_CLOSURE_GLOBAL_DECL)
            return JSStaticType::JS_TYPE_NONE;
        break;
    }
    if (fd->parent || !(fd->js_mode & JS_MODE_TYPES))
        return JSStaticType::JS_TYPE_NONE;
    for (i = 0; i < fd->gsig_count; i++) {
        if (fd->gsig_name[i] == name) {
            JSVarDef tmp;
            memset(&tmp, 0, sizeof(tmp));
            tmp.sig = fd->gsig[i];
            tmp.is_const = 1;
            tmp.var_name = name;
            return tp_callee_type(p, &tmp);
        }
    }
    return JSStaticType::JS_TYPE_NONE;
}

static const char *tp_type_name(JSStaticType t)
{
    switch (t) {
    case JSStaticType::JS_TYPE_I32: return "an i32";
    case JSStaticType::JS_TYPE_F64: case JSStaticType::JS_TYPE_INT: return "an f64";
    case JSStaticType::JS_TYPE_F64ARR: return "a Float64Array";
    case JSStaticType::JS_TYPE_I32ARR: return "an Int32Array";
    case JSStaticType::JS_TYPE_BOOL: return "a boolean";
    case JSStaticType::JS_TYPE_STRING: return "a string";
    case JSStaticType::JS_TYPE_OBJECT: return "an object";
    default: return "a value";
    }
}

/* TRUE if an argument of the known type 'at' can never be accepted by a
   parameter of type 'pt' (unknown argument types are checked at run time) */
static BOOL tp_arg_mismatch(JSStaticType pt, JSStaticType at)
{
    if (pt == JSStaticType::JS_TYPE_NONE || at == JSStaticType::JS_TYPE_NONE ||
        (uint8_t)at >= TP_FUNC_BASE)
        return FALSE;
    if (pt == JSStaticType::JS_TYPE_I32)
        return at == JSStaticType::JS_TYPE_F64 || !(tp_is_num(at));
    if (pt == JSStaticType::JS_TYPE_F64)
        return !tp_is_num(at);
    return pt != at;   /* arrays, boolean, string, object */
}

/* the result of the call of a target of the given type with 'argc' arguments
   at st[depth - argc .. depth - 1]; reports the first argument type error */
static JSStaticType tp_call_result(TypePass *p, JSStaticType callee, const JSStaticType *args, int argc, int pc)
{
    int k = (int)(uint8_t)callee - TP_FUNC_BASE, i, n;
    uint64_t sig;
    if (k < 0 || k >= p->ncallees)
        return JSStaticType::JS_TYPE_NONE;
    sig = p->callee_sig[k];
    n = (sig >> 4) & 15;
    if (p->rewrite && p->err_pc < 0) {
        for (i = 0; i < n; i++) {
            JSStaticType pt = (JSStaticType)((sig >> (8 + 4 * i)) & 15);
            JSStaticType at = i < argc ? args[i] : JSStaticType::JS_TYPE_NONE;
            if (tp_arg_mismatch(pt, at) ||
                (pt != JSStaticType::JS_TYPE_NONE && i >= argc)) {
                p->err_ptype = pt;
                p->err_atype = at;
                p->err_pc = pc;
                p->err_arg = i;
                p->err_missing = i >= argc;
                p->err_callee = p->callee_name[k];
                break;
            }
        }
    }
    return (JSStaticType)(sig & 15);
}

/* return TRUE if the instruction at 'pc' stores into the argument 'idx' */
static BOOL tp_is_store_arg(TypePass *p, int pc, int idx)
{
    int op;
    if (pc >= p->bc_len)
        return FALSE;
    op = p->bc[pc];
    if (op == OP_put_arg || op == OP_set_arg)
        return pc + 3 <= p->bc_len && get_u16(p->bc + pc + 1) == idx;
    if (op >= OP_put_arg0 && op <= OP_put_arg3)
        return op - OP_put_arg0 == idx;
    if (op >= OP_set_arg0 && op <= OP_set_arg3)
        return op - OP_set_arg0 == idx;
    return FALSE;
}

/* simulate the instructions starting at 'pc' until the end of the basic
   block. 'st' contains the stack types and is modified. If p->rewrite is
   true, the opcodes are rewritten. */
static void tp_run_block(TypePass *p, int start, int depth, JSStaticType *st)
{
    const uint8_t *bc = p->bc;
    int pc = start;
    int prev_arg = -1; /* argument read by the previous instruction */
    BOOL prev_dup = FALSE; /* the previous instruction was OP_dup */

    for (;;) {
        const JSOpCode *oi;
        int op, n_pop, n_push, size, i;
        JSStaticType t0, t1, rt;
        int this_arg = -1; /* argument read by this instruction */
        BOOL this_dup = FALSE;

        if (p->bail)
            return;
        if (pc != start && p->leader_of_pc[pc] >= 0) {
            /* fall through to another basic block */
            tp_merge(p, pc, depth, st);
            return;
        }
        if (pc >= p->bc_len) {
            p->bail = TRUE;
            return;
        }
        op = bc[pc];
        if (op == 0 || op >= OP_COUNT) {
            p->bail = TRUE;
            return;
        }
        oi = &short_opcode_info(op);
        size = oi->size;
        n_pop = oi->n_pop;
        n_push = oi->n_push;
        if (oi->fmt == OP_FMT_npop || oi->fmt == OP_FMT_npop_u16)
            n_pop += get_u16(bc + pc + 1);
        else if (oi->fmt == OP_FMT_npopx)
            n_pop += op - OP_call0;
        if (depth < n_pop || pc + size > p->bc_len) {
            p->bail = TRUE;
            return;
        }
#define TOP(i) st[depth - 1 - (i)]
#define SET_OP(new_op) do { if (p->rewrite) p->bc[pc] = (new_op); } while (0)
        switch (op) {
        /* constants */
        case OP_push_minus1: case OP_push_0: case OP_push_1: case OP_push_2:

        case OP_push_i8: case OP_push_i16: case OP_push_i32:
            st[depth++] = JSStaticType::JS_TYPE_I32;
            break;
        case OP_push_const:
            st[depth++] = tp_const_type(p, get_u32(bc + pc + 1));
            break;
        case OP_push_const8:
            st[depth++] = tp_const_type(p, bc[pc + 1]);
            break;
        /* variables */
        case OP_get_loc: case OP_get_loc_check:
            st[depth++] = tp_loc_value(p, get_u16(bc + pc + 1));
            break;
        case OP_get_loc8:
            st[depth++] = tp_loc_value(p, bc[pc + 1]);
            break;
        case OP_get_loc0: case OP_get_loc1: case OP_get_loc2: case OP_get_loc3:
            st[depth++] = tp_loc_value(p, op - OP_get_loc0);
            break;
        case OP_get_var: case OP_get_var_undef:
            st[depth++] = tp_global_value(p, get_u16(bc + pc + 1));
            break;
        case OP_get_var_ref: case OP_get_var_ref_check:
            st[depth++] = tp_ref_value(p, get_u16(bc + pc + 1));
            break;
        case OP_get_var_ref0: case OP_get_var_ref1: case OP_get_var_ref2: case OP_get_var_ref3:
            st[depth++] = tp_ref_value(p, op - OP_get_var_ref0);
            break;
        case OP_call: case OP_call0: case OP_call1: case OP_call2: case OP_call3: {
            int argc = op == OP_call ? get_u16(bc + pc + 1) : op - OP_call0;
            JSStaticType rt0 = JSStaticType::JS_TYPE_NONE;
            if (depth > argc && tp_is_func(st[depth - 1 - argc]))
                rt0 = tp_call_result(p, st[depth - 1 - argc], st + depth - argc, argc, pc);
            depth -= argc + 1;
            st[depth++] = rt0;
            break;
        }
        case OP_get_arg:
            this_arg = get_u16(bc + pc + 1);
            st[depth++] = tp_var_type(p, TRUE, this_arg);
            break;
        case OP_get_arg0: case OP_get_arg1: case OP_get_arg2: case OP_get_arg3:
            this_arg = op - OP_get_arg0;
            st[depth++] = tp_var_type(p, TRUE, this_arg);
            break;
        /* stack manipulation */
        case OP_dup:
            st[depth] = st[depth - 1];
            depth++;
            this_dup = TRUE;
            break;
        case OP_dup1: /* a b -> a a b */
            st[depth] = TOP(0);
            st[depth - 1] = TOP(1);
            depth++;
            break;
        case OP_dup2: /* a b -> a b a b */
            st[depth] = TOP(1);
            st[depth + 1] = TOP(0);
            depth += 2;
            break;
        case OP_dup3: /* a b c -> a b c a b c */
            st[depth] = TOP(2);
            st[depth + 1] = TOP(1);
            st[depth + 2] = TOP(0);
            depth += 3;
            break;
        case OP_insert2: /* a b -> b a b */
            st[depth] = TOP(0);
            st[depth - 1] = TOP(1);
            st[depth - 2] = st[depth];
            depth++;
            break;
        case OP_insert3: /* a b c -> c a b c */
            st[depth] = TOP(0);
            st[depth - 1] = TOP(1);
            st[depth - 2] = TOP(2);
            st[depth - 3] = st[depth];
            depth++;
            break;
        case OP_insert4: /* a b c d -> d a b c d */
            st[depth] = TOP(0);
            st[depth - 1] = TOP(1);
            st[depth - 2] = TOP(2);
            st[depth - 3] = TOP(3);
            st[depth - 4] = st[depth];
            depth++;
            break;
        case OP_perm3: /* a b c -> b a c */
            t0 = TOP(1);
            TOP(1) = TOP(2);
            TOP(2) = t0;
            break;
        case OP_perm4: /* a b c d -> c a b d */
            t0 = TOP(1);
            TOP(1) = TOP(2);
            TOP(2) = TOP(3);
            TOP(3) = t0;
            break;
        case OP_drop:
            depth--;
            break;
        case OP_swap:
            t0 = TOP(0);
            TOP(0) = TOP(1);
            TOP(1) = t0;
            break;
        case OP_nip:
            TOP(1) = TOP(0);
            depth--;
            break;
        case OP_nop:
            break;
        case OP_set_loc: case OP_set_loc8:
        case OP_set_loc0: case OP_set_loc1: case OP_set_loc2: case OP_set_loc3: {
            /* a hoisted function declaration (fclosure; set_loc) keeps the signature of its variable */
            int li = op == OP_set_loc ? get_u16(bc + pc + 1) :
                op == OP_set_loc8 ? bc[pc + 1] : op - OP_set_loc0;
            if (TOP(0) == JSStaticType::JS_TYPE_NONE && li >= 0 && li < p->fd->var_count &&
                p->fd->vars[li].sig && p->fd->vars[li].func_pool_idx >= 0)
                TOP(0) = tp_loc_value(p, li);
            break;
        }
        case OP_set_loc_check:
        case OP_set_arg: case OP_set_arg0: case OP_set_arg1: case OP_set_arg2:
        case OP_set_arg3:
            /* the value stays on the stack */
            break;
        /* checks */
        case OP_check_i32:
            /* the check of the arguments done at the start of the function
               (get_arg N; check; put_arg N) must be kept: the declared
               type of the arguments is only valid after it */
            if (TOP(0) == JSStaticType::JS_TYPE_I32 &&
                !(prev_arg >= 0 && tp_is_store_arg(p, pc + 1, prev_arg)))
                SET_OP(OP_nop);
            else if (TOP(0) == JSStaticType::JS_TYPE_F64 && p->rewrite && p->err_pc < 0)
                p->err_pc = pc;
            TOP(0) = JSStaticType::JS_TYPE_I32;
            /* the copy made by the previous OP_dup holds the same, now checked, value */
            if (prev_dup && depth >= 2)
                TOP(1) = JSStaticType::JS_TYPE_I32;
            break;
        case OP_check_f64:
            if (tp_is_num(TOP(0))) {
                if (!(prev_arg >= 0 && tp_is_store_arg(p, pc + 1, prev_arg)))
                    SET_OP(OP_nop);
            } else {
                TOP(0) = JSStaticType::JS_TYPE_F64;
            }
            break;
        case OP_check_type: {
            JSStaticType at = (JSStaticType)bc[pc + 1];
            if (TOP(0) == at && !(prev_arg >= 0 && tp_is_store_arg(p, pc + 2, prev_arg))) {
                SET_OP(OP_nop);
                if (p->rewrite)
                    p->bc[pc + 1] = OP_nop;
            }
            TOP(0) = at;
            break;
        }
        case OP_get_array_el:
            t0 = TOP(0);
            t1 = TOP(1);
            depth--;
            if (t1 == JSStaticType::JS_TYPE_F64ARR && t0 == JSStaticType::JS_TYPE_I32) {
                SET_OP(OP_get_el_f64);
                TOP(0) = JSStaticType::JS_TYPE_F64;
            } else if (t1 == JSStaticType::JS_TYPE_I32ARR && t0 == JSStaticType::JS_TYPE_I32) {
                SET_OP(OP_get_el_i32);
                TOP(0) = JSStaticType::JS_TYPE_I32;
            } else {
                TOP(0) = JSStaticType::JS_TYPE_NONE;
            }
            break;
        case OP_put_array_el:
            t0 = TOP(0);
            t1 = TOP(1);
            if (TOP(2) == JSStaticType::JS_TYPE_F64ARR && t1 == JSStaticType::JS_TYPE_I32 &&
                tp_is_num(t0))
                SET_OP(OP_put_el_f64);
            else if (TOP(2) == JSStaticType::JS_TYPE_I32ARR && t1 == JSStaticType::JS_TYPE_I32 &&
                     t0 == JSStaticType::JS_TYPE_I32)
                SET_OP(OP_put_el_i32);
            depth -= 3;
            break;
        /* arithmetic */
        case OP_add: case OP_sub: case OP_mul:
            t0 = TOP(0);
            t1 = TOP(1);
            depth--;
            if (t0 == JSStaticType::JS_TYPE_I32 && t1 == JSStaticType::JS_TYPE_I32) {
                SET_OP(op == OP_add ? OP_add_i32 :
                       op == OP_sub ? OP_sub_i32 : OP_mul_i32);
                rt = JSStaticType::JS_TYPE_I32;
            } else if (tp_is_int(t0) && tp_is_int(t1)) {
                rt = JSStaticType::JS_TYPE_INT;
            } else if (tp_is_num(t0) && tp_is_num(t1)) {
                rt = JSStaticType::JS_TYPE_F64;
            } else {
                rt = JSStaticType::JS_TYPE_NONE;
            }
            TOP(0) = rt;
            break;
        case OP_mod:
            t0 = TOP(0);
            t1 = TOP(1);
            depth--;
            TOP(0) = (tp_is_int(t0) && tp_is_int(t1)) ? JSStaticType::JS_TYPE_INT :
                (tp_is_num(t0) && tp_is_num(t1)) ?
                JSStaticType::JS_TYPE_F64 : JSStaticType::JS_TYPE_NONE;
            break;
        case OP_div: case OP_pow: case OP_shr:
            t0 = TOP(0);
            t1 = TOP(1);
            depth--;
            TOP(0) = (tp_is_num(t0) && tp_is_num(t1)) ?
                JSStaticType::JS_TYPE_F64 : JSStaticType::JS_TYPE_NONE;
            break;
        case OP_and: case OP_or: case OP_xor: case OP_shl: case OP_sar:
            t0 = TOP(0);
            t1 = TOP(1);
            depth--;
            TOP(0) = (tp_is_num(t0) && tp_is_num(t1)) ?
                JSStaticType::JS_TYPE_I32 : JSStaticType::JS_TYPE_NONE;
            break;
        case OP_not:
            TOP(0) = tp_is_num(TOP(0)) ? JSStaticType::JS_TYPE_I32 : JSStaticType::JS_TYPE_NONE;
            break;
        case OP_plus:
            /* the result is always a number (or an exception) */
            if (TOP(0) != JSStaticType::JS_TYPE_I32)
                TOP(0) = JSStaticType::JS_TYPE_F64;
            break;
        case OP_neg: case OP_inc: case OP_dec:
            /* i32 operands can overflow to a float64, e.g. -0 or INT32_MAX + 1 */
            if (tp_is_int(TOP(0)))
                TOP(0) = JSStaticType::JS_TYPE_INT;
            else if (tp_is_num(TOP(0)))
                TOP(0) = JSStaticType::JS_TYPE_F64;
            break;
        case OP_post_inc: case OP_post_dec:
            /* a -> a(numeric) a+1 */
            t0 = TOP(0);
            if (!tp_is_num(t0)) {
                st[depth++] = JSStaticType::JS_TYPE_NONE;
            } else {
                st[depth++] = tp_is_int(t0) ? JSStaticType::JS_TYPE_INT : JSStaticType::JS_TYPE_F64;
            }
            break;
        /* control flow */
        case OP_goto:
            tp_merge(p, pc + 1 + (int32_t)get_u32(bc + pc + 1), depth, st);
            return;
        case OP_goto16:
            tp_merge(p, pc + 1 + (int16_t)get_u16(bc + pc + 1), depth, st);
            return;
        case OP_goto8:
            tp_merge(p, pc + 1 + (int8_t)bc[pc + 1], depth, st);
            return;
        case OP_if_true: case OP_if_false:
            depth--;
            tp_merge(p, pc + 1 + (int32_t)get_u32(bc + pc + 1), depth, st);
            break;
        case OP_if_true8: case OP_if_false8:
            depth--;
            tp_merge(p, pc + 1 + (int8_t)bc[pc + 1], depth, st);
            break;
        case OP_catch:
            /* the exception handler starts with the same stack, the catch
               offset being replaced by the exception */
            st[depth++] = JSStaticType::JS_TYPE_NONE;
            tp_merge(p, pc + 1 + (int32_t)get_u32(bc + pc + 1), depth, st);
            break;
        case OP_gosub:
            st[depth] = JSStaticType::JS_TYPE_NONE;
            tp_merge(p, pc + 1 + (int32_t)get_u32(bc + pc + 1), depth + 1, st);
            break;
        case OP_tail_call: {
            int argc = get_u16(bc + pc + 1);
            if (depth > argc && tp_is_func(st[depth - 1 - argc]))
                tp_call_result(p, st[depth - 1 - argc], st + depth - argc, argc, pc);
            return;
        }
        case OP_return: case OP_return_undef: case OP_return_async:
        case OP_throw: case OP_throw_error: case OP_ret:
        case OP_tail_call_method:
            return;
        case OP_with_get_var: case OP_with_put_var: case OP_with_delete_var:
        case OP_with_make_ref: case OP_with_get_ref:
            p->bail = TRUE;
            return;
        default:
            /* unknown results */
            depth -= n_pop;
            for (i = 0; i < n_push; i++)
                st[depth++] = JSStaticType::JS_TYPE_NONE;
            break;
        }
#undef TOP
#undef SET_OP
        if (depth >= p->cap) {
            p->bail = TRUE;
            return;
        }
        prev_arg = this_arg;
        prev_dup = this_dup;
        pc += size;
    }
}

/* mark the target of the branch at 'pc' as the start of a basic block */
static void tp_mark_target(TypePass *p, int target)
{
    if (target < 0 || target >= p->bc_len) {
        p->bail = TRUE;
        return;
    }
    if (p->leader_of_pc[target] < 0)
        p->leader_of_pc[target] = p->leader_count++;
}

static int js_resolve_types_body(TypePass *p, int stack_size)
{
    JSContext *ctx = p->ctx;
    const uint8_t *bc = p->bc;
    int pc, i, nleaders;
    JSStaticType *st = NULL;

    p->cap = stack_size + 2;

    p->leader_of_pc = (int32_t *)ctx->Malloc(js_array_size(p->bc_len, sizeof(p->leader_of_pc[0])));
    if (!p->leader_of_pc)
        return -1;
    for (pc = 0; pc < p->bc_len; pc++)
        p->leader_of_pc[pc] = -1;
    p->leader_count = 0;

    /* find the basic block starts */
    tp_mark_target(p, 0);
    for (pc = 0; pc < p->bc_len && !p->bail;) {
        int op = bc[pc];
        const JSOpCode *oi;
        if (op == 0 || op >= OP_COUNT) {
            p->bail = TRUE;
            break;
        }
        oi = &short_opcode_info(op);
        switch (op) {
        case OP_goto: case OP_if_true: case OP_if_false: case OP_catch:
        case OP_gosub:
            tp_mark_target(p, pc + 1 + (int32_t)get_u32(bc + pc + 1));
            break;
        case OP_goto16:
            tp_mark_target(p, pc + 1 + (int16_t)get_u16(bc + pc + 1));
            break;
        case OP_goto8: case OP_if_true8: case OP_if_false8:
            tp_mark_target(p, pc + 1 + (int8_t)bc[pc + 1]);
            break;
        default:
            break;
        }
        pc += oi->size;
    }
    if (p->bail)
        return 0;

    nleaders = p->leader_count;
    p->leader_pc = (int *)ctx->Malloc(js_array_size(nleaders, sizeof(int)));
    p->leader_depth = (int *)ctx->Malloc(js_array_size(nleaders, sizeof(int)));
    p->leader_types = (JSStaticType *)ctx->Malloc(js_array_size(js_array_size(nleaders, p->cap), sizeof(JSStaticType)));
    p->queued = (uint8_t *)ctx->Mallocz(nleaders);
    p->work = (int *)ctx->Malloc(js_array_size(nleaders, sizeof(int)));
    st = (JSStaticType *)ctx->Malloc(js_array_size(p->cap, sizeof(JSStaticType)));
    if (!p->leader_pc || !p->leader_depth || !p->leader_types ||
        !p->queued || !p->work || !st) {
        ctx->Free(st);
        return -1;
    }
    for (pc = 0; pc < p->bc_len; pc++) {
        if (p->leader_of_pc[pc] >= 0)
            p->leader_pc[p->leader_of_pc[pc]] = pc;
    }
    for (i = 0; i < nleaders; i++)
        p->leader_depth[i] = -1;
    p->work_len = 0;

    /* fixed point: the entry has an empty stack */
    p->rewrite = FALSE;
    tp_merge(p, 0, 0, st);
    while (p->work_len > 0 && !p->bail) {
        int li = p->work[--p->work_len];
        p->queued[li] = 0;
        memcpy(st, &p->leader_types[li * p->cap], p->leader_depth[li] * sizeof(st[0]));
        tp_run_block(p, p->leader_pc[li], p->leader_depth[li], st);
    }

    /* rewrite the reachable blocks */
    if (!p->bail) {
        p->rewrite = TRUE;
        for (i = 0; i < nleaders && !p->bail; i++) {
            if (p->leader_depth[i] < 0)
                continue; /* unreachable */
            memcpy(st, &p->leader_types[i * p->cap], p->leader_depth[i] * sizeof(st[0]));
            tp_run_block(p, p->leader_pc[i], p->leader_depth[i], st);
        }
    }
    ctx->Free(st);
    return 0;
}

/* a value proven to be an f64 is stored into an i32: report it, naming what
   receives the value */
/* attach the source position of the instruction at err_pc to the pending exception */
static void tp_add_position(TypePass *p)
{
    JSFunctionDef *fd = p->fd;
    char fnbuf[ATOM_GET_STR_BUF_SIZE];
    int line, col;

    if (fd->strip_debug || !fd->pc2line.buf)
        return;
    line = find_line_num_buf(fd->pc2line.buf, fd->pc2line.size, p->err_pc, &col);
    if (line <= 0)
        return;
    build_backtrace(p->ctx, p->ctx->rt->current_exception,
                    JS_AtomGetStr(p->ctx, fnbuf, sizeof(fnbuf), fd->filename),
                    line, col, 0);
}

static int tp_report_error(TypePass *p)
{
    JSContext *ctx = p->ctx;
    JSFunctionDef *fd = p->fd;
    const uint8_t *bc = p->bc;
    int pc = p->err_pc + 1, op = pc < p->bc_len ? bc[pc] : 0, idx = -1;
    char fbuf[ATOM_GET_STR_BUF_SIZE], vbuf[ATOM_GET_STR_BUF_SIZE];
    const char *fname, *vname = "";
    const char *what = "value";

    if (p->err_arg >= 0) {
        fname = fd->func_name == JS_ATOM_NULL ? "<anonymous>" : JS_AtomGetStr(ctx, fbuf, sizeof(fbuf), fd->func_name);
        vname = JS_AtomGetStr(ctx, vbuf, sizeof(vbuf), p->err_callee);
        if (p->err_missing)
            ctx->ThrowSyntaxError("type error in '%s': missing argument %d in the call of '%s'",
                                  fname, p->err_arg + 1, vname);
        else
            ctx->ThrowSyntaxError("type error in '%s': cannot pass %s as argument %d of '%s' (%s parameter%s)",
                                  fname, tp_type_name(p->err_atype), p->err_arg + 1, vname,
                                  tp_type_name(p->err_ptype),
                                  p->err_ptype == JSStaticType::JS_TYPE_I32 && p->err_atype == JSStaticType::JS_TYPE_F64 ?
                                  ", use | 0 to convert" : "");
        tp_add_position(p);
        return -1;
    }

    if (op == OP_put_loc || op == OP_set_loc || op == OP_put_loc_check || op == OP_put_loc_check_init)
        idx = get_u16(bc + pc + 1);
    else if (op == OP_put_loc8 || op == OP_set_loc8)
        idx = bc[pc + 1];
    else if (op >= OP_put_loc0 && op <= OP_put_loc3)
        idx = op - OP_put_loc0;
    else if (op >= OP_set_loc0 && op <= OP_set_loc3)
        idx = op - OP_set_loc0;
    if (idx >= 0 && idx < fd->var_count) {
        what = "variable";
        vname = JS_AtomGetStr(ctx, vbuf, sizeof(vbuf), fd->vars[idx].var_name);
    } else if (op == OP_return) {
        what = "return value";
    }
    fname = fd->func_name == JS_ATOM_NULL ? "<anonymous>" : JS_AtomGetStr(ctx, fbuf, sizeof(fbuf), fd->func_name);
    ctx->ThrowSyntaxError("type error in '%s': cannot assign an f64 to the i32 %s%s%s (use | 0 to convert)",
                          fname, what, vname[0] ? " " : "", vname);
    tp_add_position(p);
    return -1;
}

/* Specialize the final bytecode of 'fd' using the static types. If the
   analysis gives up, the bytecode is left unchanged except for the opcodes
   already rewritten, which are always valid. */
static int js_resolve_types(JSContext *ctx, JSFunctionDef *fd, int stack_size)
{
    TypePass tp, *p = &tp;
    int ret;

    if (!(fd->js_mode & JS_MODE_TYPES) || fd->byte_code.size == 0)
        return 0;
    memset(p, 0, sizeof(*p));
    p->err_pc = -1;
    p->err_arg = -1;
    p->ctx = ctx;
    p->fd = fd;
    p->bc = fd->byte_code.buf;
    p->bc_len = fd->byte_code.size;
    ret = js_resolve_types_body(p, stack_size);
    if (ret == 0 && p->err_pc >= 0)
        ret = tp_report_error(p);
    ctx->Free(p->leader_of_pc);
    ctx->Free(p->leader_pc);
    ctx->Free(p->leader_depth);
    ctx->Free(p->leader_types);
    ctx->Free(p->queued);
    ctx->Free(p->work);
    return ret;
}
