/*
 * QuickJS Javascript Engine
 *
 * expression, function and class parser
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* Note: all the fields are already sealed except length */
static int sealTemplateObject(JSContext *context, JSValueConst object)
{
    JSObject *p;
    JSShapeProperty *shapeProperty;

    p = JS_VALUE_GET_OBJ(object);
    shapeProperty = findOwnProperty1(p, JS_ATOM_length);
    if (shapeProperty) {
        if (jsUpdatePropertyFlags(context, p, &shapeProperty,
                                     shapeProperty->flags & ~(JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE)))
            return -1;
    }
    p->extensible = FALSE;
    return 0;
}

static __exception int jsParseTemplate(JSParseState *s, int call, int *argumentCount)
{
    JSContext *context = s->context;
    JSValue rawArray, templateObject;
    JSToken cooked;
    int depth, returnValue;

    rawArray = JS_UNDEFINED; /* avoid warning */
    templateObject = JS_UNDEFINED; /* avoid warning */
    if (call) {
        /* Create a template object: an array of cooked strings */
        /* Create an array of raw strings and store it to the raw property */
        templateObject = context->NewArray();
        if (JS_IsException(templateObject))
            return -1;
        //        pool_idx = s->cur_func->cpool_count;
        returnValue = emitPushConst(s, templateObject, 0);
        context->FreeValue(templateObject);
        if (returnValue)
            return -1;
        rawArray = context->NewArray();
        if (JS_IsException(rawArray))
            return -1;
        if (context->DefinePropertyValue(templateObject, JS_ATOM_raw,
                                   rawArray, JS_PROP_THROW) < 0) {
            return -1;
        }
    }

    depth = 0;
    while (s->token.value == TOK_TEMPLATE) {
        const uint8_t *p = s->token.pointer + 1;
        cooked = s->token;
        if (call) {
            if (context->DefinePropertyValueUint32(rawArray, depth,
                                             context->DupValue(s->token.u.str.str),
                                             JS_PROP_ENUMERABLE | JS_PROP_THROW) < 0) {
                return -1;
            }
            /* re-parse the string with escape sequences but do not throw a
               syntax error if it contains invalid sequences
             */
            if (jsParseString(s, '`', FALSE, p, &cooked, &p)) {
                cooked.u.str.str = JS_UNDEFINED;
            }
            if (context->DefinePropertyValueUint32(templateObject, depth,
                                             cooked.u.str.str,
                                             JS_PROP_ENUMERABLE | JS_PROP_THROW) < 0) {
                return -1;
            }
        } else {
            JSString *str;
            /* re-parse the string with escape sequences and throw a
               syntax error if it contains invalid sequences
             */
            context->FreeValue(s->token.u.str.str);
            s->token.u.str.str = JS_UNDEFINED;
            if (jsParseString(s, '`', TRUE, p, &cooked, &p))
                return -1;
            str = JS_VALUE_GET_STRING(cooked.u.str.str);
            if (str->length != 0 || depth == 0) {
                returnValue = emitPushConst(s, cooked.u.str.str, 1);
                s->context->FreeValue(cooked.u.str.str);
                if (returnValue)
                    return -1;
                if (depth == 0) {
                    if (s->token.u.str.sep == '`')
                        goto done1;
                } else {
                    emitOther(s);
                }
                depth++;
            } else {
                s->context->FreeValue(cooked.u.str.str);
            }
        }
        if (s->token.u.str.sep == '`')
            goto done;
        if (nextToken(s))
            return -1;
        if (jsParseExpression(s))
            return -1;
        /* XXX: should instead add OP_to_string and OP_concat so that
           all the strings can be concatenated at the end (faster) */
        if (!call) {
            /* ToString right away, before the next substitution is evaluated
               (ECMA-262 13.2.8.6). OP_to_propkey keeps a symbol, which
               OP_add then rejects, as ToString does. */
            emitOther(s);
            emitOther(s);
        }
        depth++;
        if (s->token.value != '}') {
            return jsParseError(s, "expected '}' after template expression");
        }
        freeToken(s, &s->token);
        /* Resume TOK_TEMPLATE parsing (s->token.line_num and
         * s->token.ptr are OK) */
        s->gotLf = FALSE;
        if (jsParseTemplatePart(s, s->buf_ptr))
            return -1;
    }
    return jsParseExpect(s, TOK_TEMPLATE);

 done:
    if (call) {
        /* Seal the objects */
        sealTemplateObject(context, rawArray);
        sealTemplateObject(context, templateObject);
        *argumentCount = depth + 1;
    }
 done1:
    return nextToken(s);
}


#define PROP_TYPE_IDENT 0
#define PROP_TYPE_VAR   1
#define PROP_TYPE_GET   2
#define PROP_TYPE_SET   3
#define PROP_TYPE_STAR  4
#define PROP_TYPE_ASYNC 5
#define PROP_TYPE_ASYNC_STAR 6

#define PROP_TYPE_PRIVATE (1 << 4)

static BOOL tokenIsIdentifier(int token)
{
    /* Accept keywords and reserved words as property names */
    return (token == TOK_IDENT ||
            (token >= TOK_FIRST_KEYWORD &&
             token <= TOK_LAST_KEYWORD));
}

/* if the property is an expression, name = JS_ATOM_NULL */
static int __exception jsParsePropertyName(JSParseState *s,
                                              JSAtom *pname,
                                              BOOL allowMethod, BOOL allowVariable,
                                              BOOL allowPrivate)
{
    int is_private = 0;
    BOOL isNonReservedIdentifier;
    JSAtom name;
    int propertyType;

    propertyType = PROP_TYPE_IDENT;
    if (allowMethod) {
        /* if allow_private is true (for class field parsing) and
           get/set is following by ';' (or LF with ASI), then it
           is a field name */
        if (tokenIsPseudoKeyword(s, JS_ATOM_get) ||
            tokenIsPseudoKeyword(s, JS_ATOM_set)) {
            /* get x(), set x() */
            name = s->context->DupAtom(s->token.u.identifier.atom);
            if (nextToken(s))
                goto fail1;
            if (s->token.value == ':' || s->token.value == ',' ||
                s->token.value == '}' || s->token.value == '(' ||
                s->token.value == '=' ||
                ((s->token.value == ';' || s->token.value == '*') &&
                 allowPrivate)) {
                isNonReservedIdentifier = TRUE;
                goto identifierFound;
            }
            propertyType = PROP_TYPE_GET + (name == JS_ATOM_set);
            s->context->FreeAtom(name);
        } else if (s->token.value == '*') {
            if (nextToken(s))
                goto fail;
            propertyType = PROP_TYPE_STAR;
        } else if (tokenIsPseudoKeyword(s, JS_ATOM_async) &&
                   peekToken(s, TRUE) != '\n') {
            name = s->context->DupAtom(s->token.u.identifier.atom);
            if (nextToken(s))
                goto fail1;
            if (s->token.value == ':' || s->token.value == ',' ||
                s->token.value == '}' || s->token.value == '(' ||
                s->token.value == '=') {
                isNonReservedIdentifier = TRUE;
                goto identifierFound;
            }
            s->context->FreeAtom(name);
            if (s->token.value == '*') {
                if (nextToken(s))
                    goto fail;
                propertyType = PROP_TYPE_ASYNC_STAR;
            } else {
                propertyType = PROP_TYPE_ASYNC;
            }
        }
    }

    if (tokenIsIdentifier(s->token.value)) {
        /* variable can only be a non-reserved identifier */
        isNonReservedIdentifier =
            (s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved);
        /* keywords and reserved words have a valid atom */
        name = s->context->DupAtom(s->token.u.identifier.atom);
        if (nextToken(s))
            goto fail1;
    identifierFound:
        if (isNonReservedIdentifier &&
            propertyType == PROP_TYPE_IDENT && allowVariable) {
            if (!(s->token.value == ':' ||
                  (s->token.value == '(' && allowMethod) ||
                  (s->token.value == '<' && allowMethod &&
                   (s->currentFunction->jsMode & JS_MODE_TYPES)))) {
                propertyType = PROP_TYPE_VAR;
            }
        }
    } else if (s->token.value == TOK_STRING) {
        name = s->context->ValueToAtom(s->token.u.str.str);
        if (name == JS_ATOM_NULL)
            goto fail;
        if (nextToken(s))
            goto fail1;
    } else if (s->token.value == TOK_NUMBER) {
        JSValue value;
        value = s->token.u.number.value;
        name = s->context->ValueToAtom(value);
        if (name == JS_ATOM_NULL)
            goto fail;
        if (nextToken(s))
            goto fail1;
    } else if (s->token.value == '[') {
        if (nextToken(s))
            goto fail;
        if (jsParseAssignExpression(s))
            goto fail;
        if (jsParseExpect(s, ']'))
            goto fail;
        name = JS_ATOM_NULL;
    } else if (s->token.value == TOK_PRIVATE_NAME && allowPrivate) {
        name = s->context->DupAtom(s->token.u.identifier.atom);
        if (nextToken(s))
            goto fail1;
        is_private = PROP_TYPE_PRIVATE;
    } else {
        goto invalidProperty;
    }
    if (propertyType != PROP_TYPE_IDENT && propertyType != PROP_TYPE_VAR &&
        s->token.value != '(') {
        s->context->FreeAtom(name);
    invalidProperty:
        jsParseError(s, "invalid property name");
        goto fail;
    }
    *pname = name;
    return propertyType | is_private;
 fail1:
    s->context->FreeAtom(name);
 fail:
    *pname = JS_ATOM_NULL;
    return -1;
}

typedef struct JSParsePos {
    BOOL gotLf;
    const uint8_t *pointer;
} JSParsePos;

static int jsParseGetPosition(JSParseState *s, JSParsePos *stackPointer)
{
    stackPointer->pointer = s->token.pointer;
    stackPointer->gotLf = s->gotLf;
    return 0;
}

static __exception int jsParseSeekToken(JSParseState *s, const JSParsePos *stackPointer)
{
    int returnValue;
    s->buf_ptr = stackPointer->pointer;
    s->gotLf = stackPointer->gotLf;
    returnValue = nextToken(s);
    /* the line terminator before the token is not seen again: restore it */
    if (stackPointer->gotLf)
        s->gotLf = TRUE;
    return returnValue;
}

/* "use types" mode: the current token is '<' after a callee. Return 1 if it
   starts explicit type arguments (f<i32>(x)), that is a balanced <...> made
   of type tokens and followed by '(', else 0. The position is restored. */
static int jsIsTypeCall(JSParseState *s)
{
    JSParsePos position;
    int depth = 1, returnValue = 0;

    jsParseGetPosition(s, &position);
    while (depth > 0) {
        if (nextToken(s))
            goto done;
        switch (s->token.value) {
        case '<': depth++; break;
        case '>': depth--; break;
        case TOK_SAR: depth -= 2; break;
        case TOK_SHR: depth -= 3; break;
        case TOK_IDENT: case TOK_NUMBER: case TOK_STRING: case TOK_NULL:
        case TOK_VOID: case '.': case ',': case '[': case ']': case '|': case '&':
            break;
        default:
            goto done;
        }
    }
    if (depth == 0 && nextToken(s) == 0 && s->token.value == '(')
        returnValue = 1;
 done:
    if (jsParseSeekToken(s, &position))
        return -1;
    return returnValue;
}

static int jsParseSkipParensToken(JSParseState *s, int *pbits, BOOL noLineTerminator);

/* "use types" mode: the current token is '[' in a class body. Return 1 for an
   index signature '[key: T]: U', 0 for a computed member name. */
static int jsIsIndexSignature(JSParseState *s)
{
    JSParsePos position;
    int returnValue = 0;

    jsParseGetPosition(s, &position);
    if (nextToken(s))
        return -1;
    if (s->token.value == TOK_IDENT) {
        if (nextToken(s))
            return -1;
        returnValue = (s->token.value == ':');
    }
    if (jsParseSeekToken(s, &position))
        return -1;
    return returnValue;
}

/* "use types" mode: the current token is the '<' or '(' that starts the
   signature of a method or function. Return 1 if no body follows (overload,
   abstract or ambient signature), 0 if there is one, -1 on error. The position
   is restored. */
static int jsSignatureWithoutBody(JSParseState *s)
{
    JSParsePos position;
    JSStaticType t;
    int returnValue;

    jsParseGetPosition(s, &position);
    if (s->token.value == '<' && jsSkipTypeParams(s))
        return -1;
    if (s->token.value != '(' || jsSkipTypeGroup(s, 0))
        return -1;
    if (s->token.value == ':' && jsParseType(s, &t))
        return -1;
    returnValue = (s->token.value != '{');
    if (jsParseSeekToken(s, &position))
        return -1;
    return returnValue;
}

/* The current token is '(' or '<', at the start of a possible arrow function.
   Return TRUE if it is an arrow function: '(...) =>' and, in "use types"
   mode, '<T>(...) =>' and '(...): R =>'. The position is restored. */
static BOOL jsIsArrowParams(JSParseState *s)
{
    JSContext *context = s->context;
    JSParsePos position;
    JSStaticType t;
    BOOL returnValue = FALSE;

    if (s->token.value == '(') {
        int tk = jsParseSkipParensToken(s, NULL, TRUE);
        if (tk == TOK_ARROW)
            return TRUE;
        if (tk != ':' || !(s->currentFunction->jsMode & JS_MODE_TYPES))
            return FALSE;
    } else if (!(s->currentFunction->jsMode & JS_MODE_TYPES)) {
        return FALSE;
    }
    jsParseGetPosition(s, &position);
    if (s->token.value == '<' && jsSkipTypeParams(s))
        goto fail;
    if (s->token.value != '(')
        goto restore;
    if (jsSkipTypeGroup(s, 0))
        goto fail;
    if (s->token.value == ':' && jsParseType(s, &t))
        goto fail;
    returnValue = (s->token.value == TOK_ARROW);
    goto restore;
 fail:
    /* not a type: the text is an expression, drop the speculative error */
    context->FreeValue(context->GetException());
 restore:
    if (jsParseSeekToken(s, &position))
        return FALSE;
    return returnValue;
}

/* return TRUE if a regexp literal is allowed after this token */
static BOOL isRegexpAllowed(int token)
{
    switch (token) {
    case TOK_NUMBER:
    case TOK_STRING:
    case TOK_REGEXP:
    case TOK_DEC:
    case TOK_INC:
    case TOK_NULL:
    case TOK_FALSE:
    case TOK_TRUE:
    case TOK_THIS:
    case TOK_PRIVATE_NAME:
    case ')':
    case ']':
    case '}': /* XXX: regexp may occur after */
    case TOK_TEMPLATE: /* complete template literal; "${" is handled by the caller */
    case TOK_IDENT:
        return FALSE;
    default:
        return TRUE;
    }
}

#define SKIP_HAS_SEMI       (1 << 0)
#define SKIP_HAS_ELLIPSIS   (1 << 1)
#define SKIP_HAS_ASSIGNMENT (1 << 2)

static BOOL hasLfInRange(const uint8_t *p1, const uint8_t *p2)
{
    const uint8_t *temporary;
    if (p1 > p2) {
        temporary = p1;
        p1 = p2;
        p2 = temporary;
    }
    return (memchr(p1, '\n', p2 - p1) != NULL);
}

/* XXX: improve speed with early bailout */
/* XXX: no longer works if regexps are present. Could use previous
   regexp parsing heuristics to handle most cases */
static int jsParseSkipGroup(JSParseState *s, int *pbits, BOOL noLineTerminator,
                               JSParsePos *endpos);

static int jsParseSkipParensToken(JSParseState *s, int *pbits, BOOL noLineTerminator)
{
    return jsParseSkipGroup(s, pbits, noLineTerminator, NULL);
}

/* same, and report the position of the token that follows the group */
static int jsParseSkipGroup(JSParseState *s, int *pbits, BOOL noLineTerminator,
                               JSParsePos *endpos)
{
    char state[256];
    size_t level = 0;
    JSParsePos position;
    int lastToken, token = TOK_EOF;
    int c, tokenLength, bits = 0;
    const uint8_t *lastTokenPointer;
    
    /* protect from underflow */
    state[level++] = 0;

    jsParseGetPosition(s, &position);
    lastToken = 0;
    for (;;) {
        switch(s->token.value) {
        case '(':
        case '[':
        case '{':
            if (level >= sizeof(state))
                goto done;
            state[level++] = s->token.value;
            break;
        case ')':
            if (state[--level] != '(')
                goto done;
            break;
        case ']':
            if (state[--level] != '[')
                goto done;
            break;
        case '}':
            c = state[--level];
            if (c == '`') {
                /* continue the parsing of the template */
                freeToken(s, &s->token);
                /* Resume TOK_TEMPLATE parsing (s->token.line_num and
                 * s->token.ptr are OK) */
                s->gotLf = FALSE;
                if (jsParseTemplatePart(s, s->buf_ptr))
                    goto done;
                goto handleTemplate;
            } else if (c != '{') {
                goto done;
            }
            break;
        case TOK_TEMPLATE:
        handleTemplate:
            if (s->token.u.str.sep != '`') {
                /* '${' inside the template : closing '}' and continue
                   parsing the template */
                if (level >= sizeof(state))
                    goto done;
                state[level++] = '`';
                lastToken = '('; /* regexp allowed after it */
            }
            break;
        case TOK_EOF:
            goto done;
        case ';':
            if (level == 2) {
                bits |= SKIP_HAS_SEMI;
            }
            break;
        case TOK_ELLIPSIS:
            if (level == 2) {
                bits |= SKIP_HAS_ELLIPSIS;
            }
            break;
        case '=':
            bits |= SKIP_HAS_ASSIGNMENT;
            break;

        case TOK_DIV_ASSIGN:
            tokenLength = 2;
            goto parseRegexp;
        case '/':
            tokenLength = 1;
        parseRegexp:
            if (isRegexpAllowed(lastToken)) {
                s->buf_ptr -= tokenLength;
                if (jsParseRegexp(s)) {
                    /* XXX: should clear the exception */
                    goto done;
                }
            }
            break;
        }
        /* last_tok is only used to recognize regexps */
        if (s->token.value == TOK_IDENT &&
            (tokenIsPseudoKeyword(s, JS_ATOM_of) ||
             tokenIsPseudoKeyword(s, JS_ATOM_yield))) {
            lastToken = TOK_OF;
        } else {
            lastToken = s->token.value;
        }
        lastTokenPointer = s->token.pointer;
        if (nextToken(s)) {
            /* XXX: should clear the exception generated by next_token() */
            break;
        }
        if (level <= 1) {
            token = s->token.value;
            if (tokenIsPseudoKeyword(s, JS_ATOM_of))
                token = TOK_OF;
            if (noLineTerminator && hasLfInRange(lastTokenPointer, s->token.pointer))
                token = '\n';
            break;
        }
    }
 done:
    if (pbits) {
        *pbits = bits;
    }
    if (endpos)
        jsParseGetPosition(s, endpos);
    if (jsParseSeekToken(s, &position))
        return -1;
    return token;
}

static void setObjectName(JSParseState *s, JSAtom name)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    int opcode;

    opcode = getPreviousOpcode(functionDefinition);
    if (opcode == OP_set_name) {
        /* XXX: should free atom after OP_set_name? */
        functionDefinition->lastOperation = -1;
        emitOperation(s, OP_set_name);
        emitAtom(s, name);
    } else if (opcode == OP_set_class_name) {
        functionDefinition->lastOperation = -1;
    }
}

static void setObjectNameComputed(JSParseState *s)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    int opcode;

    opcode = getPreviousOpcode(functionDefinition);
    if (opcode == OP_set_name) {
        /* XXX: should free atom after OP_set_name? */
        functionDefinition->lastOperation = -1;
        emitOperation(s, OP_set_name_computed);
    } else if (opcode == OP_set_class_name) {
        functionDefinition->lastOperation = -1;
    }
}

