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

static void jsFreeTypeAliases(JSParseState *s)
{
    int i;
    for (i = 0; i < s->aliasCount; i++)
        s->context->FreeAtom(s->aliasName[i]);
    s->aliasCount = 0;
}

static int jsAddTypeAlias(JSParseState *s, JSAtom name, JSStaticType type)
{
    int i;
    for (i = 0; i < s->aliasCount; i++) {
        if (s->aliasName[i] == name) {
            s->aliasType[i] = type;
            return 0;
        }
    }
    if (s->aliasCount >= 32)
        return jsParseError(s, "too many type aliases");
    s->aliasName[s->aliasCount] = s->context->DupAtom(name);
    s->aliasType[s->aliasCount] = type;
    s->aliasCount++;
    return 0;
}

static int jsParseTypeInner(JSParseState *s, JSStaticType *ptype, int depth);
static int jsSkipTemplateType(JSParseState *s, int depth);

/* skip a balanced group starting at the current token ('(', '[' or '{'),
   which is consumed with its closing token */
static int jsSkipTypeGroup(JSParseState *s, int depth)
{
    int level = 0;
    if (depth > 32)
        return jsParseError(s, "type too deeply nested");
    for (;;) {
        int token = s->token.value;
        if (token == TOK_EOF)
            return jsParseError(s, "unterminated type");
        if (token == TOK_TEMPLATE) {
            if (jsSkipTemplateType(s, depth + 1))
                return -1;
            continue;
        }
        if (token == '(' || token == '[' || token == '{')
            level++;
        else if (token == ')' || token == ']' || token == '}')
            level--;
        if (nextToken(s))
            return -1;
        if (level == 0)
            return 0;
    }
}

/* a template literal type: `a${T}b${U}`. The current token is the first
   template part; the token after the literal is current on return. */
static int jsSkipTemplateType(JSParseState *s, int depth)
{
    JSStaticType t;
    while (s->token.value == TOK_TEMPLATE) {
        BOOL last = (s->token.u.str.sep == '`');
        if (nextToken(s))
            return -1;
        if (last)
            return 0;
        if (jsParseTypeInner(s, &t, depth + 1))
            return -1;
        if (s->token.value != '}')
            return jsParseError(s, "expected '}' after the template type");
        freeToken(s, &s->token);
        s->gotLf = FALSE;
        if (jsParseTemplatePart(s, s->buf_ptr))
            return -1;
    }
    return jsParseError(s, "unterminated template type");
}

/* the closing '>' of a type argument list; '>>' and '>>>' close several lists */
static int jsExpectTypeGt(JSParseState *s)
{
    if (s->token.value == '>')
        return nextToken(s);
    if (s->token.value == TOK_SAR) {
        s->token.value = '>';
        return 0;
    }
    if (s->token.value == TOK_SHR) {
        s->token.value = TOK_SAR;
        return 0;
    }
    return jsParseError(s, "'>' expected in the type");
}

static int jsSkipTypeArguments(JSParseState *s, int depth)
{
    JSStaticType t;
    if (nextToken(s))
        return -1;
    for (;;) {
        if (jsParseTypeInner(s, &t, depth + 1))
            return -1;
        if (s->token.value == ',') {
            if (nextToken(s))
                return -1;
            continue;
        }
        return jsExpectTypeGt(s);
    }
}

/* type parameters of a declaration: '<' T [extends C] [= D], ... '>'. The
   current token is '<'. */
