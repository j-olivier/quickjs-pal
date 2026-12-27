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

/* global variable (closure variable 'idx'): a typed function declared at the
   top level of the script being compiled has a known signature */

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

/* simulate the instructions starting at 'pc' until the end of the basic
   block. 'st' contains the stack types and is modified. If p->rewrite is
   true, the opcodes are rewritten. */

/* a value proven to be an f64 is stored into an i32: report it, naming what
   receives the value */

/* Specialize the final bytecode of 'fd' using the static types. If the
   analysis gives up, the bytecode is left unchanged except for the opcodes
   already rewritten, which are always valid. */