static __exception int jsParseObjectLiteral(JSParseState *s)
{
    JSAtom name = JS_ATOM_NULL;
    const uint8_t *startPointer;
    int propertyType;
    BOOL hasPrototype;

    if (nextToken(s))
        goto fail;
    /* XXX: add an initial length that will be patched back */
    emitOther(s);
    hasPrototype = FALSE;
    while (s->token.value != '}') {
        /* specific case for getter/setter */
        startPointer = s->token.pointer;

        if (s->token.value == TOK_ELLIPSIS) {
            if (nextToken(s))
                return -1;
            if (jsParseAssignExpression(s))
                return -1;
            emitOther(s);  /* dummy excludeList */
            emitU8(s, 2 | (1 << 2) | (0 << 5));
            emitOther(s); /* pop excludeList */
            emitOther(s); /* pop src object */
            goto next;
        }

        propertyType = jsParsePropertyName(s, &name, TRUE, TRUE, FALSE);
        if (propertyType < 0)
            goto fail;

        if (s->token.value == '<' && (s->currentFunction->jsMode & JS_MODE_TYPES) &&
            propertyType != PROP_TYPE_VAR && jsSkipTypeParams(s))
            goto fail;
        if (propertyType == PROP_TYPE_VAR) {
            /* shortcut for x: x */
            emitOperation(s, OP_scope_get_var);
            emitAtom(s, name);
            emitU16(s, s->currentFunction->scopeLevel);
            emitAtom(s, name);
        } else if (s->token.value == '(') {
            BOOL isGetset = (propertyType == PROP_TYPE_GET ||
                              propertyType == PROP_TYPE_SET);
            JSParseFunctionEnum func_type;
            JSFunctionKindEnum functionKind;
            int operationFlags;

            functionKind = JS_FUNC_NORMAL;
            if (isGetset) {
                func_type = (JSParseFunctionEnum)((int)JSParseFunctionEnum::JS_PARSE_FUNC_GETTER + propertyType - PROP_TYPE_GET);
            } else {
                func_type = JSParseFunctionEnum::JS_PARSE_FUNC_METHOD;
                if (propertyType == PROP_TYPE_STAR)
                    functionKind = JS_FUNC_GENERATOR;
                else if (propertyType == PROP_TYPE_ASYNC)
                    functionKind = JS_FUNC_ASYNC;
                else if (propertyType == PROP_TYPE_ASYNC_STAR)
                    functionKind = JS_FUNC_ASYNC_GENERATOR;
            }
            if (jsParseFunctionDeclaration(s, func_type, functionKind, JS_ATOM_NULL,
                                       startPointer))
                goto fail;
            if (name == JS_ATOM_NULL) {
                emitOther(s);
            } else {
                emitAtom(s, name);
            }
            if (isGetset) {
                operationFlags = OP_DEFINE_METHOD_GETTER +
                    propertyType - PROP_TYPE_GET;
            } else {
                operationFlags = OP_DEFINE_METHOD_METHOD;
            }
            emitU8(s, operationFlags | OP_DEFINE_METHOD_ENUMERABLE);
        } else {
            if (name == JS_ATOM_NULL) {
                /* must be done before evaluating expr */
                emitOther(s);
            }
            if (jsParseExpect(s, ':'))
                goto fail;
            if (jsParseAssignExpression(s))
                goto fail;
            if (name == JS_ATOM_NULL) {
                setObjectNameComputed(s);
                emitOther(s);
                emitOther(s);
            } else if (name == JS_ATOM___proto__) {
                if (hasPrototype) {
                    jsParseError(s, "duplicate __proto__ property name");
                    goto fail;
                }
                emitOther(s);
                hasPrototype = TRUE;
            } else {
                setObjectName(s, name);
                emitAtom(s, name);
            }
        }
        s->context->FreeAtom(name);
    next:
        name = JS_ATOM_NULL;
        if (s->token.value != ',')
            break;
        if (nextToken(s))
            goto fail;
    }
    if (jsParseExpect(s, '}'))
        goto fail;
    return 0;
 fail:
    s->context->FreeAtom(name);
    return -1;
}

/* allow the 'in' binary operator */
#define PF_IN_ACCEPTED  (1 << 0)
/* allow function calls parsing in js_parse_postfix_expr() */
#define PF_POSTFIX_CALL (1 << 1)
/* allow the exponentiation operator in js_parse_unary() */
#define PF_POW_ALLOWED  (1 << 2)
/* forbid the exponentiation operator in js_parse_unary() */
#define PF_POW_FORBIDDEN (1 << 3)

static __exception int jsParsePostfixExpression(JSParseState *s, int parseFlags);
static void emitClassFieldInitialize(JSParseState *s);
static JSFunctionDef *jsNewFunctionDefinition(JSContext *context,
                                          JSFunctionDef *parent,
                                          BOOL isEval,
                                          BOOL isFunctionExpression,
                                          const char *filename,
                                          const uint8_t *sourcePointer,
                                          GetLineColCache *getLineColCache);
static void jsFreeFunctionDefinition(JSContext *context, JSFunctionDef *functionDefinition);
static void emitReturn(JSParseState *s, BOOL hasval);

static __exception int jsParseLeftHandSideExpression(JSParseState *s)
{
    return jsParsePostfixExpression(s, PF_POSTFIX_CALL);
}

static int jsCodegenSynth(JSParseState *s, JSFunctionDef *functionDefinition, int kind, JSAtom priv);

static __exception int jsParseClassDefaultConstructor(JSParseState *s,
                                                   BOOL hasSuper,
                                                   JSFunctionDef **pfd)
{
    JSParseFunctionEnum func_type;
    JSFunctionDef *functionDefinition = s->currentFunction;
    int index;

    functionDefinition = jsNewFunctionDefinition(s->context, functionDefinition, FALSE, FALSE, s->filename,
                             s->token.pointer, &s->getLineColCache);
    if (!functionDefinition)
        return -1;

    s->currentFunction = functionDefinition;
    functionDefinition->hasHomeObject = TRUE;
    functionDefinition->superAllowed = TRUE;
    functionDefinition->hasPrototype = FALSE;
    functionDefinition->hasThisBinding = TRUE;
    functionDefinition->newTargetAllowed = TRUE;

    /* enter body scope */
    if (push_scope(s) < 0) {
        jsFreeFunctionDefinition(s->context, functionDefinition);
        return -1;
    }
    
    functionDefinition->bodyScope = functionDefinition->scopeLevel;
    if (hasSuper) {
        functionDefinition->isDerivedClassConstructor = TRUE;
        functionDefinition->superCallAllowed = TRUE;
        functionDefinition->argumentsAllowed = TRUE;
        functionDefinition->hasArgumentsBinding = TRUE;
        func_type = JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR;
        emitOther(s);
        // TODO(bnoordhuis) roll into OP_init_ctor
        emitOperation(s, OP_scope_put_var_init);
        emitAtom(s, JS_ATOM_this);
        emitU16(s, 0);
        emitClassFieldInitialize(s);
    } else {
        func_type = JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR;
        /* error if not invoked as a constructor */
        emitOther(s);
        emitClassFieldInitialize(s);
    }

    functionDefinition->functionKind = JS_FUNC_NORMAL;
    functionDefinition->func_type = func_type;
    emitReturn(s, FALSE);

    s->currentFunction = functionDefinition->parent;
    if (jsCodegenSynth(s, functionDefinition, hasSuper ? 1 : 0, JS_ATOM_NULL) < 0)
        return -1;
    if (pfd)
        *pfd = functionDefinition;

    /* the real object will be set at the end of the compilation */
    index = constantPoolAdd(s, JS_NULL);
    functionDefinition->parentConstantPoolIndex = index;

    return 0;
}

/* the getter or the setter of an auto-accessor ('accessor x = v' in "use types"
   mode): a method reading or writing the private storage field 'priv' of this */
static __exception int jsClassAccessorFunctionDefinition(JSParseState *s, BOOL isSet, JSAtom priv)
{
    JSContext *context = s->context;
    JSFunctionDef *functionDefinition;
    int index;

    functionDefinition = jsNewFunctionDefinition(context, s->currentFunction, FALSE, FALSE, s->filename,
                             s->token.pointer, &s->getLineColCache);
    if (!functionDefinition)
        return -1;
    s->currentFunction = functionDefinition;
    functionDefinition->hasHomeObject = TRUE;
    functionDefinition->superAllowed = TRUE;
    functionDefinition->hasPrototype = FALSE;
    functionDefinition->hasThisBinding = TRUE;
    functionDefinition->newTargetAllowed = TRUE;
    functionDefinition->functionKind = JS_FUNC_NORMAL;
    functionDefinition->func_type = (JSParseFunctionEnum)((int)JSParseFunctionEnum::JS_PARSE_FUNC_GETTER + isSet);
    if (isSet) {
        JSAtom v = context->NewAtom(CSTR("value"));
        if (v == JS_ATOM_NULL || addArgument(context, functionDefinition, v) < 0) {
            context->FreeAtom(v);
            goto fail;
        }
        context->FreeAtom(v);
        functionDefinition->definedArgumentCount = 1;
    }
    if (push_scope(s) < 0)
        goto fail;
    functionDefinition->bodyScope = functionDefinition->scopeLevel;
    emitOperation(s, OP_scope_get_var);
    emitAtom(s, JS_ATOM_this);
    emitU16(s, 0);
    if (isSet) {
        emitU16(s, 0);
        emitU16(s, functionDefinition->scopeLevel);
        emitReturn(s, FALSE);
    } else {
        emitOperation(s, OP_scope_get_private_field);
        emitAtom(s, priv);
        emitU16(s, functionDefinition->scopeLevel);
        emitReturn(s, TRUE);
    }
    s->currentFunction = functionDefinition->parent;
    if (jsCodegenSynth(s, functionDefinition, 2 + (isSet ? 1 : 0), priv) < 0)
        goto fail;
    index = constantPoolAdd(s, JS_NULL);
    functionDefinition->parentConstantPoolIndex = index;
    emitU32(s, index);
    return 0;
 fail:
    s->currentFunction = functionDefinition->parent;
    jsFreeFunctionDefinition(context, functionDefinition);
    return -1;
}

/* decorators ("use types" mode): '@expr' lists before a class or a class member.
   Each expression is evaluated where it appears and kept in a hidden variable;
   the variable names are left in s->dec_atoms. */
static int jsNoteHidden(JSFunctionDef *functionDefinition, JSAtom a)
{
    if (jsExpandArray(functionDefinition->context, &functionDefinition->hid, &functionDefinition->hidSize, functionDefinition->hidCount + 1))
        return -1;
    functionDefinition->hid[functionDefinition->hidCount++] = functionDefinition->context->DupAtom(a);
    return 0;
}

static __exception int jsParseDecorators(JSParseState *s)
{
    JSContext *context = s->context;
    JSFunctionDef *functionDefinition = s->currentFunction;
    char buffer[32];
    JSAtom a;

    while (s->token.value == '@') {
        if (s->decCount >= 8)
            return jsParseError(s, "too many decorators");
        if (nextToken(s))
            return -1;
        s->decExpression = TRUE;
        if (jsParseLeftHandSideExpression(s))
            return -1;
        snprintf(buffer, sizeof(buffer), "<decorator%d>", s->accCount++);
        a = context->NewAtomLen(buffer, strlen(buffer));
        if (a == JS_ATOM_NULL)
            return -1;
        if (defineVariable(s, functionDefinition, a, JSVarDefEnum::JS_VAR_DEF_CONST) < 0 || jsNoteHidden(functionDefinition, a)) {
            context->FreeAtom(a);
            return -1;
        }
        emitU16(s, functionDefinition->scopeLevel);
        s->decAtoms[s->decCount++] = a;
    }
    return 0;
}

/* take the pending decorators */
static int jsTakeDecorators(JSParseState *s, JSAtom *list)
{
    int n = s->decCount, i;
    for (i = 0; i < n; i++)
        list[i] = s->decAtoms[i];
    s->decCount = 0;
    return n;
}

static void jsFreeDecorators(JSParseState *s, JSAtom *list, int n)
{
    int i;
    for (i = 0; i < n; i++)
        s->context->FreeAtom(list[i]);
}

/* run time helpers of the decorator context object */
static JSValue jsDecAccess(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues,
                             int magic, JSValue *functionData)
{
    JSAtom a;
    JSValue r;
    int returnValue;
    if (argumentCount < 1 || !JS_IsObject(argumentValues[0]))
        return context->ThrowTypeError("object expected");
    a = context->ValueToAtom(functionData[0]);
    if (a == JS_ATOM_NULL)
        return JS_EXCEPTION;
    if (magic == 0) {
        returnValue = context->HasProperty(argumentValues[0], a);
        r = returnValue < 0 ? JS_EXCEPTION : context->NewBool(returnValue);
    } else if (magic == 1) {
        r = context->GetProperty(argumentValues[0], a);
    } else {
        returnValue = context->SetProperty(argumentValues[0], a, context->DupValue(argumentCount > 1 ? argumentValues[1] : JS_UNDEFINED));
        r = returnValue < 0 ? JS_EXCEPTION : JS_UNDEFINED;
    }
    context->FreeAtom(a);
    return r;
}

static JSValue jsDecAddInitialize(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues,
                               int magic, JSValue *functionData)
{
    JSValue length;
    uint32_t n = 0;
    if (argumentCount < 1 || !JS_IsFunction(context, argumentValues[0]))
        return context->ThrowTypeError("addInitializer expects a function");
    length = context->GetPropertyStr(functionData[0], CSTR("length"));
    if (JS_IsException(length))
        return length;
    context->ToUint32(&n, length);
    context->FreeValue(length);
    if (context->SetPropertyUint32(functionData[0], n, context->DupValue(argumentValues[0])) < 0)
        return JS_EXCEPTION;
    return JS_UNDEFINED;
}

/* (kind, name, is_static) -> context object */
static JSValue jsDecContext(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues)
{
    JSValue o = context->NewObject(), array, acc, f;
    int i;
    if (JS_IsException(o))
        return o;
    array = context->NewArray();
    if (JS_IsException(array))
        goto fail;
    context->DefinePropertyValueStr(o, CSTR("kind"), context->DupValue(argumentValues[0]), JS_PROP_C_W_E);
    if (!JS_IsUndefined(argumentValues[1])) {
        context->DefinePropertyValueStr(o, CSTR("name"), context->DupValue(argumentValues[1]), JS_PROP_C_W_E);
        acc = context->NewObject();
        if (JS_IsException(acc))
            goto fail;
        for (i = 0; i < 3; i++) {
            static const char *const names[3] = { "has", "get", "set" };
            f = context->NewCFunctionData(jsDecAccess, i == 2 ? 2 : 1, i, 1, &argumentValues[1]);
            if (JS_IsException(f)) {
                context->FreeValue(acc);
                goto fail;
            }
            context->DefinePropertyValueStr(acc, CString(names[i], strlen(names[i])), f, JS_PROP_C_W_E);
        }
        context->DefinePropertyValueStr(o, CSTR("access"), acc, JS_PROP_C_W_E);
    }
    context->DefinePropertyValueStr(o, CSTR("static"), context->DupValue(argumentValues[2]), JS_PROP_C_W_E);
    f = context->NewCFunctionData(jsDecAddInitialize, 1, 0, 1, &array);
    if (JS_IsException(f))
        goto fail;
    context->DefinePropertyValueStr(o, CSTR("addInitializer"), f, JS_PROP_C_W_E);
    context->DefinePropertyValueStr(o, CSTR("<inits>"), array, 0);
    return o;
 fail:
    context->FreeValue(array);
    context->FreeValue(o);
    return JS_EXCEPTION;
}

/* (getter, setter) -> { get, set }: what the decorators of an auto-accessor receive */
static JSValue jsDecAccObject(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues)
{
    JSValue o = context->NewObject(), g, st;
    if (JS_IsException(o))
        return o;
    if (argumentCount == 1) { /* a copy of an object that has them */
        g = context->GetPropertyStr(argumentValues[0], CSTR("get"));
        st = context->GetPropertyStr(argumentValues[0], CSTR("set"));
        if (JS_IsException(g) || JS_IsException(st)) {
            context->FreeValue(g);
            context->FreeValue(st);
            context->FreeValue(o);
            return JS_EXCEPTION;
        }
    } else {
        g = context->DupValue(argumentValues[0]);
        st = context->DupValue(argumentValues[1]);
    }
    context->DefinePropertyValueStr(o, CSTR("get"), g, JS_PROP_C_W_E);
    context->DefinePropertyValueStr(o, CSTR("set"), st, JS_PROP_C_W_E);
    return o;
}

/* (target, result) -> init: a decorator result replaces get and set of target when they are functions and
   gives the initializer */
static JSValue jsDecAccMerge(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues)
{
    static const char *const names[2] = { "get", "set" };
    JSValue v;
    int i;
    if (!JS_IsObject(argumentValues[1]))
        return JS_UNDEFINED;
    for (i = 0; i < 2; i++) {
        v = context->GetPropertyStr(argumentValues[1], CString(names[i], 3));
        if (JS_IsException(v))
            return v;
        if (!JS_IsUndefined(v)) {
            if (context->DefinePropertyValueStr(argumentValues[0], CString(names[i], 3), v, JS_PROP_C_W_E) < 0)
                return JS_EXCEPTION;
        } else {
            context->FreeValue(v);
        }
    }
    v = context->GetPropertyStr(argumentValues[1], CSTR("init"));
    if (JS_IsException(v) || JS_IsUndefined(v) || JS_IsNull(v)) {
        if (!JS_IsException(v))
            context->FreeValue(v);
        return JS_IsException(v) ? v : JS_UNDEFINED;
    }
    return v;
}

/* (class or prototype, key, { get, set }) defines the accessor property */
static JSValue jsDecAccDefine(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues)
{
    JSValue g = context->GetPropertyStr(argumentValues[2], CSTR("get")), st, r = JS_UNDEFINED;
    JSAtom a;
    if (JS_IsException(g))
        return g;
    st = context->GetPropertyStr(argumentValues[2], CSTR("set"));
    if (JS_IsException(st)) {
        context->FreeValue(g);
        return st;
    }
    a = context->ValueToAtom(argumentValues[1]);
    if (a == JS_ATOM_NULL) {
        context->FreeValue(g);
        context->FreeValue(st);
        return JS_EXCEPTION;
    }
    if (context->DefinePropertyGetSet(argumentValues[0], a, g, st, JS_PROP_CONFIGURABLE | JS_PROP_HAS_GET | JS_PROP_HAS_SET) < 0)
        r = JS_EXCEPTION;
    context->FreeAtom(a);
    return r;
}

/* (namespace) -> the value of 'export =' when the module has one, else the namespace */
static JSValue jsRequireValue(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues)
{
    JSAtom a = context->NewAtomLen("export=", 7);
    int has;
    if (a == JS_ATOM_NULL)
        return JS_EXCEPTION;
    has = context->HasProperty(argumentValues[0], a);
    if (has < 0) {
        context->FreeAtom(a);
        return JS_EXCEPTION;
    }
    if (has) {
        JSValue v = context->GetProperty(argumentValues[0], a);
        context->FreeAtom(a);
        return v;
    }
    context->FreeAtom(a);
    return context->DupValue(argumentValues[0]);
}

/* (context, class) -> class: runs the initializers added through the context */
static JSValue jsDecRunInits(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues)
{
    JSValue array = context->GetPropertyStr(argumentValues[0], CSTR("<inits>")), length, f, r;
    uint32_t n = 0, i;
    if (JS_IsException(array))
        return array;
    length = context->GetPropertyStr(array, CSTR("length"));
    if (!JS_IsException(length))
        context->ToUint32(&n, length);
    context->FreeValue(length);
    for (i = 0; i < n; i++) {
        f = context->GetPropertyUint32(array, i);
        if (JS_IsException(f)) {
            context->FreeValue(array);
            return f;
        }
        r = context->Call(f, argumentValues[1], 0, NULL);
        context->FreeValue(f);
        if (JS_IsException(r)) {
            context->FreeValue(array);
            return r;
        }
        context->FreeValue(r);
    }
    context->FreeValue(array);
    return context->DupValue(argumentValues[1]);
}

/* (original, replacement) -> replacement: a decorator replaced a private method or accessor. The brand check
   of the private name reads the home object of the function, so the replacement takes the one of the original */
static JSValue jsDecRehome(JSContext *context, JSValueConst thisValue, int argumentCount, JSValueConst *argumentValues)
{
    if (argumentCount >= 2 && argumentValues[0].tag() == JS_TAG_OBJECT && argumentValues[1].tag() == JS_TAG_OBJECT) {
        JSObject *po = JS_VALUE_GET_OBJ(argumentValues[0]), *propertySlot = JS_VALUE_GET_OBJ(argumentValues[1]);
        if (po != propertySlot && jsClassHasBytecode(po->class_id) && jsClassHasBytecode(propertySlot->class_id) &&
            po->u.func.home_object && !propertySlot->u.func.home_object)
            propertySlot->u.func.home_object = JS_VALUE_GET_OBJ(context->DupValue(JS_MKPTR(JS_TAG_OBJECT, po->u.func.home_object)));
    }
    return context->DupValue(argumentCount >= 2 ? argumentValues[1] : JS_UNDEFINED);
}

/* push a native helper as a constant of the function being compiled */
static void jsEmitDecHelper(JSParseState *s, JSCFunction *function, int parameterCount)
{
    JSValue f = s->context->NewCFunction2(function, CSTR(""), parameterCount, JS_CFUNC_generic, 0);
    int index = JS_IsException(f) ? -1 : constantPoolAdd(s, f);
    if (index < 0)
        return;
    emitU32(s, index);
}