static int jsSkipTypeParams(JSParseState *s)
{
    JSStaticType t;
    if (nextToken(s))
        return -1;
    for (;;) {
        /* modifiers: const, in, out */
        while (s->token.value == TOK_CONST ||
               ((s->token.value == TOK_IN ||
                 (s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_out)) &&
                peekToken(s, FALSE) == TOK_IDENT)) {
            if (nextToken(s))
                return -1;
        }
        if (s->token.value != TOK_IDENT)
            return jsParseError(s, "type parameter name expected");
        if (nextToken(s))
            return -1;
        if (s->token.value == TOK_EXTENDS) {
            if (nextToken(s) || jsParseTypeInner(s, &t, 1))
                return -1;
        }
        if (s->token.value == '=') {
            if (nextToken(s) || jsParseTypeInner(s, &t, 1))
                return -1;
        }
        if (s->token.value == ',') {
            if (nextToken(s))
                return -1;
            if (s->token.value == '>')
                return jsExpectTypeGt(s);
            continue;
        }
        return jsExpectTypeGt(s);
    }
}

/* '(' params ')' '=>' type: the current token is '(' */
static int jsSkipFunctionType(JSParseState *s, int depth)
{
    JSStaticType t;
    if (s->token.value != '(')
        return jsParseError(s, "'(' expected in the function type");
    if (jsSkipTypeGroup(s, depth))
        return -1;
    if (s->token.value != TOK_ARROW)
        return jsParseError(s, "'=>' expected in the function type");
    if (nextToken(s))
        return -1;
    return jsParseTypeInner(s, &t, depth + 1);
}

/* qualified name and type arguments after a type name */
static int jsSkipTypeTail(JSParseState *s, JSStaticType *ptype, int depth)
{
    while (s->token.value == '.' && !s->gotLf) {
        if (nextToken(s))
            return -1;
        if (s->token.value != TOK_IDENT)
            return jsParseError(s, "type name expected");
        *ptype = JSStaticType::JS_TYPE_NONE;
        if (nextToken(s))
            return -1;
    }
    if (s->token.value == '<' && !s->gotLf) {
        *ptype = JSStaticType::JS_TYPE_NONE;
        if (jsSkipTypeArguments(s, depth))
            return -1;
    }
    return 0;
}