/* push the context object given to a decorator */
static void jsEmitDecoratorContext(JSParseState *s, const char *kind, JSAtom name,
                                      BOOL isStatic)
{
    JSContext *context = s->context;
    JSAtom a = context->NewAtomLen(kind, strlen(kind));
    char nbuf[8];
    BOOL hasName = name != JS_ATOM_NULL && JS_AtomGetStr(context, nbuf, sizeof(nbuf), name)[0] != '#';
    jsEmitDecHelper(s, jsDecContext, 3);
    emitAtom(s, a);
    context->FreeAtom(a);
    if (hasName) {
        emitAtom(s, name);
    } else {
        emitOther(s);
    }
    emitOperation(s, isStatic ? OP_push_true : OP_push_false);
    emitOperation(s, OP_call);
    emitU16(s, 3);
}

/* stack: value -> value'. Applies the decorators, last one first: a decorator
   returning undefined or null keeps the value */
static int jsEmitDecoratorsApply(JSParseState *s, JSAtom *list, int n, const char *kind,
                                    JSAtom name, BOOL isStatic, JSAtom *cxs)
{
    int i, ncx = 0;
    for (i = n - 1; i >= 0; i--) {
        int labelKeep = newLabel(s), labelEnd = newLabel(s);
        JSAtom cx = JS_ATOM_NULL;
        BOOL is_class = strcmp(kind, "class") == 0;
        emitOther(s);
        emitOperation(s, OP_scope_get_var);
        emitAtom(s, list[i]);
        emitU16(s, s->currentFunction->scopeLevel);
        emitOther(s);
        jsEmitDecoratorContext(s, kind, name, isStatic);
        {
            /* keep the context for the initializers */
            char buffer[32];
            snprintf(buffer, sizeof(buffer), "<decctx%d>", s->accCount++);
            cx = s->context->NewAtomLen(buffer, strlen(buffer));
            if (cx != JS_ATOM_NULL && defineVariable(s, s->currentFunction, cx, JSVarDefEnum::JS_VAR_DEF_CONST) >= 0 &&
                jsNoteHidden(s->currentFunction, cx) >= 0) {
                emitOther(s);
                emitU16(s, s->currentFunction->scopeLevel);
            } else if (cx != JS_ATOM_NULL) {
                s->context->FreeAtom(cx);
                return -1;
            }
        }
        emitOperation(s, OP_call);
        emitU16(s, 2);
        emitOther(s);
        emitOther(s);
        emitGoto(s, OP_if_true, labelKeep);
        emitOther(s);
        emitGoto(s, OP_goto, labelEnd);
        emit_label(s, labelKeep);
        emitOther(s);
        emit_label(s, labelEnd);
        if (cx != JS_ATOM_NULL && !is_class) {
            if (cxs && ncx < 8)
                cxs[ncx++] = cx; /* run when an instance (or the class, for a static member) is initialized */
            else
                s->context->FreeAtom(cx);
        } else if (cx != JS_ATOM_NULL) {
            /* run the initializers added by this decorator with the class as this */
            jsEmitDecHelper(s, jsDecRunInits, 2);
            emitOther(s);
            emitOperation(s, OP_scope_get_var);
            emitAtom(s, cx);
            emitU16(s, s->currentFunction->scopeLevel);
            emitOther(s);
            emitOperation(s, OP_call);
            emitU16(s, 2);
            s->context->FreeAtom(cx);
        }
    }
    return ncx;
}

/* find field in the current scope */
static int findPrivateClassField(JSContext *context, JSFunctionDef *functionDefinition,
                                    JSAtom name, int scopeLevel)
{
    int index;
    index = functionDefinition->scopes[scopeLevel].first;
    while (index != -1) {
        if (functionDefinition->variables[index].scopeLevel != scopeLevel)
            break;
        if (functionDefinition->variables[index].var_name == name)
            return index;
        index = functionDefinition->variables[index].scopeNext;
    }
    return -1;
}

/* initialize the class fields, called by the constructor. Note:
   super() can be called in an arrow function, so <this> and
   <class_fields_init> can be variable references */
static void emitClassFieldInitialize(JSParseState *s)
{
    int labelNext;

    emitOperation(s, OP_scope_get_var);
    emitAtom(s, JS_ATOM_class_fields_init);
    emitU16(s, s->currentFunction->scopeLevel);

    /* no need to call the class field initializer if not defined */
    emitOther(s);
    labelNext = emitGoto(s, OP_if_false, -1);

    emitOperation(s, OP_scope_get_var);
    emitAtom(s, JS_ATOM_this);
    emitU16(s, 0);

    emitOther(s);

    emitOperation(s, OP_call_method);
    emitU16(s, 0);

    emit_label(s, labelNext);
    emitOther(s);
}

/* TypeScript parameter properties: 'constructor(public x: T)' assigns
   this.x = x. Called at the start of a base class constructor body and after
   each super() call of a derived one (possibly inside an arrow function). */
static void emitParamProperties(JSParseState *s)
{
    JSFunctionDef *constructor = s->currentFunction;
    int i;

    while (constructor->parent && constructor->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW)
        constructor = constructor->parent;
    if (!constructor->hasParamProperties)
        return;
    for (i = 0; i < constructor->arg_count; i++) {
        JSAtom name = constructor->arguments[i].var_name;
        if (!constructor->arguments[i].isParamProperty)
            continue;
        emitOperation(s, OP_scope_get_var);
        emitAtom(s, JS_ATOM_this);
        emitU16(s, 0);
        emitOperation(s, OP_scope_get_var);
        emitAtom(s, name);
        emitU16(s, s->currentFunction->scopeLevel);
        emitAtom(s, name);
    }
}

/* build a private setter function name from the private getter name */
static JSAtom getPrivateSetterName(JSContext *context, JSAtom name)
{
    return jsAtomConcatString(context, name, "<set>");
}

typedef struct {
    JSFunctionDef *fieldsInitializeFunctionDefinition;
    int computedFieldsCount;
    BOOL needBrand;
    BOOL hasBrand;
    BOOL isStatic;
} ClassFieldsDef;

static __exception int emitClassInitializeStart(JSParseState *s,
                                             ClassFieldsDef *cf)
{
    int labelAddBrand;

    cf->fieldsInitializeFunctionDefinition = jsParseFunctionClassFieldsInitialize(s);
    if (!cf->fieldsInitializeFunctionDefinition)
        return -1;

    s->currentFunction = cf->fieldsInitializeFunctionDefinition;

    if (!cf->isStatic) {
        /* add the brand to the newly created instance */
        /* XXX: would be better to add the code only if needed, maybe in a
           later pass */
        emitOther(s); /* will be patched later */
        cf->hasBrand = FALSE;
        labelAddBrand = emitGoto(s, OP_if_false, -1);

        emitOperation(s, OP_scope_get_var);
        emitAtom(s, JS_ATOM_this);
        emitU16(s, 0);

        emitOperation(s, OP_scope_get_var);
        emitAtom(s, JS_ATOM_home_object);
        emitU16(s, 0);

        emitOther(s);

        emit_label(s, labelAddBrand);
    }
    s->currentFunction = s->currentFunction->parent;
    return 0;
}

static int jsCodegenFields(JSParseState *s, JSFunctionDef *functionDefinition, bool brand);

static int emitClassInitializeEnd(JSParseState *s, ClassFieldsDef *cf)
{
    int constantPoolIndex;

    s->currentFunction = cf->fieldsInitializeFunctionDefinition;
    emitOperation(s, OP_return_undef);
    s->currentFunction = s->currentFunction->parent;
    if (jsCodegenFields(s, cf->fieldsInitializeFunctionDefinition,
                         !cf->isStatic && cf->hasBrand) < 0)
        return -1;

    constantPoolIndex = constantPoolAdd(s, JS_NULL);
    cf->fieldsInitializeFunctionDefinition->parentConstantPoolIndex = constantPoolIndex;
    emitU32(s, constantPoolIndex);
    emitOther(s);
    return 0;
}


/* the initializers added through the context of a member decorator run in the fields function of
   the class (the one of the instances, or the one of the class for a static member): one mark per context.
   Takes the references of cxs. */
static int jsAddDecInitializeMarks(JSParseState *s, ClassFieldsDef *cf, JSAtom *cxs, int n, BOOL makeFunction)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    int i;
    if (makeFunction && n > 0 && !cf->fieldsInitializeFunctionDefinition && emitClassInitializeStart(s, cf))
        goto fail;
    for (i = 0; i < n; i++) {
        JSFunctionDef::JSFieldMark *m;
        if (jsExpandArray(s->context, &functionDefinition->fieldMarks, &functionDefinition->fieldMarkSize, functionDefinition->fieldMarkCount + 1))
            goto fail;
        m = &functionDefinition->fieldMarks[functionDefinition->fieldMarkCount++];
        memset(m, 0, sizeof(*m));
        m->finit = cf->fieldsInitializeFunctionDefinition;
        m->isDecInitialize = TRUE;
        m->decContext = cxs[i];
        cxs[i] = JS_ATOM_NULL;
    }
    return 0;
 fail:
    for (i = 0; i < n; i++)
        s->context->FreeAtom(cxs[i]);
    return -1;
}

/* the decorators of a field or of an auto-accessor, last first: each result gets a hidden variable (the
   function that transforms the initial value), each context another one (for its initializers) */
static int jsEmitMemberDecVariables(JSParseState *s, JSAtom *mdec, int n, const char *kind, JSAtom name,
                                   BOOL isStatic, JSAtom *finit, int *finitCount, JSAtom *fcx, int *nfcx)
{
    JSContext *context = s->context;
    JSFunctionDef *functionDefinition = s->currentFunction;
    int k;
    for (k = n - 1; k >= 0; k--) {
        char buffer[32], cbuf[32];
        JSAtom v, cxa;
        snprintf(buffer, sizeof(buffer), "<fieldinit%d>", s->accCount++);
        v = context->NewAtomLen(buffer, strlen(buffer));
        if (v == JS_ATOM_NULL)
            return -1;
        if (defineVariable(s, functionDefinition, v, JSVarDefEnum::JS_VAR_DEF_CONST) < 0 || jsNoteHidden(functionDefinition, v)) {
            context->FreeAtom(v);
            return -1;
        }
        emitOperation(s, OP_scope_get_var);
        emitAtom(s, mdec[k]);
        emitU16(s, functionDefinition->scopeLevel);
        emitOther(s);
        jsEmitDecoratorContext(s, kind, name, isStatic);
        snprintf(cbuf, sizeof(cbuf), "<decctx%d>", s->accCount++);
        cxa = context->NewAtomLen(cbuf, strlen(cbuf));
        if (cxa == JS_ATOM_NULL)
            return -1;
        if (defineVariable(s, functionDefinition, cxa, JSVarDefEnum::JS_VAR_DEF_CONST) < 0 || jsNoteHidden(functionDefinition, cxa)) {
            context->FreeAtom(cxa);
            return -1;
        }
        emitOther(s);
        emitU16(s, functionDefinition->scopeLevel);
        if (*nfcx < 8)
            fcx[(*nfcx)++] = cxa;
        else
            context->FreeAtom(cxa);
        emitOperation(s, OP_call);
        emitU16(s, 2);
        emitU16(s, functionDefinition->scopeLevel);
        if (*finitCount < 8)
            finit[(*finitCount)++] = v;
        else
            context->FreeAtom(v);
    }
    return 0;
}

static __exception int jsParseClass(JSParseState *s, BOOL isClassExpression,
                                      JSParseExportEnum exportFlag)
{
    JSContext *context = s->context;
    JSFunctionDef *functionDefinition = s->currentFunction;
    JSAtom name = JS_ATOM_NULL, class_name = JS_ATOM_NULL, className1;
    JSAtom classVariableName = JS_ATOM_NULL;
    JSFunctionDef *methodFunctionDefinition, *constructorFunctionDefinition;
    int savedJsMode, classNameVariableIndex, propertyType;
    int classFlags = 0, i;
    BOOL isStatic, is_private, isAccessor;
    BOOL types = (functionDefinition->jsMode & JS_MODE_TYPES) != 0;
    int memberFlags;
    const uint8_t *classStartPointer = s->token.pointer;
    const uint8_t *startPointer;
    JSAtom markVariable = JS_ATOM_NULL;
    ClassFieldsDef classFields[2];
    JSAtom cdec[8], mdec[8], finit[8];
    int cdecCount = 0, mdecCount = 0, finitCount = 0;
    JSAtom fcx[8]; /* hidden variables holding the contexts of the decorators of the current member */
    int nfcx = 0;

    cdecCount = jsTakeDecorators(s, cdec);

    /* classes are parsed and executed in strict mode */
    savedJsMode = functionDefinition->jsMode;
    functionDefinition->jsMode |= JS_MODE_STRICT;
    if (nextToken(s))
        goto fail;
    if (s->token.value == TOK_IDENT) {
        if (s->token.u.identifier.isReserved) {
            jsParseErrorReservedIdentifier(s);
            goto fail;
        }
        class_name = context->DupAtom(s->token.u.identifier.atom);
        if (nextToken(s))
            goto fail;
    } else if (!isClassExpression && exportFlag != JSParseExportEnum::JS_PARSE_EXPORT_DEFAULT) {
        jsParseError(s, "class statement requires a name");
        goto fail;
    }
    if (types && s->token.value == '<' && jsSkipTypeParams(s))
        goto fail;
    if (!isClassExpression) {
        if (class_name == JS_ATOM_NULL)
            classVariableName = JS_ATOM__default_; /* export default */
        else
            classVariableName = class_name;
        classVariableName = context->DupAtom(classVariableName);
    }

    if (push_scope(s) < 0)
        goto fail;

    if (s->token.value == TOK_EXTENDS) {
        classFlags = JS_DEFINE_CLASS_HAS_HERITAGE;
        if (nextToken(s))
            goto fail;
        if (jsParseLeftHandSideExpression(s))
            goto fail;
        if (types && s->token.value == '<' && !s->gotLf && jsSkipTypeArguments(s, 0))
            goto fail;
    } else {
        emitOther(s);
    }
    if (types && (s->token.value == TOK_IMPLEMENTS ||
                  (s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_implements))) {
        JSStaticType t;
        if (nextToken(s))
            goto fail;
        for (;;) {
            if (jsParseTypePrimary(s, &t, 0))
                goto fail;
            if (s->token.value != ',')
                break;
            if (nextToken(s))
                goto fail;
        }
    }

    /* add a 'const' definition for the class name */
    if (class_name != JS_ATOM_NULL) {
        classNameVariableIndex = defineVariable(s, functionDefinition, class_name, JSVarDefEnum::JS_VAR_DEF_CONST);
        if (classNameVariableIndex < 0)
            goto fail;
    }

    if (jsParseExpect(s, '{'))
        goto fail;

    /* this scope contains the private fields */
    if (push_scope(s) < 0)
        goto fail;

    emitOther(s);
    emitU32(s, 0); /* will be patched at the end of the class parsing */

    if (class_name == JS_ATOM_NULL) {
        if (classVariableName != JS_ATOM_NULL)
            className1 = JS_ATOM_default;
        else
            className1 = JS_ATOM_empty_string;
    } else {
        className1 = class_name;
    }

    emitU8(s, classFlags);

    for(i = 0; i < 2; i++) {
        ClassFieldsDef *cf = &classFields[i];
        cf->fieldsInitializeFunctionDefinition = NULL;
        cf->computedFieldsCount = 0;
        cf->needBrand = FALSE;
        cf->isStatic = i;
    }

    constructorFunctionDefinition = NULL;
    while (s->token.value != '}') {
        if (s->token.value == ';') {
            if (nextToken(s))
                goto fail;
            continue;
        }
        memberFlags = 0;
        jsFreeDecorators(s, mdec, mdecCount);
        mdecCount = 0;
        if (types && s->token.value == '@') {
            if (jsParseDecorators(s))
                goto fail;
            mdecCount = jsTakeDecorators(s, mdec);
        }
        if (types && jsSkipMemberModifiers(s, &memberFlags))
            goto fail;
        isStatic = FALSE;
        if (s->token.value == TOK_STATIC) {
            int next = peekToken(s, FALSE);
            if (!(next == ';' || next == '}' || next == '(' || next == '='))
                isStatic = TRUE;
        }
        propertyType = -1;
        if (isStatic) {
            if (nextToken(s))
                goto fail;
            if (s->token.value == '{') {
                ClassFieldsDef *cf = &classFields[isStatic];
                JSFunctionDef *initialize;
                if (!cf->fieldsInitializeFunctionDefinition) {
                    if (emitClassInitializeStart(s, cf))
                        goto fail;
                }
                const uint8_t *blockPointer = s->token.pointer;
                s->currentFunction = cf->fieldsInitializeFunctionDefinition;
                /* XXX: could try to avoid creating a new function and
                   reuse 'fields_init_fd' with a specific 'var'
                   scope */
                // stack is now: <empty>
                if (jsParseFunctionDecl2(s, JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT,
                                            JS_FUNC_NORMAL, JS_ATOM_NULL,
                                            s->token.pointer,
                                            JSParseExportEnum::JS_PARSE_EXPORT_NONE, &initialize) < 0) {
                    goto fail;
                }
                // stack is now: fclosure
                if (jsExpandArray(context, &functionDefinition->fieldMarks, &functionDefinition->fieldMarkSize, functionDefinition->fieldMarkCount + 1))
                    goto fail;
                memset(&functionDefinition->fieldMarks[functionDefinition->fieldMarkCount], 0, sizeof(functionDefinition->fieldMarks[0]));
                functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].start = blockPointer;
                functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].end = s->token.pointer;
                functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].endGotLf = s->gotLf;
                functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].finit = cf->fieldsInitializeFunctionDefinition;
                functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].isBlock = TRUE;
                functionDefinition->fieldMarks[functionDefinition->fieldMarkCount++].var_name = JS_ATOM_NULL;
                if (push_scope(s) < 0)
                    goto fail;
                emitOperation(s, OP_scope_get_var);
                emitAtom(s, JS_ATOM_this);
                emitU16(s, 0);
                // stack is now: fclosure this
                emitOperation(s, OP_swap);
                // stack is now: this fclosure
                emitOperation(s, OP_call_method);
                emitU16(s, 0);
                // stack is now: returnvalue
                emitOperation(s, OP_drop);
                // stack is now: <empty>
                pop_scope(s);
                s->currentFunction = s->currentFunction->parent;
                continue;
            }
            /* allow "static" field name */
            if (s->token.value == ';' || s->token.value == '=') {
                isStatic = FALSE;
                name = context->DupAtom(JS_ATOM_static);
                propertyType = PROP_TYPE_IDENT;
            }
        }
        if (types) {
            if (jsSkipMemberModifiers(s, &memberFlags))
                goto fail;
            if (s->token.value == '[') {
                int r = jsIsIndexSignature(s);
                if (r < 0)
                    goto fail;
                if (r) {
                    /* index signature: erased */
                    JSStaticType t;
                    if (jsSkipTypeGroup(s, 0))
                        goto fail;
                    if (s->token.value != ':' || jsParseType(s, &t))
                        goto fail;
                    if (jsParseExpectSemi(s))
                        goto fail;
                    continue;
                }
            }
        }
        isAccessor = FALSE;
        if (types && s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_accessor &&
            !(memberFlags & CM_DECLARE)) {
            int nt = peekToken(s, TRUE);
            if (!(nt == ';' || nt == '}' || nt == '(' || nt == '=' || nt == ':' || nt == '?' ||
                  nt == '!' || nt == '<' || nt == '\n' || nt == '[' || nt == 0)) {
                isAccessor = TRUE;
                if (nextToken(s))
                    goto fail;
            }
        }
        if (isStatic)
            emitOperation(s, OP_swap);
        startPointer = s->token.pointer;
        if (propertyType < 0) {
            propertyType = jsParsePropertyName(s, &name, TRUE, FALSE, TRUE);
            if (propertyType < 0)
                goto fail;
        }
        is_private = propertyType & PROP_TYPE_PRIVATE;
        propertyType &= ~PROP_TYPE_PRIVATE;

        if ((name == JS_ATOM_constructor && !isStatic &&
             propertyType != PROP_TYPE_IDENT) ||
            (name == JS_ATOM_prototype && isStatic) ||
            name == JS_ATOM_hash_constructor) {
            jsParseError(s, "invalid method name");
            goto fail;
        }
        if (isAccessor) {
            JSAtom priv;
            char buffer[32];
            if (propertyType != PROP_TYPE_IDENT || name == JS_ATOM_NULL || is_private ||
                s->token.value == '(') {
                jsParseError(s, "invalid auto-accessor");
                goto fail;
            }
            snprintf(buffer, sizeof(buffer), "#$accessor%d", s->accCount++);
            priv = context->NewAtomLen(buffer, strlen(buffer));
            if (priv == JS_ATOM_NULL)
                goto fail;
            for (int k = 0; k < 2; k++) {
                if (jsClassAccessorFunctionDefinition(s, k, priv)) {
                    context->FreeAtom(priv);
                    goto fail;
                }
                emitU8(s, OP_DEFINE_METHOD_GETTER + k);
            }
            if (mdecCount &&
                jsEmitMemberDecVariables(s, mdec, mdecCount, "accessor", name, isStatic, finit, &finitCount, fcx, &nfcx)) {
                context->FreeAtom(priv);
                goto fail;
            }
            context->FreeAtom(name);
            name = priv;
            is_private = TRUE;
        }
        if (types && propertyType != PROP_TYPE_GET && propertyType != PROP_TYPE_SET) {
            /* optional member 'x?', definite assignment 'x!', generic method */
            if (s->token.value == '?' || s->token.value == '!') {
                if (nextToken(s))
                    goto fail;
            }
            if (s->token.value == '<' && jsSkipTypeParams(s))
                goto fail;
        }
        if (propertyType == PROP_TYPE_GET || propertyType == PROP_TYPE_SET) {
            BOOL isSet = propertyType - PROP_TYPE_GET;
            JSFunctionDef *methodFunctionDefinition;

            if (types && !is_private && (s->token.value == '(' || s->token.value == '<')) {
                int r = jsSignatureWithoutBody(s);
                if (r < 0)
                    goto fail;
                if (r) {
                    /* abstract or ambient accessor signature */
                    JSStaticType t;
                    if (s->token.value == '<' && jsSkipTypeParams(s))
                        goto fail;
                    if (jsSkipTypeGroup(s, 0))
                        goto fail;
                    if (s->token.value == ':' && jsParseType(s, &t))
                        goto fail;
                    if (jsParseExpectSemi(s))
                        goto fail;
                    if (name == JS_ATOM_NULL)
                        emitOperation(s, OP_drop);
                    goto next_member;
                }
            }

            if (is_private) {
                int index, isStatic1;
                JSVarKindEnum variableKind;
                index = findPrivateClassField(context, functionDefinition, name, functionDefinition->scopeLevel);
                if (index >= 0) {
                    variableKind = functionDefinition->variables[index].variableKind;
                    isStatic1 = functionDefinition->variables[index].isStaticPrivate;
                    if (variableKind == JSVarKindEnum::JS_VAR_PRIVATE_FIELD ||
                        variableKind == JSVarKindEnum::JS_VAR_PRIVATE_METHOD ||
                        variableKind == JSVarKindEnum::JS_VAR_PRIVATE_GETTER_SETTER ||
                        variableKind == jsVariableKindAdd(JSVarKindEnum::JS_VAR_PRIVATE_GETTER, isSet) ||
                        (variableKind == jsVariableKindAdd(JSVarKindEnum::JS_VAR_PRIVATE_GETTER, 1 - isSet) &&
                         isStatic != isStatic1)) {
                        goto privateFieldAlreadyDefined;
                    }
                    functionDefinition->variables[index].variableKind = JSVarKindEnum::JS_VAR_PRIVATE_GETTER_SETTER;
                } else {
                    if (addPrivateClassField(s, functionDefinition, name,
                                                jsVariableKindAdd(JSVarKindEnum::JS_VAR_PRIVATE_GETTER, isSet), isStatic) < 0)
                        goto fail;
                }
                classFields[isStatic].needBrand = TRUE;
            }

            if (jsParseFunctionDecl2(s, (JSParseFunctionEnum)((int)JSParseFunctionEnum::JS_PARSE_FUNC_GETTER + isSet),
                                        JS_FUNC_NORMAL, JS_ATOM_NULL,
                                        startPointer,
                                        JSParseExportEnum::JS_PARSE_EXPORT_NONE, &methodFunctionDefinition))
                goto fail;
            if (mdecCount) {
                JSAtom cxs[8];
                int ncx = jsEmitDecoratorsApply(s, mdec, mdecCount, isSet ? "setter" : "getter",
                                                   name, isStatic, cxs);
                if (ncx < 0 || jsAddDecInitializeMarks(s, &classFields[isStatic], cxs, ncx, TRUE))
                    goto fail;
            }
            if (is_private) {
                methodFunctionDefinition->needHomeObject = TRUE; /* needed for brand check */
                emitOther(s);
                /* XXX: missing function name */
                emitOther(s);
                if (isSet) {
                    JSAtom setterName;
                    int returnValue;

                    setterName = getPrivateSetterName(context, name);
                    if (setterName == JS_ATOM_NULL)
                        goto fail;
                    emitAtom(s, setterName);
                    returnValue = addPrivateClassField(s, functionDefinition, setterName,
                                                  JSVarKindEnum::JS_VAR_PRIVATE_SETTER, isStatic);
                    context->FreeAtom(setterName);
                    if (returnValue < 0)
                        goto fail;
                } else {
                    emitAtom(s, name);
                }
                emitU16(s, s->currentFunction->scopeLevel);
            } else {
                if (name == JS_ATOM_NULL) {
                    emitOther(s);
                } else {
                    emitAtom(s, name);
                }
                emitU8(s, OP_DEFINE_METHOD_GETTER + isSet);
            }
        } else if (propertyType == PROP_TYPE_IDENT && s->token.value != '(') {
            ClassFieldsDef *cf = &classFields[isStatic];
            JSAtom fieldVariableName = JS_ATOM_NULL;
            const uint8_t *initializePointer = NULL;
            BOOL initializeGotLf = FALSE, hadDec = mdecCount > 0;
            JSAtom markFdec[8];
            int markFdecCount = 0;

            /* class field */
            if (types) {
                if (s->token.value == ':') {
                    JSStaticType t;
                    if (jsParseType(s, &t))
                        goto fail;
                }
                if ((memberFlags & (CM_DECLARE | CM_ABSTRACT)) && name != JS_ATOM_NULL) {
                    /* declared or abstract field: no code */
                    if (jsParseExpectSemi(s))
                        goto fail;
                    goto next_member;
                }
            }

            /* XXX: spec: not consistent with method name checks */
            if (name == JS_ATOM_constructor || name == JS_ATOM_prototype) {
                jsParseError(s, "invalid field name");
                goto fail;
            }

            if (is_private) {
                if (findPrivateClassField(context, functionDefinition, name,
                                             functionDefinition->scopeLevel) >= 0) {
                    goto privateFieldAlreadyDefined;
                }
                if (addPrivateClassField(s, functionDefinition, name,
                                            JSVarKindEnum::JS_VAR_PRIVATE_FIELD, isStatic) < 0)
                    goto fail;
                emitAtom(s, name);
                emitU16(s, s->currentFunction->scopeLevel);
            }

            if (mdecCount && !isAccessor) {
                /* the decorators run now, last first; the functions they return
                   transform the initial value of each instance */
                if (jsEmitMemberDecVariables(s, mdec, mdecCount, "field", name, isStatic, finit, &finitCount, fcx, &nfcx))
                    goto fail;
            }
            if (!cf->fieldsInitializeFunctionDefinition) {
                if (emitClassInitializeStart(s, cf))
                    goto fail;
            }
            markVariable = JS_ATOM_NULL;
            if (name == JS_ATOM_NULL ) {
                /* save the computed field name into a variable */
                fieldVariableName = jsAtomConcatNumber(context, JS_ATOM_computed_field + isStatic, cf->computedFieldsCount);
                if (fieldVariableName == JS_ATOM_NULL)
                    goto fail;
                if (defineVariable(s, functionDefinition, fieldVariableName, JSVarDefEnum::JS_VAR_DEF_CONST) < 0) {
                    context->FreeAtom(fieldVariableName);
                    goto fail;
                }
                emitOther(s);
                emitU16(s, s->currentFunction->scopeLevel);
                markVariable = context->DupAtom(fieldVariableName);
            }
            s->currentFunction = cf->fieldsInitializeFunctionDefinition;
            emitOperation(s, OP_scope_get_var);
            emitAtom(s, JS_ATOM_this);
            emitU16(s, 0);

            if (name == JS_ATOM_NULL) {
                emitOperation(s, OP_scope_get_var);
                emitAtom(s, fieldVariableName);
                emitU16(s, s->currentFunction->scopeLevel);
                cf->computedFieldsCount++;
                context->FreeAtom(fieldVariableName);
            } else if (is_private) {
                emitOperation(s, OP_scope_get_var);
                emitAtom(s, name);
                emitU16(s, s->currentFunction->scopeLevel);
            }

            if (s->token.value == '=') {
                if (nextToken(s))
                    goto fail;
                initializePointer = s->token.pointer;
                initializeGotLf = s->gotLf;
                if (jsParseAssignExpression(s))
                    goto fail;
            } else {
                emitOther(s);
            }
            /* stack: this value -> this value' */
            markFdecCount = finitCount;
            for (int fi = 0; fi < finitCount; fi++)
                markFdec[fi] = finit[fi];
            for (int fi = 0; fi < finitCount; fi++) {
                int labelSkip = newLabel(s), labelEnd = newLabel(s);
                JSAtom v = finit[fi];
                emitOperation(s, OP_scope_get_var);
                emitAtom(s, JS_ATOM_this);
                emitU16(s, 0);
                emitOperation(s, OP_scope_get_var);
                emitAtom(s, v);
                emitU16(s, s->currentFunction->scopeLevel);
                context->FreeAtom(v);
                emitOther(s);
                emitOther(s);
                emitGoto(s, OP_if_true, labelSkip);
                emitOther(s);
                emitOperation(s, OP_call_method);
                emitU16(s, 1);
                emitGoto(s, OP_goto, labelEnd);
                emit_label(s, labelSkip);
                emitOther(s);
                emitOther(s);
                emit_label(s, labelEnd);
            }
            finitCount = 0;
            if (is_private) {
                setObjectNameComputed(s);
                emitOther(s);
            } else if (name == JS_ATOM_NULL) {
                setObjectNameComputed(s);
                emitOther(s);
                emitOther(s);
            } else {
                setObjectName(s, name);
                emitAtom(s, name);
            }
            s->currentFunction = s->currentFunction->parent;
            if (jsParseExpectSemi(s)) {
                context->FreeAtom(markVariable);
                goto fail;
            }
            if (jsExpandArray(context, &functionDefinition->fieldMarks, &functionDefinition->fieldMarkSize, functionDefinition->fieldMarkCount + 1)) {
                context->FreeAtom(markVariable);
                goto fail;
            }
            memset(&functionDefinition->fieldMarks[functionDefinition->fieldMarkCount], 0, sizeof(functionDefinition->fieldMarks[0]));
            functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].start = startPointer;
            functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].end = s->token.pointer;
            functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].endGotLf = s->gotLf;
            functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].finit = cf->fieldsInitializeFunctionDefinition;
            functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].name = context->DupAtom(name);
            functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].initializePointer = initializePointer;
            functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].initializeGotLf = initializeGotLf;
            functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].is_private = is_private;
            functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].hasDec = hadDec;
            functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].fdecCount = markFdecCount;
            for (int fi = 0; fi < markFdecCount; fi++)
                functionDefinition->fieldMarks[functionDefinition->fieldMarkCount].fdec[fi] = markFdec[fi];
            functionDefinition->fieldMarks[functionDefinition->fieldMarkCount++].var_name = markVariable;
            if (jsAddDecInitializeMarks(s, cf, fcx, nfcx, FALSE))
                goto fail;
            nfcx = 0;
        } else {
            JSParseFunctionEnum func_type;
            JSFunctionKindEnum functionKind;

            if (types) {
                int r = jsSignatureWithoutBody(s);
                if (r < 0)
                    goto fail;
                if (r) {
                    /* overload, abstract or ambient method signature */
                    JSStaticType t;
                    if (s->token.value == '<' && jsSkipTypeParams(s))
                        goto fail;
                    if (jsSkipTypeGroup(s, 0))
                        goto fail;
                    if (s->token.value == ':' && jsParseType(s, &t))
                        goto fail;
                    if (jsParseExpectSemi(s))
                        goto fail;
                    if (name == JS_ATOM_NULL)
                        emitOperation(s, OP_drop); /* computed key */
                    goto next_member;
                }
            }
            func_type = JSParseFunctionEnum::JS_PARSE_FUNC_METHOD;
            functionKind = JS_FUNC_NORMAL;
            if (propertyType == PROP_TYPE_STAR) {
                functionKind = JS_FUNC_GENERATOR;
            } else if (propertyType == PROP_TYPE_ASYNC) {
                functionKind = JS_FUNC_ASYNC;
            } else if (propertyType == PROP_TYPE_ASYNC_STAR) {
                functionKind = JS_FUNC_ASYNC_GENERATOR;
            } else if (name == JS_ATOM_constructor && !isStatic) {
                if (constructorFunctionDefinition) {
                    jsParseError(s, "property constructor appears more than once");
                    goto fail;
                }
                if (classFlags & JS_DEFINE_CLASS_HAS_HERITAGE)
                    func_type = JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR;
                else
                    func_type = JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR;
            }
            if (is_private) {
                classFields[isStatic].needBrand = TRUE;
            }
            if (jsParseFunctionDecl2(s, func_type, functionKind, JS_ATOM_NULL, startPointer, JSParseExportEnum::JS_PARSE_EXPORT_NONE, &methodFunctionDefinition))
                goto fail;
            if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR ||
                func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR) {
                constructorFunctionDefinition = methodFunctionDefinition;
            } else if (is_private || mdecCount) {
                if (mdecCount) {
                    JSAtom cxs[8];
                    int ncx = jsEmitDecoratorsApply(s, mdec, mdecCount, "method", name, isStatic, cxs);
                    if (ncx < 0 || jsAddDecInitializeMarks(s, &classFields[isStatic], cxs, ncx, TRUE))
                        goto fail;
                }
            }
            if (func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR ||
                func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR) {
            } else if (is_private) {
                methodFunctionDefinition->needHomeObject = TRUE; /* needed for brand check */
                if (findPrivateClassField(context, functionDefinition, name,
                                             functionDefinition->scopeLevel) >= 0) {
                privateFieldAlreadyDefined:
                    jsParseError(s, "private class field is already defined");
                    goto fail;
                }
                if (addPrivateClassField(s, functionDefinition, name,
                                            JSVarKindEnum::JS_VAR_PRIVATE_METHOD, isStatic) < 0)
                    goto fail;
                emitOther(s);
                emitOperation(s, OP_set_name);
                emitAtom(s, name);
                emitU16(s, s->currentFunction->scopeLevel);
            } else {
                if (name == JS_ATOM_NULL) {
                    emitOther(s);
                } else {
                    emitAtom(s, name);
                }
                emitU8(s, OP_DEFINE_METHOD_METHOD);
            }
        }
    next_member:
        jsFreeDecorators(s, mdec, mdecCount);
        mdecCount = 0;
        if (isStatic)
            emitOperation(s, OP_swap);
        context->FreeAtom(name);
        name = JS_ATOM_NULL;
    }

    if (s->token.value != '}') {
        jsParseError(s, "expecting '%c'", '}');
        goto fail;
    }

    if (!constructorFunctionDefinition) {
        if (jsParseClassDefaultConstructor(s, classFlags & JS_DEFINE_CLASS_HAS_HERITAGE, &constructorFunctionDefinition))
            goto fail;
    }
    /* patch the constant pool index for the constructor */

    /* store the class source code in the constructor. */
    if (!functionDefinition->stripSource) {
        context->Free(constructorFunctionDefinition->source);
        constructorFunctionDefinition->sourceLength = s->buf_ptr - classStartPointer;
        constructorFunctionDefinition->source = context->Strdup(CString((const char *)classStartPointer,
                                                   constructorFunctionDefinition->sourceLength));
        if (!constructorFunctionDefinition->source)
            goto fail;
    }

    /* consume the '}' */
    if (nextToken(s))
        goto fail;

    {
        ClassFieldsDef *cf = &classFields[0];
        int variableIndex;

        if (cf->needBrand) {
            /* add a private brand to the prototype */
            emitOther(s);
            emitOther(s);
            emitOther(s);
            emitOther(s);

            /* define the brand field in 'this' of the initializer */
            if (!cf->fieldsInitializeFunctionDefinition) {
                if (emitClassInitializeStart(s, cf))
                    goto fail;
            }
            /* patch the start of the function to enable the
               OP_add_brand_instance code */
            cf->hasBrand = TRUE;
        }

        /* store the function to initialize the fields to that it can be
           referenced by the constructor */
        variableIndex = defineVariable(s, functionDefinition, JS_ATOM_class_fields_init,
                             JSVarDefEnum::JS_VAR_DEF_CONST);
        if (variableIndex < 0)
            goto fail;
        if (cf->fieldsInitializeFunctionDefinition) {
            if (emitClassInitializeEnd(s, cf))
                goto fail;
        } else {
            emitOther(s);
        }
        emitU16(s, s->currentFunction->scopeLevel);
    }

    /* drop the prototype */
    emitOther(s);

    if (classFields[1].needBrand) {
        /* add a private brand to the class */
        emitOther(s);
        emitOther(s);
        emitOther(s);
    }

    if (class_name != JS_ATOM_NULL) {
        /* store the class name in the scoped class name variable (it
           is independent from the class statement variable
           definition) */
        emitOther(s);
        emitU16(s, functionDefinition->scopeLevel);
    }

    /* initialize the static fields */
    if (classFields[1].fieldsInitializeFunctionDefinition != NULL) {
        ClassFieldsDef *cf = &classFields[1];
        emitOther(s);
        if (emitClassInitializeEnd(s, cf))
            goto fail;
        emitOperation(s, OP_call_method);
        emitU16(s, 0);
        emitOther(s);
    }

    pop_scope(s);
    pop_scope(s);

    if (cdecCount) {
        if (jsEmitDecoratorsApply(s, cdec, cdecCount, "class", class_name, FALSE, NULL) < 0)
            goto fail;
        jsFreeDecorators(s, cdec, cdecCount);
        cdecCount = 0;
    }

    /* the class statements have a block level scope */
    if (classVariableName != JS_ATOM_NULL) {
        if (defineVariable(s, functionDefinition, classVariableName, JSVarDefEnum::JS_VAR_DEF_LET) < 0)
            goto fail;
        emitU16(s, functionDefinition->scopeLevel);
    } else {
        if (class_name == JS_ATOM_NULL) {
            /* cannot use OP_set_name because the name of the class
               must be defined before the static initializers are
               executed */
            emitOperation(s, OP_set_class_name);
            emitU32(s, 0);
        }
    }

    if (exportFlag != JSParseExportEnum::JS_PARSE_EXPORT_NONE) {
        if (!addExportEntry(s, functionDefinition->module,
                              classVariableName,
                              exportFlag == JSParseExportEnum::JS_PARSE_EXPORT_NAMED ? classVariableName : JS_ATOM_default,
                              JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL))
            goto fail;
    }

    context->FreeAtom(class_name);
    context->FreeAtom(classVariableName);
    functionDefinition->jsMode = savedJsMode;
    return 0;
 fail:
    jsFreeDecorators(s, cdec, cdecCount);
    jsFreeDecorators(s, mdec, mdecCount);
    jsFreeDecorators(s, finit, finitCount);
    context->FreeAtom(name);
    context->FreeAtom(class_name);
    context->FreeAtom(classVariableName);
    functionDefinition->jsMode = savedJsMode;
    return -1;
}

static __exception int jsParseArrayLiteral(JSParseState *s)
{
    uint32_t index;
    BOOL needLength;

    if (nextToken(s))
        return -1;
    /* small regular arrays are created on the stack */
    index = 0;
    while (s->token.value != ']' && index < 32) {
        if (s->token.value == ',' || s->token.value == TOK_ELLIPSIS)
            break;
        if (jsParseAssignExpression(s))
            return -1;
        index++;
        /* accept trailing comma */
        if (s->token.value == ',') {
            if (nextToken(s))
                return -1;
        } else
        if (s->token.value != ']')
            goto done;
    }
    emitU16(s, index);

    /* larger arrays and holes are handled with explicit indices */
    needLength = FALSE;
    while (s->token.value != ']' && index < 0x7fffffff) {
        if (s->token.value == TOK_ELLIPSIS)
            break;
        needLength = TRUE;
        if (s->token.value != ',') {
            if (jsParseAssignExpression(s))
                return -1;
            emitU32(s, __JS_AtomFromUInt32(index));
            needLength = FALSE;
        }
        index++;
        /* accept trailing comma */
        if (s->token.value == ',') {
            if (nextToken(s))
                return -1;
        } else
        if (s->token.value != ']')
            goto done;
    }
    if (s->token.value == ']') {
        if (needLength) {
            /* Set the length: Cannot use OP_define_field because
               length is not configurable */
            emitOther(s);
            emitU32(s, index);
            emitAtom(s, JS_ATOM_length);
        }
        goto done;
    }

    /* huge arrays and spread elements require a dynamic index on the stack */
    emitU32(s, index);

    /* stack has array, index */
    while (s->token.value != ']') {
        if (s->token.value == TOK_ELLIPSIS) {
            if (nextToken(s))
                return -1;
            if (jsParseAssignExpression(s))
                return -1;
#if 1
            emitOperation(s, OP_append);
#else
            int labelNext, labelDone;
            labelNext = newLabel(s);
            labelDone = newLabel(s);
            /* enumerate object */
            emitOther(s);
            emitOther(s);
            emitOther(s);
            emit_label(s, labelNext);
            /* on stack: enum_rec array idx */
            emitU8(s, 2);
            emitGoto(s, OP_if_true, labelDone);
            /* append element */
            /* enum_rec array idx val -> enum_rec array new_idx */
            emitOther(s);
            emitOther(s);
            emitGoto(s, OP_goto, labelNext);
            emit_label(s, labelDone);
            /* close enumeration */
            emitOther(s); /* drop undef val */
            emitOther(s); /* drop enum_rec */
            emitOther(s);
            emitOther(s);
#endif
        } else {
            needLength = TRUE;
            if (s->token.value != ',') {
                if (jsParseAssignExpression(s))
                    return -1;
                /* a idx val */
                emitOther(s);
                needLength = FALSE;
            }
            emitOther(s);
        }
        if (s->token.value != ',')
            break;
        if (nextToken(s))
            return -1;
    }
    if (needLength) {
        /* Set the length: cannot use OP_define_field because
           length is not configurable */
        emitOther(s);    /* array length - array array length */
        emitAtom(s, JS_ATOM_length);
    } else {
        emitOther(s);    /* array length - array */
    }
done:
    return jsParseExpect(s, ']');
}