/* can this token start a type? (distinguishes 'keyof T' from a type named keyof) */
static BOOL jsIsTypeStart(int token)
{
    switch (token) {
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
static int jsSkipTypePredicate(JSParseState *s, int depth)
{
    JSStaticType t;
    if (s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_is && !s->gotLf) {
        if (nextToken(s))
            return -1;
        return jsParseTypeInner(s, &t, depth + 1);
    }
    return 0;
}

static int jsParseTypePrimary(JSParseState *s, JSStaticType *ptype, int depth)
{
    JSStaticType type = JSStaticType::JS_TYPE_NONE;
    int token = s->token.value;

    if (depth > 32)
        return jsParseError(s, "type too deeply nested");
    if (token == '<') {
        /* generic function type: <T>(a: T) => U */
        if (jsSkipTypeParams(s) || jsSkipFunctionType(s, depth))
            return -1;
    } else if (token == TOK_NEW) {
        /* constructor type: new (a: T) => U */
        if (nextToken(s) || jsSkipFunctionType(s, depth))
            return -1;
    } else if (token == TOK_IDENT) {
        JSAtom atom = s->token.u.identifier.atom;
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
            for (i = 0; i < s->aliasCount; i++)
                if (s->aliasName[i] == atom)
                    type = s->aliasType[i];
        }
        if (nextToken(s))
            return -1;
        if (atom == JS_ATOM_keyof || atom == JS_ATOM_readonly || atom == JS_ATOM_unique ||
            atom == JS_ATOM_infer) {
            /* prefix type operators; a type that merely has this name otherwise */
            type = JSStaticType::JS_TYPE_NONE;
            if (jsIsTypeStart(s->token.value) && !s->gotLf) {
                if (jsParseTypePrimary(s, &type, depth + 1))
                    return -1;
                type = JSStaticType::JS_TYPE_NONE;
            }
        } else if (atom == JS_ATOM_abstract && s->token.value == TOK_NEW) {
            if (nextToken(s) || jsSkipFunctionType(s, depth))
                return -1;
            type = JSStaticType::JS_TYPE_NONE;
        } else if (atom == JS_ATOM_asserts && (s->token.value == TOK_IDENT || s->token.value == TOK_THIS) &&
                   !s->gotLf) {
            /* asserts x [is T] */
            if (nextToken(s) || jsSkipTypePredicate(s, depth))
                return -1;
            type = JSStaticType::JS_TYPE_NONE;
        } else if (s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_is && !s->gotLf) {
            /* x is T */
            if (jsSkipTypePredicate(s, depth))
                return -1;
            type = JSStaticType::JS_TYPE_NONE;
        } else {
            if (jsSkipTypeTail(s, &type, depth))
                return -1;
        }
    } else if (token == '(') {
        /* function type (a: T) => U, or a parenthesized type */
        if (jsSkipTypeGroup(s, depth))
            return -1;
        if (s->token.value == TOK_ARROW) {
            JSStaticType t;
            if (nextToken(s) || jsParseTypeInner(s, &t, depth + 1))
                return -1;
        }
        type = JSStaticType::JS_TYPE_NONE;
    } else if (token == '{' || token == '[') {
        if (jsSkipTypeGroup(s, depth))
            return -1;
    } else if (token == TOK_TEMPLATE) {
        if (jsSkipTemplateType(s, depth))
            return -1;
    } else if (token == '-') {
        if (nextToken(s))
            return -1;
        if (s->token.value != TOK_NUMBER)
            return jsParseError(s, "number expected in the literal type");
        if (nextToken(s))
            return -1;
    } else if (token == TOK_THIS) {
        if (nextToken(s) || jsSkipTypePredicate(s, depth))
            return -1;
    } else if (token == TOK_NULL || token == TOK_VOID || token == TOK_TRUE ||
               token == TOK_FALSE || token == TOK_STRING || token == TOK_NUMBER || token == TOK_CONST) {
        if (nextToken(s))
            return -1;
    } else if (token == TOK_TYPEOF || token == TOK_IMPORT) {
        if (nextToken(s))
            return -1;
        if (token == TOK_TYPEOF && s->token.value == TOK_IMPORT && nextToken(s))
            return -1;
        if (s->token.value == '(') {
            if (jsSkipTypeGroup(s, depth))
                return -1;
        } else if (s->token.value == TOK_IDENT || s->token.value == TOK_THIS) {
            if (nextToken(s))
                return -1;
        } else {
            return jsParseError(s, "name expected after typeof");
        }
        if (jsSkipTypeTail(s, &type, depth))
            return -1;
        type = JSStaticType::JS_TYPE_NONE;
    } else {
        return jsParseError(s, "type name expected");
    }
    *ptype = type;
    return 0;
}

/* parse a type; the current token is its first token */
static int jsParseTypeInner(JSParseState *s, JSStaticType *ptype, int depth)
{
    JSStaticType type, t;
    BOOL more = FALSE;

    if (depth > 32)
        return jsParseError(s, "type too deeply nested");
    if (s->token.value == '|' || s->token.value == '&') {
        more = TRUE;
        if (nextToken(s))
            return -1;
    }
    for (;;) {
        if (jsParseTypePrimary(s, &type, depth))
            return -1;
        while (s->token.value == '[' && !s->gotLf) {
            /* T[] or the indexed access T[K] */
            if (nextToken(s))
                return -1;
            if (s->token.value != ']') {
                if (jsParseTypeInner(s, &t, depth + 1))
                    return -1;
                if (s->token.value != ']')
                    return jsParseError(s, "']' expected in the type");
            }
            if (nextToken(s))
                return -1;
            type = JSStaticType::JS_TYPE_NONE;
        }
        if (s->token.value == '|' || s->token.value == '&') {
            more = TRUE;
            if (nextToken(s))
                return -1;
            continue;
        }
        break;
    }
    if (s->token.value == TOK_EXTENDS) {
        /* conditional type: A extends B ? C : D */
        if (nextToken(s) || jsParseTypeInner(s, &t, depth + 1))
            return -1;
        if (s->token.value != '?')
            return jsParseError(s, "'?' expected in the conditional type");
        if (nextToken(s) || jsParseTypeInner(s, &t, depth + 1))
            return -1;
        if (s->token.value != ':')
            return jsParseError(s, "':' expected in the conditional type");
        if (nextToken(s) || jsParseTypeInner(s, &t, depth + 1))
            return -1;
        more = TRUE;
    }
    *ptype = more ? JSStaticType::JS_TYPE_NONE : type;
    return 0;
}

/* parse the type after ':' or 'as'. The current token is that introducer. */
static int jsParseType(JSParseState *s, JSStaticType *ptype)
{
    if (nextToken(s))
        return -1;
    return jsParseTypeInner(s, ptype, 0);
}

/* 'type Name = T;' ("use types" mode). The current token is 'type'. */
static int jsParseTypeAliasDeclaration(JSParseState *s)
{
    JSAtom name;
    JSStaticType type;
    BOOL generic = FALSE;

    if (nextToken(s))
        return -1;
    name = s->context->DupAtom(s->token.u.identifier.atom);
    if (nextToken(s))
        goto fail;
    if (s->token.value == '<') {
        generic = TRUE;
        if (jsSkipTypeParams(s))
            goto fail;
    }
    if (s->token.value != '=') {
        jsParseError(s, "'=' expected in the type alias");
        goto fail;
    }
    if (jsParseType(s, &type))
        goto fail;
    if (generic)
        type = JSStaticType::JS_TYPE_NONE;
    if (jsAddTypeAlias(s, name, type))
        goto fail;
    s->context->FreeAtom(name);
    if (s->token.value == ';')
        return nextToken(s);
    return 0;
 fail:
    s->context->FreeAtom(name);
    return -1;
}

/* 'interface Name<T> extends A, B { ... }' ("use types" mode). The current token is 'interface'. */
static int jsParseInterfaceDeclaration(JSParseState *s)
{
    if (nextToken(s) || nextToken(s))
        return -1;
    if (s->token.value == '<' && jsSkipTypeParams(s))
        return -1;
    if (s->token.value == TOK_EXTENDS) {
        JSStaticType t;
        if (nextToken(s))
            return -1;
        for (;;) {
            if (jsParseTypePrimary(s, &t, 0))
                return -1;
            if (s->token.value != ',')
                break;
            if (nextToken(s))
                return -1;
        }
    }
    if (s->token.value != '{')
        return jsParseError(s, "'{' expected in the interface");
    return jsSkipTypeGroup(s, 0);
}

/* 'declare ...' ("use types" mode): an ambient declaration, skipped up to
   the closing ';', the closing '}' of its body, or the end of the line. The
   current token is 'declare'. */
static int jsParseDeclare(JSParseState *s)
{
    int depth = 0, token;
    BOOL first = TRUE;

    if (nextToken(s))
        return -1;
    for (;;) {
        token = s->token.value;
        if (token == TOK_EOF)
            return 0;
        if (token == ';' && depth == 0)
            return nextToken(s);
        if (token == '(' || token == '[' || token == '{')
            depth++;
        else if (token == ')' || token == ']' || token == '}')
            depth--;
        if (nextToken(s))
            return -1;
        if (depth == 0 && token == '}')
            return 0;
        if (depth == 0 && !first && s->gotLf && s->token.value != '{')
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

static int jsSkipMemberModifiers(JSParseState *s, int *pflags)
{
    for (;;) {
        int token = s->token.value, nt;
        BOOL isMod = FALSE, isAbs = FALSE, is_decl = FALSE;
        if (token == TOK_PUBLIC || token == TOK_PRIVATE || token == TOK_PROTECTED) {
            isMod = TRUE;
        } else if (token == TOK_IDENT) {
            JSAtom a = s->token.u.identifier.atom;
            if (a == JS_ATOM_readonly || a == JS_ATOM_override)
                isMod = TRUE;
            else if (a == JS_ATOM_abstract)
                isMod = isAbs = TRUE;
            else if (a == JS_ATOM_declare)
                isMod = is_decl = TRUE;
        }
        if (!isMod)
            return 0;
        nt = peekToken(s, FALSE);
        if (nt == ';' || nt == '}' || nt == '(' || nt == '=' || nt == ':' || nt == '?' ||
            nt == '!' || nt == '<' || nt == ',' || nt == ')' || nt == 0)
            return 0;
        if (isAbs)
            *pflags |= CM_ABSTRACT;
        if (is_decl)
            *pflags |= CM_DECLARE;
        if (nextToken(s))
            return -1;
    }
}

/* 'e as T' and 'e satisfies T': the current token is 'as' or 'satisfies'.
   'as i32' and 'as f64' convert the value (convert is TRUE), every other cast
   and every 'satisfies' is erased. */
static void jsEmitCast(JSParseState *s, JSStaticType type, BOOL convert, const uint8_t *asPointer)
{
    if (!convert) {
        /* erased */
    } else if (type == JSStaticType::JS_TYPE_I32) {
        emitU32(s, 0);
        emitSourcePosition(s, asPointer);
        emitOther(s);
    } else if (type == JSStaticType::JS_TYPE_F64) {
        emitOther(s);
    }
}

static int jsParseAsCast(JSParseState *s, BOOL convert)
{
    JSStaticType type;
    const uint8_t *asPointer = s->token.pointer;
    if (jsParseType(s, &type))
        return -1;
    jsEmitCast(s, type, convert, asPointer);
    return 0;
}

/* append the opcode(s) checking that a value has the given static type */
static inline void tpPutCheck(DynBuf *byteCode, JSStaticType t)
{
    switch (t) {
    case JSStaticType::JS_TYPE_I32: rsOperation(byteCode, OP_check_i32); break;
    case JSStaticType::JS_TYPE_F64: rsOperation(byteCode, OP_check_f64); break;
    default:
        rsOperation(byteCode, OP_check_type);
        rsFlag(byteCode, (uint8_t)t);
        break;
    }
}

/* the current token is ':' : skip the type annotation (js_parse_type
   consumes the ':') */
static int jsSkipColonType(JSParseState *s)
{
    JSStaticType t;
    return jsParseType(s, &t);
}

/* parse the type annotation of a let/const declaration. The current token
   is ':'. */
static int jsParseVariableType(JSParseState *s, int token, JSAtom name)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    JSStaticType type;
    int index;

    if (!(functionDefinition->jsMode & JS_MODE_TYPES))
        return jsParseError(s, "type annotations require the \"use types\" directive");
    if (jsParseType(s, &type))
        return -1;
    /* the annotation is erased (not checked) for var, for global scope
       variables and for declarations without an initializer */
    if (token != TOK_LET && token != TOK_CONST)
        return 0;
    index = findLexicalDeclaration(s->context, functionDefinition, name, functionDefinition->scopeFirst, FALSE);
    if (index < 0 || index >= GLOBAL_VAR_OFFSET)
        return 0;
    if (s->token.value != '=')
        return 0;
    functionDefinition->variables[index].var_type = type;
    return 0;
}

/* called when the function body starts (after the directives): check that
   the annotations are allowed and check the type of the arguments */
static int jsParseTypedPrologue(JSParseState *s, JSFunctionDef *functionDefinition)
{
    int i;

    if (!functionDefinition->hasTypedArguments && functionDefinition->returnValueType == JSStaticType::JS_TYPE_NONE)
        return 0;
    if (!(functionDefinition->jsMode & JS_MODE_TYPES))
        return jsParseError(s, "type annotations require the \"use types\" directive");
    for (i = 0; i < functionDefinition->arg_count; i++) {
        JSStaticType type = functionDefinition->arguments[i].var_type;
        if (type == JSStaticType::JS_TYPE_NONE)
            continue;
        emitU16(s, i);
        emitU16(s, i);
    }
    return 0;
}

/* ---- data flow analysis ---- */

/* lattice: NONE (unknown) > F64 (number) > INT (integer valued number, range
   checked when stored) > I32 */
static inline bool tpIsInt(JSStaticType t)
{
    return t == JSStaticType::JS_TYPE_I32 || t == JSStaticType::JS_TYPE_INT;
}

static inline bool tpIsNumber(JSStaticType t)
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

static inline bool tpIsFunction(JSStaticType t)
{
    return (uint8_t)t >= TP_FUNC_BASE;
}

/* signature of a typed function declaration, 0 if it has none */
static uint64_t tpPackSignature(const JSFunctionDef *functionDefinition)
{
    uint64_t sig;
    int i;
    if (!(functionDefinition->jsMode & JS_MODE_TYPES) || functionDefinition->functionKind != JS_FUNC_NORMAL ||
        !functionDefinition->hasSimpleParameterList || functionDefinition->arg_count > TP_SIG_MAX_ARGS)
        return 0;
    if (!functionDefinition->hasTypedArguments && functionDefinition->returnValueType == JSStaticType::JS_TYPE_NONE)
        return 0;
    /* flag, 4 bits of return type, 4 bits of argument count, 4 bits per argument type */
    sig = (1ULL << 63) | (uint64_t)functionDefinition->returnValueType | ((uint64_t)functionDefinition->arg_count << 4);
    for (i = 0; i < functionDefinition->arg_count; i++)
        sig |= (uint64_t)functionDefinition->arguments[i].var_type << (8 + 4 * i);
    return sig;
}

static inline JSStaticType typeJoin(JSStaticType a, JSStaticType b)
{
    if (a == b)
        return a;
    if (tpIsInt(a) && tpIsInt(b))
        return JSStaticType::JS_TYPE_INT;
    if (tpIsNumber(a) && tpIsNumber(b))
        return JSStaticType::JS_TYPE_F64;
    return JSStaticType::JS_TYPE_NONE;
}

typedef struct TypePass {
    JSContext *context;
    JSFunctionDef *functionDefinition;
    uint8_t *byteCode;
    int byteCodeLength;
    int cap;                /* max stack depth + 1 */
    int32_t *leaderOfProgramCounter;  /* index in the leader tables or -1 */
    int leaderCount;
    int *leaderProgramCounter;
    int *leaderDepth;      /* -1 if no state yet */
    JSStaticType *leaderTypes;  /* cap entries per leader */
    uint8_t *queued;
    int *work;
    int workLength;
    BOOL bail;              /* the analysis gave up: do not rewrite anything */
    BOOL rewrite;
    int errorProgramCounter;             /* first proven type error, or -1 */
    int errorMissing;        /* the argument err_arg is missing, not mistyped */
    JSStaticType errorPtype, errorAtype; /* parameter and argument types of a mistyped argument */
    int errorArgument;            /* >= 0: argument of a call to err_callee, else a store */
    JSAtom errorCallee;
    uint64_t calleeSignature[TP_MAX_CALLEES];
    JSAtom callee_name[TP_MAX_CALLEES];
    int ncallees;
} TypePass;

/* global variable (closure variable 'idx'): a typed function declared at the
   top level of the script being compiled has a known signature */

static const char *tpTypeName(JSStaticType t)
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
static BOOL tpArgumentMismatch(JSStaticType pt, JSStaticType at)
{
    if (pt == JSStaticType::JS_TYPE_NONE || at == JSStaticType::JS_TYPE_NONE ||
        (uint8_t)at >= TP_FUNC_BASE)
        return FALSE;
    if (pt == JSStaticType::JS_TYPE_I32)
        return at == JSStaticType::JS_TYPE_F64 || !(tpIsNumber(at));
    if (pt == JSStaticType::JS_TYPE_F64)
        return !tpIsNumber(at);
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