/* check if scope chain contains a with statement */
static BOOL hasWithScope(JSFunctionDef *s, int scopeLevel)
{
    while (s) {
        /* no with in strict mode */
        if (!(s->jsMode & JS_MODE_STRICT)) {
            int scopeIndex = s->scopes[scopeLevel].first;
            while (scopeIndex >= 0) {
                JSVarDef *variableDefinition = &s->variables[scopeIndex];
                if (variableDefinition->var_name == JS_ATOM__with_)
                    return TRUE;
                scopeIndex = variableDefinition->scopeNext;
            }
        }
        /* check parent scopes */
        scopeLevel = s->parentScopeLevel;
        s = s->parent;
    }
    return FALSE;
}

static __exception int get_lvalue(JSParseState *s, int *popcode, int *pscope,
                                  JSAtom *pname, int *plabel, int *pdepth, BOOL keep,
                                  int token)
{
    JSFunctionDef *functionDefinition;
    int opcode, scope, label, depth;
    JSAtom name;

    /* we check the last opcode to get the lvalue type */
    functionDefinition = s->currentFunction;
    scope = 0;
    name = JS_ATOM_NULL;
    label = -1;
    switch(opcode = getPreviousOpcode(functionDefinition)) {
    case OP_scope_get_var:
        name = functionDefinition->lastAtom;
        scope = functionDefinition->lastScope;
        if ((name == JS_ATOM_arguments || name == JS_ATOM_eval) &&
            (functionDefinition->jsMode & JS_MODE_STRICT)) {
            return jsParseError(s, "invalid lvalue in strict mode");
        }
        if (name == JS_ATOM_this || name == JS_ATOM_new_target)
            goto invalidLvalue;
        if (hasWithScope(functionDefinition, scope)) {
            depth = 2;  /* will generate OP_get_ref_value */
        } else {
            depth = 0;
        }
        break;
    case OP_get_field:
        name = functionDefinition->lastAtom;
        depth = 1;
        break;
    case OP_scope_get_private_field:
        name = functionDefinition->lastAtom;
        scope = functionDefinition->lastScope;
        depth = 1;
        break;
    case OP_get_array_el:
        depth = 2;
        break;
    case OP_get_super_value:
        depth = 3;
        break;
    case OP_call:
    case OP_call_method:
        /* Annex B: allow call expression as assignment target in
           non-strict mode, but throw ReferenceError at runtime. */
        if ((functionDefinition->jsMode & JS_MODE_STRICT) ||
            token == TOK_LAND_ASSIGN || token == TOK_LOR_ASSIGN ||
            token == TOK_DOUBLE_QUESTION_MARK_ASSIGN ||
            token == '[' || token == '{') {
            goto invalidLvalue;
        }
        emitOperation(s, OP_throw_error);
        emitU32(s, JS_ATOM_NULL);
        emitU8(s, JS_THROW_ERROR_INVALID_LVALUE_CALL);
        opcode = OP_call;
        depth = 0;
        break;
    default:
    invalidLvalue:
        if (token == TOK_FOR) {
            return jsParseError(s, "invalid for in/of left hand-side");
        } else if (token == TOK_INC || token == TOK_DEC) {
            return jsParseError(s, "invalid increment/decrement operand");
        } else if (token == '[' || token == '{') {
            return jsParseError(s, "invalid destructuring target");
        } else {
            return jsParseError(s, "invalid assignment left-hand side");
        }
    }
    /* remove the last opcode */
    if (opcode != OP_call) {
        functionDefinition->lastOperation = -1;
    }
    
    if (keep) {
        /* get the value but keep the object/fields on the stack */
        switch(opcode) {
        case OP_scope_get_var:
            if (depth != 0) {
                label = newLabel(s);
                if (label < 0)
                    return -1;
                emitU16(s, scope);
                updateLabel(functionDefinition, label, 1);
                emitOperation(s, OP_get_ref_value);
                opcode = OP_get_ref_value;
            } else {
                emitOperation(s, OP_scope_get_var);
                emitAtom(s, name);
                emitU16(s, scope);
            }
            break;
        case OP_get_field:
            emitOperation(s, OP_get_field2);
            emitAtom(s, name);
            break;
        case OP_scope_get_private_field:
            emitOperation(s, OP_scope_get_private_field2);
            emitAtom(s, name);
            emitU16(s, scope);
            break;
        case OP_get_array_el:
            emitOther(s);
            break;
        case OP_get_super_value:
            emitOther(s);
            emitOther(s);
            emitOperation(s, OP_get_super_value);
            break;
        case OP_call:
            break;
        default:
            s->context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "get_lvalue: unhandled opcode");
            return -1;
        }
    } else {
        switch(opcode) {
        case OP_scope_get_var:
            if (depth != 0) {
                label = newLabel(s);
                if (label < 0)
                    return -1;
                emitU16(s, scope);
                updateLabel(functionDefinition, label, 1);
                opcode = OP_get_ref_value;
            }
            break;
        default:
            break;
        }
    }

    *popcode = opcode;
    *pscope = scope;
    /* name has refcount for OP_get_field and OP_get_ref_value,
       and JS_ATOM_NULL for other opcodes */
    *pname = s->context->DupAtom(name); /* the scratch keeps its own reference */
    *plabel = label;
    if (pdepth)
        *pdepth = depth;
    return 0;
}

enum class PutLValueEnum {
    PUT_LVALUE_NOKEEP, /* [depth] v -> */
    PUT_LVALUE_NOKEEP_DEPTH, /* [depth] v -> , keep depth (currently
                                just disable optimizations) */
    PUT_LVALUE_KEEP_TOP,  /* [depth] v -> v */
    PUT_LVALUE_KEEP_SECOND, /* [depth] v0 v -> v0 */
    PUT_LVALUE_NOKEEP_BOTTOM, /* v [depth] -> */
};

/* a store to an exported variable of an enclosing namespace body is mirrored onto
   the namespace object (the argument of the body, named like the namespace) */
static void jsNamespaceMirror(JSParseState *s, JSAtom name)
{
    JSFunctionDef *f, *ns = NULL;
    int i, n = 0;
    for (f = s->currentFunction; f; f = f->parent) {
        if (f->is_namespace) { ns = f; break; }
        for (i = 0; i < f->variableCount; i++)
            if (f->variables[i].var_name == name) return;
        for (i = 0; i < f->arg_count; i++)
            if (f->arguments[i].var_name == name) return;
    }
    if (!ns || ns->arg_count < 1)
        return;
    for (i = 0; i < ns->variableCount; i++)
        if (ns->variables[i].var_name == name) {
            n++;
            if (!ns->variables[i].isNanosecondsExport) return;
        }
    if (n != 1)
        return;
    s->currentFunction->nanosecondsSync = TRUE;
    emitOperation(s, OP_scope_get_var);
    emitAtom(s, ns->arguments[0].var_name);
    emitU16(s, s->currentFunction->scopeLevel);
    emitOperation(s, OP_scope_get_var);
    emitAtom(s, name);
    emitU16(s, s->currentFunction->scopeLevel);
    emitAtom(s, name);
}

/* name has a live reference. 'is_let' is only used with opcode =
   OP_scope_get_var which is never generated by get_lvalue(). */
static void putLvalue(JSParseState *s, int opcode, int scope,
                       JSAtom name, int label, PutLValueEnum special,
                       BOOL isLet)
{
    switch(opcode) {
    case OP_scope_get_var:
        /* depth = 0 */
        switch(special) {
        case PutLValueEnum::PUT_LVALUE_NOKEEP:
        case PutLValueEnum::PUT_LVALUE_NOKEEP_DEPTH:
        case PutLValueEnum::PUT_LVALUE_KEEP_SECOND:
        case PutLValueEnum::PUT_LVALUE_NOKEEP_BOTTOM:
            break;
        case PutLValueEnum::PUT_LVALUE_KEEP_TOP:
            emitOther(s);
            break;
        default:
            s->context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "put_lvalue: unhandled special (depth 0)");
            return;
        }
        break;
    case OP_get_field:
    case OP_scope_get_private_field:
        /* depth = 1 */
        switch(special) {
        case PutLValueEnum::PUT_LVALUE_NOKEEP:
        case PutLValueEnum::PUT_LVALUE_NOKEEP_DEPTH:
            break;
        case PutLValueEnum::PUT_LVALUE_KEEP_TOP:
            emitOther(s); /* obj v -> v obj v */
            break;
        case PutLValueEnum::PUT_LVALUE_KEEP_SECOND:
            emitOther(s); /* obj v0 v -> v0 obj v */
            break;
        case PutLValueEnum::PUT_LVALUE_NOKEEP_BOTTOM:
            emitOther(s);
            break;
        default:
            s->context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "put_lvalue: unhandled special (depth 1)");
            return;
        }
        break;
    case OP_get_array_el:
    case OP_get_ref_value:
        /* depth = 2 */
        if (opcode == OP_get_ref_value) {
            s->context->FreeAtom(name);
            emit_label(s, label);
        }
        switch(special) {
        case PutLValueEnum::PUT_LVALUE_NOKEEP:
            emitOther(s); /* will trigger optimization */
            break;
        case PutLValueEnum::PUT_LVALUE_NOKEEP_DEPTH:
            break;
        case PutLValueEnum::PUT_LVALUE_KEEP_TOP:
            emitOther(s); /* obj prop v -> v obj prop v */
            break;
        case PutLValueEnum::PUT_LVALUE_KEEP_SECOND:
            emitOther(s); /* obj prop v0 v -> v0 obj prop v */
            break;
        case PutLValueEnum::PUT_LVALUE_NOKEEP_BOTTOM:
            emitOther(s);
            break;
        default:
            s->context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "put_lvalue: unhandled special (depth 2)");
            return;
        }
        break;
    case OP_get_super_value:
        /* depth = 3 */
        switch(special) {
        case PutLValueEnum::PUT_LVALUE_NOKEEP:
        case PutLValueEnum::PUT_LVALUE_NOKEEP_DEPTH:
            break;
        case PutLValueEnum::PUT_LVALUE_KEEP_TOP:
            emitOther(s); /* this obj prop v -> v this obj prop v */
            break;
        case PutLValueEnum::PUT_LVALUE_KEEP_SECOND:
            emitOther(s); /* this obj prop v0 v -> v0 this obj prop v */
            break;
        case PutLValueEnum::PUT_LVALUE_NOKEEP_BOTTOM:
            emitOther(s);
            break;
        default:
            s->context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "put_lvalue: unhandled special (depth 3)");
            return;
        }
        break;
    case OP_call:
    default:
        break;
    }

    switch(opcode) {
    case OP_scope_get_var:  /* val -- */
        emitOperation(s, isLet ? OP_scope_put_var_init : OP_scope_put_var);
        emitAtomOwned(s, name);  /* has refcount */
        emitU16(s, scope);
        if (!isLet && (s->currentFunction->jsMode & JS_MODE_TYPES))
            jsNamespaceMirror(s, name);
        break;
    case OP_get_field:
        emitOther(s);
        emitAtomOwned(s, name);  /* name has refcount */
        break;
    case OP_scope_get_private_field:
        emitOther(s);
        emitAtomOwned(s, name);  /* name has refcount */
        emitU16(s, scope);
        break;
    case OP_get_array_el:
        emitOther(s);
        break;
    case OP_get_ref_value:
        emitOther(s);
        break;
    case OP_get_super_value:
        emitOther(s);
        break;
    case OP_call:
        break;
    default:
        s->context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "put_lvalue: unhandled opcode");
        return;
    }
}

static __exception int jsParseExpressionParen(JSParseState *s)
{
    if (jsParseExpect(s, '('))
        return -1;
    if (jsParseExpression(s))
        return -1;
    if (jsParseExpect(s, ')'))
        return -1;
    return 0;
}

static int jsUnsupportedKeyword(JSParseState *s, JSAtom atom)
{
    char buffer[ATOM_GET_STR_BUF_SIZE];
    return jsParseError(s, "unsupported keyword: %s",
                          JS_AtomGetStr(s->context, buffer, sizeof(buffer), atom));
}

static __exception int jsDefineVariable(JSParseState *s, JSAtom name, int token)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    JSVarDefEnum variableDefinitionType;

    if (name == JS_ATOM_yield && functionDefinition->functionKind == JS_FUNC_GENERATOR) {
        return jsParseError(s, "yield is a reserved identifier");
    }
    if ((name == JS_ATOM_arguments || name == JS_ATOM_eval)
    &&  (functionDefinition->jsMode & JS_MODE_STRICT)) {
        return jsParseError(s, "invalid variable name in strict mode");
    }
    if (name == JS_ATOM_let
    &&  (token == TOK_LET || token == TOK_CONST)) {
        return jsParseError(s, "invalid lexical variable name");
    }
    switch(token) {
    case TOK_LET:
        variableDefinitionType = JSVarDefEnum::JS_VAR_DEF_LET;
        break;
    case TOK_CONST:
        variableDefinitionType = JSVarDefEnum::JS_VAR_DEF_CONST;
        break;
    case TOK_VAR:
        variableDefinitionType = JSVarDefEnum::JS_VAR_DEF_VAR;
        break;
    case TOK_CATCH:
        variableDefinitionType = JSVarDefEnum::JS_VAR_DEF_CATCH;
        break;
    case TOK_USING:
        variableDefinitionType = JSVarDefEnum::JS_VAR_DEF_USING;
        break;
    default:
        s->context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_define_var: unhandled tok");
        return -1;
    }
    if (defineVariable(s, functionDefinition, name, variableDefinitionType) < 0)
        return -1;
    return 0;
}

static void jsEmitSpreadCode(JSParseState *s, int depth)
{
    int labelRestNext, labelRestDone;

    /* XXX: could check if enum object is an actual array and optimize
       slice extraction. enumeration record and target array are in a
       different order from OP_append case. */
    /* enum_rec xxx -- enum_rec xxx array 0 */
    emitU16(s, 0);
    emitU32(s, 0);
    emit_label(s, labelRestNext = newLabel(s));
    emitU8(s, 2 + depth);
    labelRestDone = emitGoto(s, OP_if_true, -1);
    /* array idx val -- array idx */
    emitOther(s);
    emitOther(s);
    emitGoto(s, OP_goto, labelRestNext);
    emit_label(s, labelRestDone);
    /* enum_rec xxx array idx undef -- enum_rec xxx array */
    emitOther(s);
    emitOther(s);
}

static int jsParseCheckDuplicateParameter(JSParseState *s, JSAtom name)
{
    /* Check for duplicate parameter names */
    JSFunctionDef *functionDefinition = s->currentFunction;
    int i;
    for (i = 0; i < functionDefinition->arg_count; i++) {
        if (functionDefinition->arguments[i].var_name == name)
            goto duplicate;
    }
    for (i = 0; i < functionDefinition->variableCount; i++) {
        if (functionDefinition->variables[i].var_name == name)
            goto duplicate;
    }
    return 0;

duplicate:
    return jsParseError(s, "duplicate parameter names not allowed in this context");
}

/* tok = TOK_VAR, TOK_LET or TOK_CONST. Return whether a reference
   must be taken to the variable for proper 'with' or global variable
   evaluation */
/* Note: this function is needed only because variable references are
   not yet optimized in destructuring */
static BOOL needVariableReference(JSParseState *s, int token)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    if (token != TOK_VAR)
        return FALSE; /* no reference for let/const */
    if (functionDefinition->jsMode & JS_MODE_STRICT) {
        if (!functionDefinition->is_global_var)
            return FALSE; /* local definitions in strict mode in function or direct eval */
        if (s->isModule)
            return FALSE; /* in a module global variables are like closure variables */
    }
    return TRUE;
}

static JSAtom jsParseDestructuringVariable(JSParseState *s, int token, int isArgument)
{
    JSAtom name;

    if (!(s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved)
    ||  ((s->currentFunction->jsMode & JS_MODE_STRICT) &&
         (s->token.u.identifier.atom == JS_ATOM_eval || s->token.u.identifier.atom == JS_ATOM_arguments))) {
        jsParseError(s, "invalid destructuring target");
        return JS_ATOM_NULL;
    }
    name = s->context->DupAtom(s->token.u.identifier.atom);
    if (isArgument && jsParseCheckDuplicateParameter(s, name))
        goto fail;
    if (nextToken(s))
        goto fail;

    return name;
fail:
    s->context->FreeAtom(name);
    return JS_ATOM_NULL;
}

/* Return -1 if error, 0 if no initializer, 1 if an initializer is
   present at the top level. */
static int jsParseDestructuringElement(JSParseState *s, int token, int isArgument,
                                        int hasval, int hasEllipsis,
                                        BOOL allowInitializer, BOOL exportFlag)
{
    int labelParse, labelAssign, labelDone, labelLvalue, depthLvalue;
    JSAtom prop_name, var_name;
    int opcode, scope, tok1, skipBits;
    BOOL has_initializer;

    if (hasEllipsis < 0) {
        /* pre-parse destructuration target for spread detection */
        jsParseSkipParensToken(s, &skipBits, FALSE);
        hasEllipsis = skipBits & SKIP_HAS_ELLIPSIS;
    }

    labelParse = newLabel(s);
    labelAssign = newLabel(s);

    if (hasval) {
        /* consume value from the stack */
        emitOther(s);
        emitOther(s);
        emitOther(s);
        emitGoto(s, OP_if_true, labelParse);
        emit_label(s, labelAssign);
    } else {
        emitGoto(s, OP_goto, labelParse);
        emit_label(s, labelAssign);
        /* leave value on the stack */
        emitOther(s);
    }
    if (s->token.value == '{') {
        if (nextToken(s))
            return -1;
        /* throw an exception if the value cannot be converted to an object */
        emitOther(s);
        if (hasEllipsis) {
            /* add excludeList on stack just below src object */
            emitOther(s);
            emitOther(s);
        }
        while (s->token.value != '}') {
            int propertyType;
            if (s->token.value == TOK_ELLIPSIS) {
                if (!hasEllipsis) {
                    s->context->ThrowInternalError("unexpected ellipsis token");
                    return -1;
                }
                if (nextToken(s))
                    return -1;
                if (token) {
                    var_name = jsParseDestructuringVariable(s, token, isArgument);
                    if (var_name == JS_ATOM_NULL)
                        return -1;
                    if (needVariableReference(s, token)) {
                        /* Must make a reference for proper `with` semantics */
                        emitOperation(s, OP_scope_get_var);
                        emitAtom(s, var_name);
                        emitU16(s, s->currentFunction->scopeLevel);
                        s->context->FreeAtom(var_name);
                        goto lvalue0;
                    } else {
                        opcode = OP_scope_get_var;
                        scope = s->currentFunction->scopeLevel;
                        labelLvalue = -1;
                        depthLvalue = 0;
                    }
                } else {
                    if (jsParseLeftHandSideExpression(s))
                        return -1;
                lvalue0:
                    if (get_lvalue(s, &opcode, &scope, &var_name,
                                   &labelLvalue, &depthLvalue, FALSE, '{'))
                        return -1;
                }
                if (s->token.value != '}') {
                    jsParseError(s, "assignment rest property must be last");
                    goto variableError;
                }
                emitOther(s);  /* target */
                emitU8(s, 0 | ((depthLvalue + 1) << 2) | ((depthLvalue + 2) << 5));
                goto setValue;
            }
            propertyType = jsParsePropertyName(s, &prop_name, FALSE, TRUE, FALSE);
            if (propertyType < 0)
                return -1;
            var_name = JS_ATOM_NULL;
            if (propertyType == PROP_TYPE_IDENT) {
                if (jsParseExpect(s, ':'))
                    goto propertyError;
                if ((s->token.value == '[' || s->token.value == '{')
                    &&  ((tok1 = jsParseSkipParensToken(s, &skipBits, FALSE)) == ',' ||
                         tok1 == '=' || tok1 == '}')) {
                    if (prop_name == JS_ATOM_NULL) {
                        /* computed property name on stack */
                        if (hasEllipsis) {
                            /* define the property in excludeList */
                            emitOther(s); /* avoid calling ToString twice */
                            emitOther(s); /* TOS: src excludeList prop */
                            emitOther(s); /* TOS: src excludeList prop null */
                            emitOther(s); /* TOS: src excludeList prop */
                            emitOther(s); /* TOS: excludeList src prop */
                        }
                        /* get the computed property from the source object */
                        emitOperation(s, OP_get_array_el2);
                    } else {
                        /* named property */
                        if (hasEllipsis) {
                            /* define the property in excludeList */
                            emitOther(s); /* TOS: src excludeList */
                            emitOther(s); /* TOS: src excludeList null */
                            emitAtom(s, prop_name);
                            emitOther(s); /* TOS: excludeList src */
                        }
                        /* get the named property from the source object */
                        emitOperation(s, OP_get_field2);
                        emitAtomOwned(s, prop_name);
                    }
                    if (jsParseDestructuringElement(s, token, isArgument, TRUE, -1, TRUE, exportFlag) < 0)
                        return -1;
                    if (s->token.value == '}')
                        break;
                    /* accept a trailing comma before the '}' */
                    if (jsParseExpect(s, ','))
                        return -1;
                    continue;
                }
                if (prop_name == JS_ATOM_NULL) {
                    emitOther(s);
                    if (hasEllipsis) {
                        /* define the property in excludeList */
                        emitOther(s);
                        emitOther(s);
                        emitOther(s);
                        emitOther(s);
                    }
                    /* source prop -- source source prop */
                    emitOther(s);
                } else {
                    if (hasEllipsis) {
                        /* define the property in excludeList */
                        emitOther(s);
                        emitOther(s);
                        emitAtom(s, prop_name);
                        emitOther(s);
                    }
                    /* source -- source source */
                    emitOther(s);
                }
                if (token) {
                    var_name = jsParseDestructuringVariable(s, token, isArgument);
                    if (var_name == JS_ATOM_NULL)
                        goto propertyError;
                    if (needVariableReference(s, token)) {
                        /* Must make a reference for proper `with` semantics */
                        emitOperation(s, OP_scope_get_var);
                        emitAtom(s, var_name);
                        emitU16(s, s->currentFunction->scopeLevel);
                        s->context->FreeAtom(var_name);
                        goto lvalue1;
                    } else {
                        /* no need to make a reference for let/const */
                        opcode = OP_scope_get_var;
                        scope = s->currentFunction->scopeLevel;
                        labelLvalue = -1;
                        depthLvalue = 0;
                    }
                } else {
                    if (jsParseLeftHandSideExpression(s))
                        goto propertyError;
                lvalue1:
                    if (get_lvalue(s, &opcode, &scope, &var_name,
                                   &labelLvalue, &depthLvalue, FALSE, '{'))
                        goto propertyError;
                    /* swap ref and lvalue object if any */
                    if (prop_name == JS_ATOM_NULL) {
                        switch(depthLvalue) {
                        case 0:
                            break;
                        case 1:
                            /* source prop x -> x source prop */
                            emitOther(s);
                            break;
                        case 2:
                            /* source prop x y -> x y source prop */
                            emitOther(s);   /* t p2 s p1 */
                            break;
                        case 3:
                            /* source prop x y z -> x y z source prop */
                            emitOther(s);
                            emitOther(s);
                            break;
                        default:
                            s->context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_parse_destructuring_element: unhandled depth_lvalue (computed prop)");
                            goto propertyError;
                        }
                    } else {
                        switch(depthLvalue) {
                        case 0:
                            break;
                        case 1:
                            /* source x -> x source */
                            emitOther(s);
                            break;
                        case 2:
                            /* source x y -> x y source */
                            emitOther(s);
                            break;
                        case 3:
                            /* source x y z -> x y z source */
                            emitOther(s);
                            break;
                        default:
                            s->context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_parse_destructuring_element: unhandled depth_lvalue");
                            goto propertyError;
                        }
                    }
                }
                if (prop_name == JS_ATOM_NULL) {
                    /* computed property name on stack */
                    /* XXX: should have OP_get_array_el2x with depth */
                    /* source prop -- val */
                    emitOperation(s, OP_get_array_el);
                } else {
                    /* named property */
                    /* XXX: should have OP_get_field2x with depth */
                    /* source -- val */
                    emitOperation(s, OP_get_field);
                    emitAtomOwned(s, prop_name);
                }
            } else {
                /* prop_type = PROP_TYPE_VAR, cannot be a computed property */
                if (isArgument && jsParseCheckDuplicateParameter(s, prop_name))
                    goto propertyError;
                if ((s->currentFunction->jsMode & JS_MODE_STRICT) &&
                    (prop_name == JS_ATOM_eval || prop_name == JS_ATOM_arguments)) {
                    jsParseError(s, "invalid destructuring target");
                    goto propertyError;
                }
                if (hasEllipsis) {
                    /* define the property in excludeList */
                    emitOther(s);
                    emitOther(s);
                    emitAtom(s, prop_name);
                    emitOther(s);
                }
                if (!token || needVariableReference(s, token)) {
                    /* generate reference */
                    /* source -- source source */
                    emitOther(s);
                    emitOperation(s, OP_scope_get_var);
                    emitAtom(s, prop_name);
                    emitU16(s, s->currentFunction->scopeLevel);
                    goto lvalue1;
                } else {
                    /* no need to make a reference for let/const */
                    var_name = s->context->DupAtom(prop_name);
                    opcode = OP_scope_get_var;
                    scope = s->currentFunction->scopeLevel;
                    labelLvalue = -1;
                    depthLvalue = 0;
                    
                    /* source -- source val */
                    emitOperation(s, OP_get_field2);
                    emitAtomOwned(s, prop_name);
                }
            }
        setValue:
            if (token) {
                if (jsDefineVariable(s, var_name, token))
                    goto variableError;
                if (exportFlag) {
                    if (!addExportEntry(s, s->currentFunction->module, var_name, var_name,
                                          JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL))
                        goto variableError;
                }
                scope = s->currentFunction->scopeLevel; /* XXX: check */
            }
            if (s->token.value == '=') {  /* handle optional default value */
                int labelHasval;
                emitOther(s);
                emitOther(s);
                emitOther(s);
                labelHasval = emitGoto(s, OP_if_false, -1);
                if (nextToken(s))
                    goto variableError;
                emitOther(s);
                if (jsParseAssignExpression(s))
                    goto variableError;
                if (opcode == OP_scope_get_var || opcode == OP_get_ref_value)
                    setObjectName(s, var_name);
                emit_label(s, labelHasval);
            }
            /* store value into lvalue object */
            putLvalue(s, opcode, scope, var_name, labelLvalue,
                       PutLValueEnum::PUT_LVALUE_NOKEEP_DEPTH,
                       (token == TOK_CONST || token == TOK_LET));
            if (s->token.value == '}')
                break;
            /* accept a trailing comma before the '}' */
            if (jsParseExpect(s, ','))
                return -1;
        }
        /* drop the source object */
        emitOther(s);
        if (hasEllipsis) {
            emitOther(s); /* pop excludeList */
        }
        if (nextToken(s))
            return -1;
    } else if (s->token.value == '[') {
        BOOL hasSpread;
        int enumDepth;
        BlockEnv blockEnv;

        if (nextToken(s))
            return -1;
        /* the block environment is only needed in generators in case
           'yield' triggers a 'return' */
        pushBreakEntry(s->currentFunction, &blockEnv,
                         JS_ATOM_NULL, -1, -1, 2);
        blockEnv.hasIterator = TRUE;
        emitOther(s);
        hasSpread = FALSE;
        while (s->token.value != ']') {
            /* get the next value */
            if (s->token.value == TOK_ELLIPSIS) {
                if (nextToken(s))
                    return -1;
                if (s->token.value == ',' || s->token.value == ']')
                    return jsParseError(s, "missing binding pattern...");
                hasSpread = TRUE;
            }
            if (s->token.value == ',') {
                /* do nothing, skip the value, has_spread is false */
                emitU8(s, 0);
                emitOther(s);
                emitOther(s);
            } else if ((s->token.value == '[' || s->token.value == '{')
                   &&  ((tok1 = jsParseSkipParensToken(s, &skipBits, FALSE)) == ',' ||
                        tok1 == '=' || tok1 == ']')) {
                if (hasSpread) {
                    if (tok1 == '=')
                        return jsParseError(s, "rest element cannot have a default value");
                    jsEmitSpreadCode(s, 0);
                } else {
                    emitU8(s, 0);
                    emitOther(s);
                }
                if (jsParseDestructuringElement(s, token, isArgument, TRUE, skipBits & SKIP_HAS_ELLIPSIS, TRUE, exportFlag) < 0)
                    return -1;
            } else {
                var_name = JS_ATOM_NULL;
                if (token) {
                    var_name = jsParseDestructuringVariable(s, token, isArgument);
                    if (var_name == JS_ATOM_NULL)
                        goto variableError;
                    if (jsDefineVariable(s, var_name, token))
                        goto variableError;
                    if (exportFlag) {
                        if (!addExportEntry(s, s->currentFunction->module, var_name, var_name,
                                              JSExportTypeEnum::JS_EXPORT_TYPE_LOCAL))
                            goto variableError;
                    }
                    if (needVariableReference(s, token)) {
                        /* Must make a reference for proper `with` semantics */
                        emitOperation(s, OP_scope_get_var);
                        emitAtom(s, var_name);
                        emitU16(s, s->currentFunction->scopeLevel);
                        s->context->FreeAtom(var_name);
                        goto lvalue2;
                    } else {
                        /* no need to make a reference for let/const */
                        opcode = OP_scope_get_var;
                        scope = s->currentFunction->scopeLevel;
                        labelLvalue = -1;
                        enumDepth = 0;
                    }
                } else {
                    if (jsParseLeftHandSideExpression(s))
                        return -1;
                lvalue2:
                    if (get_lvalue(s, &opcode, &scope, &var_name,
                                   &labelLvalue, &enumDepth, FALSE, '[')) {
                        return -1;
                    }
                }
                if (hasSpread) {
                    jsEmitSpreadCode(s, enumDepth);
                } else {
                    emitU8(s, enumDepth);
                    emitOther(s);
                }
                if (s->token.value == '=' && !hasSpread) {
                    /* handle optional default value */
                    int labelHasval;
                    emitOther(s);
                    emitOther(s);
                    emitOther(s);
                    labelHasval = emitGoto(s, OP_if_false, -1);
                    if (nextToken(s))
                        goto variableError;
                    emitOther(s);
                    if (jsParseAssignExpression(s))
                        goto variableError;
                    if (opcode == OP_scope_get_var || opcode == OP_get_ref_value)
                        setObjectName(s, var_name);
                    emit_label(s, labelHasval);
                }
                /* store value into lvalue object */
                putLvalue(s, opcode, scope, var_name,
                           labelLvalue, PutLValueEnum::PUT_LVALUE_NOKEEP_DEPTH,
                           (token == TOK_CONST || token == TOK_LET));
            }
            if (s->token.value == ']')
                break;
            if (hasSpread)
                return jsParseError(s, "rest element must be the last one");
            /* accept a trailing comma before the ']' */
            if (jsParseExpect(s, ','))
                return -1;
        }
        /* close iterator object:
           if completed, enum_obj has been replaced by undefined */
        emitOther(s);
        popBreakEntry(s);
        if (nextToken(s))
            return -1;
    } else {
        return jsParseError(s, "invalid assignment syntax");
    }
    if (isArgument && s->token.value == ':' && (s->currentFunction->jsMode & JS_MODE_TYPES)) {
        /* type annotation of a destructured parameter: erased */
        JSStaticType t;
        if (jsParseType(s, &t))
            return -1;
    }
    if (s->token.value == '=' && allowInitializer) {
        labelDone = emitGoto(s, OP_goto, -1);
        if (nextToken(s))
            return -1;
        emit_label(s, labelParse);
        if (hasval)
            emitOperation(s, OP_drop);
        if (jsParseAssignExpression(s))
            return -1;
        emitGoto(s, OP_goto, labelAssign);
        emit_label(s, labelDone);
        has_initializer = TRUE;
    } else {
        /* normally hasval is true except if
           js_parse_skip_parens_token() was wrong in the parsing */
        //        assert(hasval);
        if (!hasval) {
            jsParseError(s, "too complicated destructuring expression");
            return -1;
        }
        /* remove test and decrement label ref count */
        s->currentFunction->labelSlots[labelParse].ref_count--;
        has_initializer = FALSE;
    }
    return has_initializer;

 propertyError:
    s->context->FreeAtom(prop_name);
 variableError:
    s->context->FreeAtom(var_name);
    return -1;
}

enum class FuncCallType {
    FUNC_CALL_NORMAL,
    FUNC_CALL_NEW,
    FUNC_CALL_SUPER_CTOR,
    FUNC_CALL_TEMPLATE,
};

static void optionalChainTest(JSParseState *s, int *poptionalChainingLabel,
                                int dropCount)
{
    int labelNext, i;
    if (*poptionalChainingLabel < 0)
        *poptionalChainingLabel = newLabel(s);
   /* XXX: could be more efficient with a specific opcode */
    emitOther(s);
    emitOther(s);
    labelNext = emitGoto(s, OP_if_false, -1);
    for(i = 0; i < dropCount; i++)
        emitOperation(s, OP_drop);
    emitOther(s);
    emitGoto(s, OP_goto, *poptionalChainingLabel);
    emit_label(s, labelNext);
}

/* allowed parse_flags: PF_POSTFIX_CALL */
static __exception int jsParsePostfixExpression(JSParseState *s, int parseFlags)
{
    FuncCallType callType;
    int optionalChainingLabel;
    BOOL acceptLparen = (parseFlags & PF_POSTFIX_CALL) != 0;
    const uint8_t *operationTokenPointer;
    BOOL noIndex = s->decExpression;

    s->decExpression = FALSE;
    callType = FuncCallType::FUNC_CALL_NORMAL;
    switch(s->token.value) {
    case TOK_NUMBER:
        {
            JSValue value;
            value = s->token.u.number.value;

            if (value.tag() == JS_TAG_INT) {
                emitU32(s, value.as_int());
            } else if (value.tag() == JS_TAG_SHORT_BIG_INT) {
                int64_t v;
                v = value.asShortBigInt();
                if (v >= INT32_MIN && v <= INT32_MAX) {
                    emitU32(s, v);
                } else {
                    goto largeNumber;
                }
            } else {
            largeNumber:
                if (emitPushConst(s, value, 0) < 0)
                    return -1;
            }
        }
        if (nextToken(s))
            return -1;
        break;
    case TOK_TEMPLATE:
        if (jsParseTemplate(s, 0, NULL))
            return -1;
        break;
    case TOK_STRING:
        if (emitPushConst(s, s->token.u.str.str, 1))
            return -1;
        if (nextToken(s))
            return -1;
        break;

    case TOK_DIV_ASSIGN:
        s->buf_ptr -= 2;
        goto parseRegexp;
    case '/':
        s->buf_ptr--;
    parseRegexp:
        {
            JSValue str;
            int returnValue;
            if (!s->context->compileRegexp)
                return jsParseError(s, "RegExp are not supported");
            /* the previous token is '/' or '/=', so no need to free */
            if (jsParseRegexp(s))
                return -1;
            returnValue = emitPushConst(s, s->token.u.regexp.body, 0);
            str = s->context->compileRegexp(s->context, s->token.u.regexp.body,
                                         s->token.u.regexp.flags);
            if (JS_IsException(str)) {
                /* add the line number info */
                int line_num, colNumber;
                line_num = getLineCol(&colNumber, s->buf_start, s->token.pointer - s->buf_start);
                buildBacktrace(s->context, s->context->runtime->current_exception,
                                s->filename, line_num + 1, colNumber + 1, 0);
                return -1;
            }
            returnValue = emitPushConst(s, str, 0);
            s->context->FreeValue(str);
            if (returnValue)
                return -1;
            /* we use a specific opcode to be sure the correct
               function is called (otherwise the bytecode would have
               to be verified by the RegExp constructor) */
            emitOther(s);
            if (nextToken(s))
                return -1;
        }
        break;
    case '(':
        if (jsParseExpressionParen(s))
            return -1;
        break;
    case TOK_FUNCTION:
        if (jsParseFunctionDeclaration(s, JSParseFunctionEnum::JS_PARSE_FUNC_EXPR,
                                   JS_FUNC_NORMAL, JS_ATOM_NULL,
                                   s->token.pointer))
            return -1;
        break;
    case '@':
        if (!(s->currentFunction->jsMode & JS_MODE_TYPES))
            return jsParseError(s, "unexpected token in expression: '@'");
        if (jsParseDecorators(s))
            return -1;
        if (s->token.value != TOK_CLASS)
            return jsParseError(s, "a decorator must be followed by a class");
        /* fall through */
    case TOK_CLASS:
        if (jsParseClass(s, TRUE, JSParseExportEnum::JS_PARSE_EXPORT_NONE))
            return -1;
        break;
    case TOK_NULL:
        if (nextToken(s))
            return -1;
        emitOther(s);
        break;
    case TOK_THIS:
        if (nextToken(s))
            return -1;
        emitOperation(s, OP_scope_get_var);
        emitAtom(s, JS_ATOM_this);
        emitU16(s, 0);
        break;
    case TOK_FALSE:
        if (nextToken(s))
            return -1;
        emitOther(s);
        break;
    case TOK_TRUE:
        if (nextToken(s))
            return -1;
        emitOther(s);
        break;
    case TOK_IDENT:
        {
            JSAtom name;
            const uint8_t *sourcePointer;
            if (s->token.u.identifier.isReserved) {
                return jsParseErrorReservedIdentifier(s);
            }
            sourcePointer = s->token.pointer;
            if (tokenIsPseudoKeyword(s, JS_ATOM_async) &&
                peekToken(s, TRUE) != '\n') {
                if (nextToken(s))
                    return -1;
                if (s->token.value == TOK_FUNCTION) {
                    if (jsParseFunctionDeclaration(s, JSParseFunctionEnum::JS_PARSE_FUNC_EXPR,
                                               JS_FUNC_ASYNC, JS_ATOM_NULL,
                                               sourcePointer))
                        return -1;
                } else {
                    name = s->context->DupAtom(JS_ATOM_async);
                    goto doGetVariable;
                }
            } else {
                if (s->token.u.identifier.atom == JS_ATOM_arguments &&
                    !s->currentFunction->argumentsAllowed) {
                    jsParseError(s, "'arguments' identifier is not allowed in class field initializer");
                    return -1;
                }
                name = s->context->DupAtom(s->token.u.identifier.atom);
                if (nextToken(s)) {
                    s->context->FreeAtom(name);
                    return -1;
                }
            doGetVariable:
                emitSourcePosition(s, sourcePointer);
                emitOperation(s, OP_scope_get_var);
                emitAtomOwned(s, name);
                emitU16(s, s->currentFunction->scopeLevel);
            }
        }
        break;
    case '{':
    case '[':
        if (s->token.value == '{') {
            if (jsParseObjectLiteral(s))
                return -1;
        } else {
            if (jsParseArrayLiteral(s))
                return -1;
        }
        break;
    case TOK_NEW:
        if (nextToken(s))
            return -1;
        if (s->token.value == '.') {
            if (nextToken(s))
                return -1;
            if (!tokenIsPseudoKeyword(s, JS_ATOM_target))
                return jsParseError(s, "expecting target");
            if (!s->currentFunction->newTargetAllowed)
                return jsParseError(s, "new.target only allowed within functions");
            if (nextToken(s))
                return -1;
            emitOperation(s, OP_scope_get_var);
            emitAtom(s, JS_ATOM_new_target);
            emitU16(s, 0);
        } else {
            if (jsParsePostfixExpression(s, 0))
                return -1;
            acceptLparen = TRUE;
            if (s->token.value == '<' && (s->currentFunction->jsMode & JS_MODE_TYPES) && !s->gotLf) {
                /* explicit type arguments of new: erased */
                int r = jsIsTypeCall(s);
                if (r < 0)
                    return -1;
                if (r && jsSkipTypeArguments(s, 0))
                    return -1;
            }
            if (s->token.value != '(') {
                /* new operator on an object */
                emitSourcePosition(s, s->token.pointer);
                emitOther(s);
                emitU16(s, 0);
            } else {
                callType = FuncCallType::FUNC_CALL_NEW;
            }
        }
        break;
    case TOK_SUPER:
        if (nextToken(s))
            return -1;
        if (s->token.value == '(') {
            if (!s->currentFunction->superCallAllowed)
                return jsParseError(s, "super() is only valid in a derived class constructor");
            callType = FuncCallType::FUNC_CALL_SUPER_CTOR;
        } else if (s->token.value == '.' || s->token.value == '[') {
            if (!s->currentFunction->superAllowed)
                return jsParseError(s, "'super' is only valid in a method");
            emitOperation(s, OP_scope_get_var);
            emitAtom(s, JS_ATOM_this);
            emitU16(s, 0);
            emitOperation(s, OP_scope_get_var);
            emitAtom(s, JS_ATOM_home_object);
            emitU16(s, 0);
            emitOperation(s, OP_get_super);
        } else {
            return jsParseError(s, "invalid use of 'super'");
        }
        break;
    case TOK_IMPORT:
        if (nextToken(s))
            return -1;
        if (s->token.value == '.') {
            if (nextToken(s))
                return -1;
            if (!tokenIsPseudoKeyword(s, JS_ATOM_meta))
                return jsParseError(s, "meta expected");
            if (!s->isModule)
                return jsParseError(s, "import.meta only valid in module code");
            if (nextToken(s))
                return -1;
            emitU8(s, (uint8_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_IMPORT_META);
        } else {
            if (jsParseExpect(s, '('))
                return -1;
            if (!acceptLparen)
                return jsParseError(s, "invalid use of 'import()'");
            if (jsParseAssignExpression(s))
                return -1;
            if (s->token.value == ',') {
                if (nextToken(s))
                    return -1;
                if (s->token.value != ')') {
                    if (jsParseAssignExpression(s))
                        return -1;
                    /* accept a trailing comma */
                    if (s->token.value == ',') {
                        if (nextToken(s))
                            return -1;
                    }
                } else {
                    emitOther(s);
                }
            } else {
                emitOther(s);
            }
            if (jsParseExpect(s, ')'))
                return -1;
            emitOther(s);
        }
        break;
    default:
        return jsParseError(s, "unexpected token in expression: '%.*s'",
                              (int)(s->buf_ptr - s->token.pointer), s->token.pointer);
    }

    optionalChainingLabel = -1;
    for(;;) {
        JSFunctionDef *functionDefinition = s->currentFunction;
        BOOL hasOptionalChain = FALSE;

        if (s->token.value == '!' && !s->gotLf && (functionDefinition->jsMode & JS_MODE_TYPES)) {
            /* non-null assertion inside a chain: erased */
            if (nextToken(s))
                return -1;
            continue;
        }
        if (s->token.value == '<' && acceptLparen &&
            (functionDefinition->jsMode & JS_MODE_TYPES) && !s->gotLf) {
            /* explicit type arguments of a call: erased */
            int r = jsIsTypeCall(s);
            if (r < 0)
                return -1;
            if (r && jsSkipTypeArguments(s, 0))
                return -1;
        }
        if (s->token.value == TOK_QUESTION_MARK_DOT) {
            if ((parseFlags & PF_POSTFIX_CALL) == 0)
                return jsParseError(s, "new keyword cannot be used with an optional chain");
            operationTokenPointer = s->token.pointer;
            /* optional chaining */
            if (nextToken(s))
                return -1;
            hasOptionalChain = TRUE;
            if (s->token.value == '(' && acceptLparen) {
                goto parseFunctionCall;
            } else if (s->token.value == '[') {
                goto parseArrayAccess;
            } else {
                goto parseProperty;
            }
        } else if (s->token.value == TOK_TEMPLATE &&
                   callType == FuncCallType::FUNC_CALL_NORMAL) {
            if (optionalChainingLabel >= 0) {
                return jsParseError(s, "template literal cannot appear in an optional chain");
            }
            callType = FuncCallType::FUNC_CALL_TEMPLATE;
            operationTokenPointer = s->token.pointer; /* XXX: check if right position */
            goto parseFunctionCall2;
        } else if (s->token.value == '(' && acceptLparen) {
            int opcode, arg_count, dropCount;

            /* function call */
        parseFunctionCall:
            operationTokenPointer = s->token.pointer;
            if (nextToken(s))
                return -1;

            if (callType == FuncCallType::FUNC_CALL_NORMAL) {
            parseFunctionCall2:
                switch(opcode = getPreviousOpcode(functionDefinition)) {
                case OP_get_field:
                    /* keep the object on the stack */
                    functionDefinition->lastOperation = OP_get_field2;
                    dropCount = 2;
                    break;
                case OP_get_field_opt_chain:
                    {
                        int optChainLabel, nextLabel;
                        optChainLabel = functionDefinition->lastLabel;
                        /* keep the object on the stack */
                        functionDefinition->lastOperation = OP_get_field2;
                        nextLabel = emitGoto(s, OP_goto, -1);
                        emit_label(s, optChainLabel);
                        /* need an additional undefined value for the
                           case where the optional field does not
                           exists */
                        emitOther(s);
                        emit_label(s, nextLabel);
                        dropCount = 2;
                        opcode = OP_get_field;
                    }
                    break;
                case OP_scope_get_private_field:
                    /* keep the object on the stack */
                    functionDefinition->lastOperation = OP_scope_get_private_field2;
                    dropCount = 2;
                    break;
                case OP_get_array_el:
                    /* keep the object on the stack */
                    functionDefinition->lastOperation = OP_get_array_el2;
                    dropCount = 2;
                    break;
                case OP_get_array_el_opt_chain:
                    {
                        int optChainLabel, nextLabel;
                        optChainLabel = functionDefinition->lastLabel;
                        /* keep the object on the stack */
                        functionDefinition->lastOperation = OP_get_array_el2;
                        nextLabel = emitGoto(s, OP_goto, -1);
                        emit_label(s, optChainLabel);
                        /* need an additional undefined value for the
                           case where the optional field does not
                           exists */
                        emitOther(s);
                        emit_label(s, nextLabel);
                        dropCount = 2;
                        opcode = OP_get_array_el;
                    }
                    break;
                case OP_scope_get_var:
                    {
                        JSAtom name;
                        int scope;
                        name = functionDefinition->lastAtom;
                        scope = functionDefinition->lastScope;
                        dropCount = 1;
                        if (name == JS_ATOM_eval && callType == FuncCallType::FUNC_CALL_NORMAL && !hasOptionalChain) {
                            /* direct 'eval' */
                            if (functionDefinition->jsMode & JS_MODE_TYPES)
                                return jsParseError(s, "direct eval is not allowed in \"use types\" code");
                            opcode = OP_eval;
                        } else {
                            /* verify if function name resolves to a simple
                               get_loc/get_arg: a function call inside a `with`
                               statement can resolve to a method call of the
                               `with` context object
                             */
                            /* XXX: always generate the OP_scope_get_ref
                               and remove it in variable resolution
                               pass ? */
                            if (hasWithScope(functionDefinition, scope)) {
                                opcode = OP_scope_get_ref;
                                functionDefinition->lastOperation = opcode;
                                dropCount = 2;
                            }
                        }
                    }
                    break;
                case OP_get_super_value:
                    functionDefinition->lastOperation = OP_get_array_el;
                    /* on stack: this func_obj */
                    opcode = OP_get_array_el;
                    dropCount = 2;
                    break;
                default:
                    opcode = OP_invalid;
                    dropCount = 1;
                    break;
                }
                if (hasOptionalChain) {
                    optionalChainTest(s, &optionalChainingLabel,
                                        dropCount);
                }
            } else {
                opcode = OP_invalid;
            }

            if (callType == FuncCallType::FUNC_CALL_TEMPLATE) {
                if (jsParseTemplate(s, 1, &arg_count))
                    return -1;
                goto emitFunctionCall;
            } else if (callType == FuncCallType::FUNC_CALL_SUPER_CTOR) {
                emitOperation(s, OP_scope_get_var);
                emitAtom(s, JS_ATOM_this_active_func);
                emitU16(s, 0);

                emitOperation(s, OP_get_super);

                emitOperation(s, OP_scope_get_var);
                emitAtom(s, JS_ATOM_new_target);
                emitU16(s, 0);
            } else if (callType == FuncCallType::FUNC_CALL_NEW) {
                emitOther(s); /* new.target = function */
            }

            /* parse arguments */
            arg_count = 0;
            while (s->token.value != ')') {
                if (arg_count >= 65535) {
                    return jsParseError(s, "Too many call arguments");
                }
                if (s->token.value == TOK_ELLIPSIS)
                    break;
                if (jsParseAssignExpression(s))
                    return -1;
                arg_count++;
                if (s->token.value == ')')
                    break;
                /* accept a trailing comma before the ')' */
                if (jsParseExpect(s, ','))
                    return -1;
            }
            if (s->token.value == TOK_ELLIPSIS) {
                emitU16(s, arg_count);
                emitU32(s, arg_count);

                /* on stack: array idx */
                while (s->token.value != ')') {
                    if (s->token.value == TOK_ELLIPSIS) {
                        if (nextToken(s))
                            return -1;
                        if (jsParseAssignExpression(s))
                            return -1;
#if 1
                        /* XXX: could pass is_last indicator? */
                        emitOther(s);
#else
                        int labelNext, labelDone;
                        labelNext = newLabel(s);
                        labelDone = newLabel(s);
                        /* push enumerate object below array/idx pair */
                        emitOther(s);
                        emitOther(s);
                        emitOther(s);
                        emit_label(s, labelNext);
                        /* on stack: enum_rec array idx */
                        emitU8(s, 2);
                        emitGoto(s, OP_if_true, labelDone);
                        /* append element */
                        /* enum_rec array idx val -> enum_rec array new_idx */
                        emitOther(s);
                        emitOther(s);
                        emitGoto(s, OP_goto, labelNext);
                        emit_label(s, labelDone);
                        /* close enumeration, drop enum_rec and idx */
                        emitOther(s); /* drop undef */
                        emitOther(s); /* drop enum_rec */
                        emitOther(s);
                        emitOther(s);
#endif
                    } else {
                        if (jsParseAssignExpression(s))
                            return -1;
                        /* array idx val */
                        emitOther(s);
                        emitOther(s);
                    }
                    if (s->token.value == ')')
                        break;
                    /* accept a trailing comma before the ')' */
                    if (jsParseExpect(s, ','))
                        return -1;
                }
                if (nextToken(s))
                    return -1;
                /* drop the index */
                emitOther(s);

                emitSourcePosition(s, operationTokenPointer);
                /* apply function call */
                switch(opcode) {
                case OP_get_field:
                case OP_scope_get_private_field:
                case OP_get_array_el:
                case OP_scope_get_ref:
                    /* obj func array -> func obj array */
                    emitOther(s);
                    emitU16(s, callType == FuncCallType::FUNC_CALL_NEW);
                    break;
                case OP_eval:
                    emitU16(s, functionDefinition->scopeLevel);
                    functionDefinition->hasEvalCall = TRUE;
                    break;
                default:
                    if (callType == FuncCallType::FUNC_CALL_SUPER_CTOR) {
                        emitU16(s, 1);
                        /* set the 'this' value */
                        emitOther(s);
                        emitU16(s, 0);

                        emitClassFieldInitialize(s);
                        emitParamProperties(s);
                    } else if (callType == FuncCallType::FUNC_CALL_NEW) {
                        /* obj func array -> func obj array */
                        emitOther(s);
                        emitU16(s, 1);
                    } else {
                        /* func array -> func undef array */
                        emitOther(s);
                        emitOther(s);
                        emitU16(s, 0);
                    }
                    break;
                }
            } else {
                if (nextToken(s))
                    return -1;
            emitFunctionCall:
                emitSourcePosition(s, operationTokenPointer);
                switch(opcode) {
                case OP_get_field:
                case OP_scope_get_private_field:
                case OP_get_array_el:
                case OP_scope_get_ref:
                    emitOperation(s, OP_call_method);
                    emitU16(s, arg_count);
                    break;
                case OP_eval:
                    emitOperation(s, OP_eval);
                    emitU16(s, arg_count);
                    emitU16(s, functionDefinition->scopeLevel);
                    functionDefinition->hasEvalCall = TRUE;
                    break;
                default:
                    if (callType == FuncCallType::FUNC_CALL_SUPER_CTOR) {
                        emitU16(s, arg_count);

                        /* set the 'this' value */
                        emitOther(s);
                        emitU16(s, 0);

                        emitClassFieldInitialize(s);
                        emitParamProperties(s);
                    } else if (callType == FuncCallType::FUNC_CALL_NEW) {
                        emitU16(s, arg_count);
                    } else {
                        emitOperation(s, OP_call);
                        emitU16(s, arg_count);
                    }
                    break;
                }
                if (callType == FuncCallType::FUNC_CALL_TEMPLATE) {
                    /* annex B: syntax error if used as lvalue */
                    s->currentFunction->lastOperation = -1;
                }
            }
            callType = FuncCallType::FUNC_CALL_NORMAL;
        } else if (s->token.value == '.') {
            operationTokenPointer = s->token.pointer;
            if (nextToken(s))
                return -1;
        parseProperty:
            emitSourcePosition(s, operationTokenPointer);
            if (s->token.value == TOK_PRIVATE_NAME) {
                /* private class field */
                if (getPreviousOpcode(functionDefinition) == OP_get_super) {
                    return jsParseError(s, "private class field forbidden after super");
                }
                if (hasOptionalChain) {
                    optionalChainTest(s, &optionalChainingLabel, 1);
                }
                emitOperation(s, OP_scope_get_private_field);
                emitAtom(s, s->token.u.identifier.atom);
                emitU16(s, s->currentFunction->scopeLevel);
            } else {
                if (!tokenIsIdentifier(s->token.value)) {
                    return jsParseError(s, "expecting field name");
                }
                if (getPreviousOpcode(functionDefinition) == OP_get_super) {
                    JSValue value;
                    int returnValue;
                    value = s->context->AtomToValue(s->token.u.identifier.atom);
                    returnValue = emitPushConst(s, value, 1);
                    s->context->FreeValue(value);
                    if (returnValue)
                        return -1;
                    emitOperation(s, OP_get_super_value);
                } else {
                    if (hasOptionalChain) {
                        optionalChainTest(s, &optionalChainingLabel, 1);
                    }
                    emitOperation(s, OP_get_field);
                    emitAtom(s, s->token.u.identifier.atom);
                }
            }
            if (nextToken(s))
                return -1;
        } else if (s->token.value == '[' && !noIndex) {
            int previousOperation;
            operationTokenPointer = s->token.pointer;
        parseArrayAccess:
            previousOperation = getPreviousOpcode(functionDefinition);
            if (hasOptionalChain) {
                optionalChainTest(s, &optionalChainingLabel, 1);
            }
            if (nextToken(s))
                return -1;
            if (jsParseExpression(s))
                return -1;
            if (jsParseExpect(s, ']'))
                return -1;
            emitSourcePosition(s, operationTokenPointer);
            if (previousOperation == OP_get_super) {
                emitOperation(s, OP_get_super_value);
            } else {
                emitOperation(s, OP_get_array_el);
            }
        } else {
            break;
        }
    }
    if (optionalChainingLabel >= 0) {
        JSFunctionDef *functionDefinition = s->currentFunction;
        int opcode;
        emitLabelRaw(s, optionalChainingLabel);
        /* modify the last opcode so that it is an indicator of an
           optional chain */
        opcode = getPreviousOpcode(functionDefinition);
        if (opcode == OP_get_field || opcode == OP_get_array_el) {
            if (opcode == OP_get_field)
                opcode = OP_get_field_opt_chain;
            else
                opcode = OP_get_array_el_opt_chain;
            functionDefinition->lastOperation = opcode;
        } else {
            functionDefinition->lastOperation = -1;
        }
    }
    return 0;
}

static __exception int jsParseDelete(JSParseState *s)
{
    JSFunctionDef *functionDefinition = s->currentFunction;
    JSAtom name;
    int opcode;

    if (nextToken(s))
        return -1;
    if (jsParseUnary(s, PF_POW_FORBIDDEN))
        return -1;
    switch(opcode = getPreviousOpcode(functionDefinition)) {
    case OP_get_field:
    case OP_get_field_opt_chain:
        {
            JSValue value;
            int returnValue, optChainLabel, nextLabel;
            if (opcode == OP_get_field_opt_chain) {
                optChainLabel = functionDefinition->lastLabel;
            } else {
                optChainLabel = -1;
            }
            name = functionDefinition->lastAtom;
            value = s->context->AtomToValue(name);
            returnValue = emitPushConst(s, value, 1);
            s->context->FreeValue(value);
            if (returnValue)
                return returnValue;
            emitOther(s);
            if (optChainLabel >= 0) {
                nextLabel = emitGoto(s, OP_goto, -1);
                emit_label(s, optChainLabel);
                /* if the optional chain is not taken, return 'true' */
                emitOther(s);
                emitOther(s);
                emit_label(s, nextLabel);
            }
            functionDefinition->lastOperation = -1;
        }
        break;
    case OP_get_array_el:
        functionDefinition->lastOperation = -1;
        emitOther(s);
        break;
    case OP_get_array_el_opt_chain:
        {
            int optChainLabel, nextLabel;
            optChainLabel = functionDefinition->lastLabel;
            emitOther(s);
            nextLabel = emitGoto(s, OP_goto, -1);
            emit_label(s, optChainLabel);
            /* if the optional chain is not taken, return 'true' */
            emitOther(s);
            emitOther(s);
            emit_label(s, nextLabel);
            functionDefinition->lastOperation = -1;
        }
        break;
    case OP_scope_get_var:
        /* 'delete this': this is not a reference */
        name = functionDefinition->lastAtom;
        if (name == JS_ATOM_this || name == JS_ATOM_new_target)
            goto returnValueTrue;
        if (functionDefinition->jsMode & JS_MODE_STRICT) {
            return jsParseError(s, "cannot delete a direct reference in strict mode");
        } else {
            functionDefinition->lastOperation = OP_scope_delete_var;
        }
        break;
    case OP_scope_get_private_field:
        return jsParseError(s, "cannot delete a private class field");
    case OP_get_super_value:
        functionDefinition->lastOperation = -1;
        emitOperation(s, OP_throw_error);
        emitAtom(s, JS_ATOM_NULL);
        emitU8(s, JS_THROW_ERROR_DELETE_SUPER);
        break;
    default:
    returnValueTrue:
        emitOther(s);
        emitOther(s);
        break;
    }
    return 0;
}

/* allowed parse_flags: PF_POW_ALLOWED, PF_POW_FORBIDDEN */
static __exception int jsParseUnary(JSParseState *s, int parseFlags)
{
    int op;
    const uint8_t *operationTokenPointer;

    switch(s->token.value) {
    case '<':
        if (s->currentFunction->jsMode & JS_MODE_TYPES) {
            /* <T>expr: the same as 'expr as T' */
            JSStaticType type;
            operationTokenPointer = s->token.pointer;
            if (jsParseType(s, &type))
                return -1;
            if (s->token.value != '>')
                return jsParseError(s, "'>' expected after the type assertion");
            if (nextToken(s))
                return -1;
            if (jsParseUnary(s, PF_POW_FORBIDDEN))
                return -1;
            jsEmitCast(s, type, TRUE, operationTokenPointer);
            return 0;
        }
        goto definitionUnary;
    case '+':
    case '-':
    case '!':
    case '~':
    case TOK_VOID:
        operationTokenPointer = s->token.pointer;
        op = s->token.value;
        if (nextToken(s))
            return -1;
        if (jsParseUnary(s, PF_POW_FORBIDDEN))
            return -1;
        switch(op) {
        case '-':
            emitSourcePosition(s, operationTokenPointer);
            emitOther(s);
            break;
        case '+':
            emitSourcePosition(s, operationTokenPointer);
            emitOther(s);
            break;
        case '!':
            emitOther(s);
            break;
        case '~':
            emitSourcePosition(s, operationTokenPointer);
            emitOther(s);
            break;
        case TOK_VOID:
            emitOther(s);
            emitOther(s);
            break;
        default:
            s->context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_parse_unary: unhandled op");
            return -1;
        }
        parseFlags = 0;
        break;
    case TOK_DEC:
    case TOK_INC:
        {
            int opcode, op, scope, label;
            JSAtom name;
            op = s->token.value;
            operationTokenPointer = s->token.pointer;
            if (nextToken(s))
                return -1;
            if (jsParseUnary(s, 0))
                return -1;
            if (get_lvalue(s, &opcode, &scope, &name, &label, NULL, TRUE, op))
                return -1;
            emitSourcePosition(s, operationTokenPointer);
            emitOperation(s, OP_dec + op - TOK_DEC);
            putLvalue(s, opcode, scope, name, label, PutLValueEnum::PUT_LVALUE_KEEP_TOP,
                       FALSE);
        }
        break;
    case TOK_TYPEOF:
        {
            JSFunctionDef *functionDefinition;
            if (nextToken(s))
                return -1;
            if (jsParseUnary(s, PF_POW_FORBIDDEN))
                return -1;
            /* reference access should not return an exception, so we
               patch the get_var */
            functionDefinition = s->currentFunction;
            if (getPreviousOpcode(functionDefinition) == OP_scope_get_var) {
                functionDefinition->lastOperation = OP_scope_get_var_undef;
            }
            emitOther(s);
            parseFlags = 0;
        }
        break;
    case TOK_DELETE:
        if (jsParseDelete(s))
            return -1;
        parseFlags = 0;
        break;
    case TOK_AWAIT:
        if (!(s->currentFunction->functionKind & JS_FUNC_ASYNC))
            return jsParseError(s, "unexpected 'await' keyword");
        if (!s->currentFunction->inFunctionBody)
            return jsParseError(s, "await in default expression");
        if (nextToken(s))
            return -1;
        if (jsParseUnary(s, PF_POW_FORBIDDEN))
            return -1;
        s->currentFunction->hasAwait = TRUE;
        emitOther(s);
        parseFlags = 0;
        break;
    default:
    definitionUnary:
        if (jsParsePostfixExpression(s, PF_POSTFIX_CALL))
            return -1;
        /* non-null assertion 'e!' ("use types" mode): erased */
        while (s->token.value == '!' && !s->gotLf &&
               (s->currentFunction->jsMode & JS_MODE_TYPES)) {
            if (nextToken(s))
                return -1;
        }
        if (!s->gotLf &&
            (s->token.value == TOK_DEC || s->token.value == TOK_INC)) {
            int opcode, op, scope, label;
            JSAtom name;
            op = s->token.value;
            operationTokenPointer = s->token.pointer;
            if (get_lvalue(s, &opcode, &scope, &name, &label, NULL, TRUE, op))
                return -1;
            emitSourcePosition(s, operationTokenPointer);
            emitOperation(s, OP_post_dec + op - TOK_DEC);
            putLvalue(s, opcode, scope, name, label, PutLValueEnum::PUT_LVALUE_KEEP_SECOND,
                       FALSE);
            if (nextToken(s))
                return -1;
        }
        break;
    }
    if (parseFlags & (PF_POW_ALLOWED | PF_POW_FORBIDDEN)) {
        if (s->token.value == TOK_POW) {
            /* Strict ES7 exponentiation syntax rules: To solve
               conficting semantics between different implementations
               regarding the precedence of prefix operators and the
               postifx exponential, ES7 specifies that -2**2 is a
               syntax error. */
            if (parseFlags & PF_POW_FORBIDDEN) {
                s->context->ThrowSyntaxError("unparenthesized unary expression can't appear on the left-hand side of '**'");
                return -1;
            }
            operationTokenPointer = s->token.pointer;
            if (nextToken(s))
                return -1;
            if (jsParseUnary(s, PF_POW_ALLOWED))
                return -1;
            emitSourcePosition(s, operationTokenPointer);
            emitOther(s);
        }
    }
    return 0;
}

/* allowed parse_flags: PF_IN_ACCEPTED */
static __exception int jsParseExpressionBinary(JSParseState *s, int level,
                                            int parseFlags)
{
    int op, opcode;
    const uint8_t *operationTokenPointer;
    
    if (level == 0) {
        return jsParseUnary(s, PF_POW_ALLOWED);
    } else if (s->token.value == TOK_PRIVATE_NAME &&
               (parseFlags & PF_IN_ACCEPTED) && level == 4 &&
               peekToken(s, FALSE) == TOK_IN) {
        JSAtom atom;

        atom = s->context->DupAtom(s->token.u.identifier.atom);
        if (nextToken(s))
            goto failPrivateIn;
        if (jsParseExpect(s, TOK_IN))
            goto failPrivateIn;
        if (jsParseExpressionBinary(s, level - 1, parseFlags)) {
        failPrivateIn:
            s->context->FreeAtom(atom);
            return -1;
        }
        emitU16(s, s->currentFunction->scopeLevel);
        s->context->FreeAtom(atom);
        return 0;
    } else {
        if (jsParseExpressionBinary(s, level - 1, parseFlags))
            return -1;
    }
    for(;;) {
        op = s->token.value;
        operationTokenPointer = s->token.pointer;
        if (level == 4 && op == TOK_IDENT && !s->gotLf &&
            (s->token.u.identifier.atom == JS_ATOM_as || s->token.u.identifier.atom == JS_ATOM_satisfies) &&
            (s->currentFunction->jsMode & JS_MODE_TYPES)) {
            /* type assertion ("use types" mode) */
            if (jsParseAsCast(s, s->token.u.identifier.atom == JS_ATOM_as))
                return -1;
            continue;
        }
        switch(level) {
        case 1:
            switch(op) {
            case '*':
                opcode = OP_mul;
                break;
            case '/':
                opcode = OP_div;
                break;
            case '%':
                opcode = OP_mod;
                break;
            default:
                return 0;
            }
            break;
        case 2:
            switch(op) {
            case '+':
                opcode = OP_add;
                break;
            case '-':
                opcode = OP_sub;
                break;
            default:
                return 0;
            }
            break;
        case 3:
            switch(op) {
            case TOK_SHL:
                opcode = OP_shl;
                break;
            case TOK_SAR:
                opcode = OP_sar;
                break;
            case TOK_SHR:
                opcode = OP_shr;
                break;
            default:
                return 0;
            }
            break;
        case 4:
            switch(op) {
            case '<':
                opcode = OP_lt;
                break;
            case '>':
                opcode = OP_gt;
                break;
            case TOK_LTE:
                opcode = OP_lte;
                break;
            case TOK_GTE:
                opcode = OP_gte;
                break;
            case TOK_INSTANCEOF:
                opcode = OP_instanceof;
                break;
            case TOK_IN:
                if (parseFlags & PF_IN_ACCEPTED) {
                    opcode = OP_in;
                } else {
                    return 0;
                }
                break;
            default:
                return 0;
            }
            break;
        case 5:
            switch(op) {
            case TOK_EQ:
                opcode = OP_eq;
                break;
            case TOK_NEQ:
                opcode = OP_neq;
                break;
            case TOK_STRICT_EQ:
                opcode = OP_strict_eq;
                break;
            case TOK_STRICT_NEQ:
                opcode = OP_strict_neq;
                break;
            default:
                return 0;
            }
            break;
        case 6:
            switch(op) {
            case '&':
                opcode = OP_and;
                break;
            default:
                return 0;
            }
            break;
        case 7:
            switch(op) {
            case '^':
                opcode = OP_xor;
                break;
            default:
                return 0;
            }
            break;
        case 8:
            switch(op) {
            case '|':
                opcode = OP_or;
                break;
            default:
                return 0;
            }
            break;
        default:
            s->context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_parse_expr_binary: unhandled level");
            return -1;
        }
        if (nextToken(s))
            return -1;
        if (jsParseExpressionBinary(s, level - 1, parseFlags))
            return -1;
        emitSourcePosition(s, operationTokenPointer);
        emitOperation(s, opcode);
    }
    return 0;
}

/* allowed parse_flags: PF_IN_ACCEPTED */
static __exception int jsParseLogicalAndOr(JSParseState *s, int op,
                                               int parseFlags)
{
    int label1;

    if (op == TOK_LAND) {
        if (jsParseExpressionBinary(s, 8, parseFlags))
            return -1;
    } else {
        if (jsParseLogicalAndOr(s, TOK_LAND, parseFlags))
            return -1;
    }
    if (s->token.value == op) {
        label1 = newLabel(s);

        for(;;) {
            if (nextToken(s))
                return -1;
            emitOther(s);
            emitGoto(s, op == TOK_LAND ? OP_if_false : OP_if_true, label1);
            emitOther(s);

            if (op == TOK_LAND) {
                if (jsParseExpressionBinary(s, 8, parseFlags))
                    return -1;
            } else {
                if (jsParseLogicalAndOr(s, TOK_LAND,
                                            parseFlags))
                    return -1;
            }
            if (s->token.value != op) {
                if (s->token.value == TOK_DOUBLE_QUESTION_MARK)
                    return jsParseError(s, "cannot mix ?? with && or ||");
                break;
            }
        }

        emit_label(s, label1);
    }
    return 0;
}

static __exception int jsParseCoalesceExpression(JSParseState *s, int parseFlags)
{
    int label1;

    if (jsParseLogicalAndOr(s, TOK_LOR, parseFlags))
        return -1;
    if (s->token.value == TOK_DOUBLE_QUESTION_MARK) {
        label1 = newLabel(s);
        for(;;) {
            if (nextToken(s))
                return -1;

            emitOther(s);
            emitOther(s);
            emitGoto(s, OP_if_false, label1);
            emitOther(s);

            if (jsParseExpressionBinary(s, 8, parseFlags))
                return -1;
            if (s->token.value != TOK_DOUBLE_QUESTION_MARK)
                break;
        }
        emit_label(s, label1);
    }
    return 0;
}

/* allowed parse_flags: PF_IN_ACCEPTED */
static __exception int jsParseConditionExpression(JSParseState *s, int parseFlags)
{
    int label1, label2;

    if (jsParseCoalesceExpression(s, parseFlags))
        return -1;
    if (s->token.value == '?') {
        if (nextToken(s))
            return -1;
        label1 = emitGoto(s, OP_if_false, -1);

        if (jsParseAssignExpression(s))
            return -1;
        if (jsParseExpect(s, ':'))
            return -1;

        label2 = emitGoto(s, OP_goto, -1);

        emit_label(s, label1);

        if (jsParseAssignExpr2(s, parseFlags & PF_IN_ACCEPTED))
            return -1;

        emit_label(s, label2);
    }
    return 0;
}

/* allowed parse_flags: PF_IN_ACCEPTED */
static __exception int jsParseAssignExpr2(JSParseState *s, int parseFlags)
{
    int opcode, op, scope, skipBits;
    JSAtom name0 = JS_ATOM_NULL;
    JSAtom name;

    if (s->token.value == TOK_YIELD) {
        BOOL isStar = FALSE, isAsync;

        if (!(s->currentFunction->functionKind & JS_FUNC_GENERATOR))
            return jsParseError(s, "unexpected 'yield' keyword");
        if (!s->currentFunction->inFunctionBody)
            return jsParseError(s, "yield in default expression");
        if (nextToken(s))
            return -1;
        /* XXX: is there a better method to detect 'yield' without
           parameters ? */
        if (s->token.value != ';' && s->token.value != ')' &&
            s->token.value != ']' && s->token.value != '}' &&
            s->token.value != ',' && s->token.value != ':' && !s->gotLf) {
            if (s->token.value == '*') {
                isStar = TRUE;
                if (nextToken(s))
                    return -1;
            }
            if (jsParseAssignExpr2(s, parseFlags))
                return -1;
        } else {
            emitOther(s);
        }
        isAsync = (s->currentFunction->functionKind == JS_FUNC_ASYNC_GENERATOR);

        if (isStar) {
            int labelLoop, labelReturn, labelNext;
            int labelReturn1, labelYield, labelThrow, labelThrow1;
            int labelThrow2;

            labelLoop = newLabel(s);
            labelYield = newLabel(s);

            emitOperation(s, isAsync ? OP_for_await_of_start : OP_for_of_start);

            /* remove the catch offset (XXX: could avoid pushing back
               undefined) */
            emitOther(s);
            emitOther(s);

            emitOther(s); /* initial value */

            emit_label(s, labelLoop);
            emitOther(s);
            if (isAsync)
                emitOperation(s, OP_await);
            emitOther(s);
            emitOperation(s, OP_get_field2);
            emitAtom(s, JS_ATOM_done);
            labelNext = emitGoto(s, OP_if_true, -1); /* end of loop */
            emit_label(s, labelYield);
            if (isAsync) {
                /* OP_async_yield_star takes the value as parameter */
                emitOperation(s, OP_get_field);
                emitAtom(s, JS_ATOM_value);
                emitOther(s);
            } else {
                /* OP_yield_star takes (value, done) as parameter */
                emitOther(s);
            }
            emitOther(s);
            labelReturn = emitGoto(s, OP_if_true, -1);
            emitOther(s);
            emitGoto(s, OP_goto, labelLoop);

            emit_label(s, labelReturn);
            emitU32(s, 2);
            emitOther(s);
            labelThrow = emitGoto(s, OP_if_true, -1);

            /* return handling */
            if (isAsync)
                emitOperation(s, OP_await);
            emitU8(s, 0);
            labelReturn1 = emitGoto(s, OP_if_true, -1);
            if (isAsync)
                emitOperation(s, OP_await);
            emitOther(s);
            emitOperation(s, OP_get_field2);
            emitAtom(s, JS_ATOM_done);
            emitGoto(s, OP_if_false, labelYield);

            emitOperation(s, OP_get_field);
            emitAtom(s, JS_ATOM_value);

            emit_label(s, labelReturn1);
            emitOther(s);
            emitOther(s);
            emitOther(s);
            emitReturn(s, TRUE);

            /* throw handling */
            emit_label(s, labelThrow);
            emitU8(s, 1);
            labelThrow1 = emitGoto(s, OP_if_true, -1);
            if (isAsync)
                emitOperation(s, OP_await);
            emitOther(s);
            emitOperation(s, OP_get_field2);
            emitAtom(s, JS_ATOM_done);
            emitGoto(s, OP_if_false, labelYield);
            emitGoto(s, OP_goto, labelNext);
            /* close the iterator and throw a type error exception */
            emit_label(s, labelThrow1);
            emitU8(s, 2);
            labelThrow2 = emitGoto(s, OP_if_true, -1);
            if (isAsync)
                emitOperation(s, OP_await);
            emit_label(s, labelThrow2);

            emitOperation(s, OP_throw_error);
            emitAtom(s, JS_ATOM_NULL);
            emitU8(s, JS_THROW_ERROR_ITERATOR_THROW);

            emit_label(s, labelNext);
            emitOperation(s, OP_get_field);
            emitAtom(s, JS_ATOM_value);
            emitOperation(s, OP_nip); /* keep the value associated with
                                   done = true */
            emitOther(s);
            emitOther(s);
        } else {
            int labelNext;

            if (isAsync)
                emitOperation(s, OP_await);
            emitOther(s);
            labelNext = emitGoto(s, OP_if_false, -1);
            emitReturn(s, TRUE);
            emit_label(s, labelNext);
        }
        return 0;
    } else if ((s->token.value == '(' ||
                (s->token.value == '<' && (s->currentFunction->jsMode & JS_MODE_TYPES))) &&
               jsIsArrowParams(s)) {
        return jsParseFunctionDeclaration(s, JSParseFunctionEnum::JS_PARSE_FUNC_ARROW,
                                      JS_FUNC_NORMAL, JS_ATOM_NULL,
                                      s->token.pointer);
    } else if (tokenIsPseudoKeyword(s, JS_ATOM_async)) {
        const uint8_t *sourcePointer;
        int token;
        JSParsePos position;

        /* fast test */
        token = peekToken(s, TRUE);
        if (token == TOK_FUNCTION || token == '\n')
            goto next;

        sourcePointer = s->token.pointer;
        jsParseGetPosition(s, &position);
        if (nextToken(s))
            return -1;
        if (((s->token.value == '(' ||
              (s->token.value == '<' && (s->currentFunction->jsMode & JS_MODE_TYPES))) &&
             jsIsArrowParams(s)) ||
            (s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved &&
             peekToken(s, TRUE) == TOK_ARROW)) {
            return jsParseFunctionDeclaration(s, JSParseFunctionEnum::JS_PARSE_FUNC_ARROW,
                                          JS_FUNC_ASYNC, JS_ATOM_NULL,
                                          sourcePointer);
        } else {
            /* undo the token parsing */
            if (jsParseSeekToken(s, &position))
                return -1;
        }
    } else if (s->token.value == TOK_IDENT &&
               peekToken(s, TRUE) == TOK_ARROW) {
        return jsParseFunctionDeclaration(s, JSParseFunctionEnum::JS_PARSE_FUNC_ARROW,
                                      JS_FUNC_NORMAL, JS_ATOM_NULL,
                                      s->token.pointer);
    } else if ((s->token.value == '{' || s->token.value == '[') &&
               jsParseSkipParensToken(s, &skipBits, FALSE) == '=') {
        if (jsParseDestructuringElement(s, 0, 0, FALSE, skipBits & SKIP_HAS_ELLIPSIS, TRUE, FALSE) < 0)
            return -1;
        return 0;
    }
 next:
    if (s->token.value == TOK_IDENT) {
        /* name0 is used to check for OP_set_name pattern, not duplicated */
        name0 = s->token.u.identifier.atom;
    }
    if (jsParseConditionExpression(s, parseFlags))
        return -1;

    op = s->token.value;
    if (op == '=' || (op >= TOK_MUL_ASSIGN && op <= TOK_POW_ASSIGN)) {
        int label;
        const uint8_t *operationTokenPointer;
        operationTokenPointer = s->token.pointer;
        if (nextToken(s))
            return -1;
        if (get_lvalue(s, &opcode, &scope, &name, &label, NULL, (op != '='), op) < 0)
            return -1;

        if (jsParseAssignExpr2(s, parseFlags)) {
            s->context->FreeAtom(name);
            return -1;
        }

        if (op == '=') {
            if ((opcode == OP_get_ref_value || opcode == OP_scope_get_var) && name == name0) {
                setObjectName(s, name);
            }
        } else {
            static const uint8_t assignOpcodes[] = {
                OP_mul, OP_div, OP_mod, OP_add, OP_sub,
                OP_shl, OP_sar, OP_shr, OP_and, OP_xor, OP_or,
                OP_pow,
            };
            op = assignOpcodes[op - TOK_MUL_ASSIGN];
            emitSourcePosition(s, operationTokenPointer);
            emitOperation(s, op);
        }
        putLvalue(s, opcode, scope, name, label, PutLValueEnum::PUT_LVALUE_KEEP_TOP, FALSE);
    } else if (op >= TOK_LAND_ASSIGN && op <= TOK_DOUBLE_QUESTION_MARK_ASSIGN) {
        int label, label1, depthLvalue, label2;

        if (nextToken(s))
            return -1;
        if (get_lvalue(s, &opcode, &scope, &name, &label,
                       &depthLvalue, TRUE, op) < 0)
            return -1;

        emitOther(s);
        if (op == TOK_DOUBLE_QUESTION_MARK_ASSIGN)
            emitOperation(s, OP_is_undefined_or_null);
        label1 = emitGoto(s, op == TOK_LOR_ASSIGN ? OP_if_true : OP_if_false,
                           -1);
        emitOther(s);

        if (jsParseAssignExpr2(s, parseFlags)) {
            s->context->FreeAtom(name);
            return -1;
        }

        if ((opcode == OP_get_ref_value || opcode == OP_scope_get_var) && name == name0) {
            setObjectName(s, name);
        }

        switch(depthLvalue) {
        case 0:
            emitOther(s);
            break;
        case 1:
            emitOther(s);
            break;
        case 2:
            emitOther(s);
            break;
        case 3:
            emitOther(s);
            break;
        default:
            s->context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "js_parse_assign_expr2: unhandled depth_lvalue");
            return -1;
        }

        /* XXX: we disable the OP_put_ref_value optimization by not
           using put_lvalue() otherwise depth_lvalue is not correct */
        putLvalue(s, opcode, scope, name, label, PutLValueEnum::PUT_LVALUE_NOKEEP_DEPTH,
                   FALSE);
        label2 = emitGoto(s, OP_goto, -1);

        emit_label(s, label1);

        /* remove the lvalue stack entries */
        while (depthLvalue != 0) {
            emitOther(s);
            depthLvalue--;
        }

        emit_label(s, label2);
    }
    return 0;
}

static __exception int jsParseAssignExpression(JSParseState *s)
{
    return jsParseAssignExpr2(s, PF_IN_ACCEPTED);
}

/* allowed parse_flags: PF_IN_ACCEPTED */
static __exception int jsParseExpr2(JSParseState *s, int parseFlags)
{
    BOOL comma = FALSE;
    for(;;) {
        if (jsParseAssignExpr2(s, parseFlags))
            return -1;
        if (comma) {
            /* prevent get_lvalue from using the last expression
               as an lvalue. This also prevents the conversion of
               of get_var to get_ref for method lookup in function
               call inside `with` statement.
             */
            s->currentFunction->lastOperation = -1;
        }
        if (s->token.value != ',')
            break;
        comma = TRUE;
        if (nextToken(s))
            return -1;
        emitOther(s);
    }
    return 0;
}

static __exception int jsParseExpression(JSParseState *s)
{
    return jsParseExpr2(s, PF_IN_ACCEPTED);
}
