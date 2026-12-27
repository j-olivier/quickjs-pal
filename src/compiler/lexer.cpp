/*
 * QuickJS Javascript Engine
 *
 * lexer
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* JS parser */

enum {
    TOK_NUMBER = -128,
    TOK_STRING,
    TOK_TEMPLATE,
    TOK_IDENT,
    TOK_REGEXP,
    /* warning: order matters (see js_parse_assign_expr) */
    TOK_MUL_ASSIGN,
    TOK_DIV_ASSIGN,
    TOK_MOD_ASSIGN,
    TOK_PLUS_ASSIGN,
    TOK_MINUS_ASSIGN,
    TOK_SHL_ASSIGN,
    TOK_SAR_ASSIGN,
    TOK_SHR_ASSIGN,
    TOK_AND_ASSIGN,
    TOK_XOR_ASSIGN,
    TOK_OR_ASSIGN,
    TOK_POW_ASSIGN,
    TOK_LAND_ASSIGN,
    TOK_LOR_ASSIGN,
    TOK_DOUBLE_QUESTION_MARK_ASSIGN,
    TOK_DEC,
    TOK_INC,
    TOK_SHL,
    TOK_SAR,
    TOK_SHR,
    TOK_LT,
    TOK_LTE,
    TOK_GT,
    TOK_GTE,
    TOK_EQ,
    TOK_STRICT_EQ,
    TOK_NEQ,
    TOK_STRICT_NEQ,
    TOK_LAND,
    TOK_LOR,
    TOK_POW,
    TOK_ARROW,
    TOK_ELLIPSIS,
    TOK_DOUBLE_QUESTION_MARK,
    TOK_QUESTION_MARK_DOT,
    TOK_ERROR,
    TOK_PRIVATE_NAME,
    TOK_EOF,
    /* keywords: WARNING: same order as atoms */
    TOK_NULL, /* must be first */
    TOK_FALSE,
    TOK_TRUE,
    TOK_IF,
    TOK_ELSE,
    TOK_RETURN,
    TOK_VAR,
    TOK_THIS,
    TOK_DELETE,
    TOK_VOID,
    TOK_TYPEOF,
    TOK_NEW,
    TOK_IN,
    TOK_INSTANCEOF,
    TOK_DO,
    TOK_WHILE,
    TOK_FOR,
    TOK_BREAK,
    TOK_CONTINUE,
    TOK_SWITCH,
    TOK_CASE,
    TOK_DEFAULT,
    TOK_THROW,
    TOK_TRY,
    TOK_CATCH,
    TOK_FINALLY,
    TOK_FUNCTION,
    TOK_DEBUGGER,
    TOK_WITH,
    /* FutureReservedWord */
    TOK_CLASS,
    TOK_CONST,
    TOK_ENUM,
    TOK_EXPORT,
    TOK_EXTENDS,
    TOK_IMPORT,
    TOK_SUPER,
    /* FutureReservedWords when parsing strict mode code */
    TOK_IMPLEMENTS,
    TOK_INTERFACE,
    TOK_LET,
    TOK_PACKAGE,
    TOK_PRIVATE,
    TOK_PROTECTED,
    TOK_PUBLIC,
    TOK_STATIC,
    TOK_YIELD,
    TOK_AWAIT, /* must be last */
    TOK_OF,     /* only used for js_parse_skip_parens_token() */
    TOK_USING,  /* does not correspond to a keyword, just to ease parsing */
};

#define TOK_FIRST_KEYWORD   TOK_NULL
#define TOK_LAST_KEYWORD    TOK_AWAIT

/* unicode code points */
#define CP_NBSP 0x00a0
#define CP_BOM  0xfeff

#define CP_LS   0x2028
#define CP_PS   0x2029

typedef struct BlockEnv {
    struct BlockEnv *prev;
    JSAtom labelName; /* JS_ATOM_NULL if none */
    int labelBreak; /* -1 if none */
    int labelCont; /* -1 if none */
    int dropCount; /* number of stack elements to drop */
    int labelFinally; /* -1 if none */
    int scopeLevel;
    int usingLabelCatch;
    int usingLabelEnd;
    uint8_t hasIterator : 1;
    uint8_t isAsyncIterator : 1;
    uint8_t isRegularStatement : 1; /* i.e. not a loop statement */
    uint8_t hasUsing : 1; /* the block contains a using declaration */
    uint8_t isAwaitUsing : 1; /* the block has await using declarations */
} BlockEnv;

typedef struct JSGlobalVar {
    int constantPoolIndex; /* if >= 0, index in the constant pool for hoisted
                      function definition */
    uint8_t forceInitialize : 1; /* force initialization to undefined */
    uint8_t isLexical : 1; /* global let/const definition */
    uint8_t is_const   : 1; /* const definition */
    int scopeLevel;    /* scope of definition */
    JSAtom var_name;  /* variable name */
} JSGlobalVar;

typedef struct RelocEntry {
    struct RelocEntry *next;
    uint32_t addr; /* address to patch */
    int size;   /* address size: 1, 2 or 4 bytes */
} RelocEntry;

typedef struct JumpSlot {
    int op;
    int size;
    int position;
    int label;
} JumpSlot;

typedef struct LabelSlot {
    int ref_count;
    int position;    /* phase 1 address, -1 means not resolved yet */
    int pos2;   /* phase 2 address, -1 means not resolved yet */
    int addr;   /* phase 3 address, -1 means not resolved yet */
    RelocEntry *firstReloc;
} LabelSlot;

typedef struct LineNumberSlot {
    uint32_t programCounter;
    uint32_t sourcePosition;
} LineNumberSlot;

typedef struct {
    /* last source position */
    const uint8_t *pointer;
    int line_num;
    int colNumber;
    const uint8_t *buf_start;
} GetLineColCache;

enum class JSParseFunctionEnum {
    JS_PARSE_FUNC_STATEMENT,
    JS_PARSE_FUNC_VAR,
    JS_PARSE_FUNC_EXPR,
    JS_PARSE_FUNC_ARROW,
    JS_PARSE_FUNC_GETTER,
    JS_PARSE_FUNC_SETTER,
    JS_PARSE_FUNC_METHOD,
    JS_PARSE_FUNC_CLASS_STATIC_INIT,
    JS_PARSE_FUNC_CLASS_CONSTRUCTOR,
    JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR,
};

enum class JSParseExportEnum {
    JS_PARSE_EXPORT_NONE,
    JS_PARSE_EXPORT_NAMED,
    JS_PARSE_EXPORT_DEFAULT,
};

typedef struct JSVarScope {
    int parent;  /* index into fd->scopes of the enclosing scope */
    int first;   /* index into fd->vars of the last variable in this scope */
} JSVarScope;

typedef struct JSVarDef {
    JSAtom var_name;
    /* index into fd->scopes of this variable lexical scope */
    int scopeLevel;
    /* - if scope_level = 0: scope in which the variable is defined
       - if scope_level != 0: index into fd->vars of the next
       variable in the same or enclosing lexical scope
    */
    int scopeNext;
    uint8_t is_const : 1;
    uint8_t isLexical : 1;
    uint8_t isCaptured : 1; /* XXX: could remove and use a var_ref_idx value */
    uint8_t isStaticPrivate : 1; /* only used during private class field parsing */
    uint8_t isEnumMember : 1; /* constant naming a member inside the initializers of an enum */
    uint8_t isNanosecondsExport : 1; /* exported variable of a namespace body: writes are mirrored */
    JSVarKindEnum variableKind : 4;
    /* if is_captured = TRUE, provides, the index of the corresponding
       JSVarRef on stack */
    JSStaticType var_type; /* JSStaticType::JS_TYPE_NONE if untyped */
    uint16_t variableReferenceIndex;
    /* function pool index for lexical variables with var_kind =
       JSVarKindEnum::JS_VAR_FUNCTION_DECL/JSVarKindEnum::JS_VAR_NEW_FUNCTION_DECL or scope level of
       the definition of the 'var' variables (they have scope_level =
       0) */
    int functionPoolIndex;
    uint64_t sig; /* packed signature of a typed function declaration (see types.cpp), 0 if none */
    uint8_t isParamProperty; /* constructor parameter property (TypeScript 'public x') */
} JSVarDef;

typedef struct JSFunctionDef {
    JSContext *context;
    struct JSFunctionDef *parent;
    int parentConstantPoolIndex; /* index in the constant pool of the parent
                             or -1 if none */
    int parentScopeLevel; /* scope level in parent at point of definition */
    const uint8_t *endPointer; /* first token after the function, in the parent (direct pass) */
    BOOL endGotLf;
    /* the class fields parsed in this function, in source order (direct pass) */
    struct JSFieldMark { const uint8_t *start, *end; BOOL endGotLf; JSAtom var_name;
        JSFunctionDef *finit; /* the function that defines the field */
        JSAtom name; /* the name of a public or private field, JS_ATOM_NULL if computed */
        const uint8_t *initializePointer; BOOL initializeGotLf; /* the initializer, init_ptr is NULL if none */
        BOOL is_private, isBlock, hasDec;
        BOOL isDecInitialize; JSAtom decContext; /* no field: runs the initializers a decorator added through its context (kept in dec_ctx) */
        JSAtom fdec[8]; int fdecCount; /* the hidden variables holding the field decorator results */
    } *fieldMarks;
    int fieldMarkCount, fieldMarkSize;
    struct JSEnumReg { int ord; JSAtom name, member; } *enumRegister; /* the identifier members of the enum blocks so far */
    int enumRegisterCount, enumRegisterSize, enumBlocks;
    struct listHead childList; /* list of JSFunctionDef.link */
    struct listHead link;

    BOOL isEval; /* TRUE if eval code */
    int evalType; /* only valid if is_eval = TRUE */
    BOOL is_global_var; /* TRUE if variables are not defined locally:
                           eval global, eval module or non strict eval */
    BOOL isFunctionExpression; /* TRUE if function expression */
    BOOL hasHomeObject; /* TRUE if the home object is available */
    BOOL hasPrototype; /* true if a prototype field is necessary */
    BOOL hasSimpleParameterList;
    BOOL is_namespace; /* body of a TypeScript namespace */
    int scopeCount0;
    bool annexbVariable; /* a sloppy block function also assigns the variable of the function scope */  /* class fields initializer: scope count before its first initializer was parsed */
    JSAtom nanosecondsName;    /* name of the namespace (non dotted bodies) */
    int nanosecondsPre;        /* registry entries known when the body started */
    BOOL nanosecondsDotted;    /* 'namespace A.B': the body of A is the declaration of B */
    BOOL nanosecondsSync; /* assigns an exported namespace variable */
    JSAtom *hid; int hidCount, hidSize; /* hidden decorator variables, in definition order (direct pass) */
    int *nanosecondsRanges; /* namespace body: (first, end) variable indexes of each exported statement */
    int nanosecondsRangeCount, nanosecondsRangeSize;
    BOOL hasParameterExpressions; /* if true, an argument scope is created */
    BOOL hasUseStrict; /* to reject directive in special cases */
    BOOL hasEvalCall; /* true if the function contains a call to eval() */
    BOOL hasArgumentsBinding; /* true if the 'arguments' binding is
                                   available in the function */
    BOOL hasThisBinding; /* true if the 'this' and new.target binding are
                              available in the function */
    BOOL newTargetAllowed; /* true if the 'new.target' does not
                                throw a syntax error */
    BOOL superCallAllowed; /* true if super() is allowed */
    BOOL superAllowed; /* true if super. or super[] is allowed */
    BOOL argumentsAllowed; /* true if the 'arguments' identifier is allowed */
    BOOL isDerivedClassConstructor;
    BOOL inFunctionBody;
    JSFunctionKindEnum functionKind : 8;
    JSParseFunctionEnum func_type : 8;
    JSStaticType returnValueType; /* of the return value */
    BOOL hasTypedArguments; /* true if an argument has a type annotation */
    BOOL hasParamProperties; /* true if a constructor parameter is a parameter property */
    uint8_t jsMode; /* bitmap of JS_MODE_x */
    JSAtom func_name; /* JS_ATOM_NULL if no name */

    JSVarDef *variables;
    int var_size; /* allocated size for vars[] */
    int variableCount;
    JSVarDef *arguments;
    int arg_size; /* allocated size for args[] */
    int arg_count; /* number of arguments */
    int definedArgumentCount;
    int variableReferenceCount; /* number of local/arg variable references */
    int variableObjectIndex; /* -1 if none */
    int argumentVariableObjectIndex; /* -1 if none (var object for the argument scope) */
    int argumentsVariableIndex; /* -1 if none */
    int argumentsArgumentIndex; /* argument variable definition in argument scope,
                              -1 if none */
    int functionVariableIndex; /* variable containing the current function (-1
                         if none, only used if is_func_expr is true) */
    int evalReturnValueIndex; /* variable containing the return value of the eval, -1 if none */
    int thisVariableIndex; /* variable containg the 'this' value, -1 if none */
    int newTargetVariableIndex; /* variable containg the 'new.target' value, -1 if none */
    int thisActiveFunctionVariableIndex; /* variable containg the 'this.active_func' value, -1 if none */
    int homeObjectVariableIndex;
    BOOL needHomeObject;

    int scopeLevel;    /* index into fd->scopes if the current lexical scope */
    int scopeFirst;    /* index into vd->vars of first lexically scoped variable */
    int scopeSize;     /* allocated size of fd->scopes array */
    int scopeCount;    /* number of entries used in the fd->scopes array */
    JSVarScope *scopes;
    JSVarScope definitionScopeArray[4];
    int bodyScope; /* scope of the body of the function or eval */

    int globalVariableCount;
    int globalVariableSize;
    JSGlobalVar *globalVariables;
    /* signatures of the typed global function declarations, kept after the
       global variables are instantiated so the calls can be checked */
    int gsigCount;
    JSAtom *gsigName;
    uint64_t *gsig;

    DynBuf byte_code;
    int lastOperation; /* last instruction emitted by the parser, -1 if none */
    JSAtom lastAtom; /* its operands, when the parser reads them back */
    int lastScope;
    int lastNu16, lastNatoms; /* operands seen since the last instruction */
    int lastLabel;
    JSAtom scratchAtoms[8]; /* atoms referenced by the last instructions */
    int scratchNatoms;
    const uint8_t *lastOpcodeSourcePointer;
    BOOL useShortOpcodes; /* true if short opcodes are used in byte_code */

    LabelSlot *labelSlots;
    int labelSize; /* allocated size for label_slots[] */
    int labelCount;
    BlockEnv *topBreak; /* break/continue label stack */

    /* constant pool (strings, functions, numbers) */
    JSValue *constantPool;
    int constantPoolCount;
    int constantPoolSize;

    /* list of variables in the closure */
    int closureVariableCount;
    int closureVariableSize;
    JSClosureVar *closureVariable;

    JumpSlot *jumpSlots;
    int jumpSize;
    int jumpCount;

    LineNumberSlot *lineNumberSlots;
    int lineNumberSize;
    int lineNumberCount;
    int lineNumberLast;
    int lineNumberLastProgramCounter;

    /* pc2line table */
    BOOL stripDebug : 1; /* strip all debug info (implies strip_source = TRUE) */
    BOOL stripSource : 1; /* strip only source code */
    JSAtom filename;
    uint32_t sourcePosition; /* pointer in the eval() source */
    GetLineColCache *getLineColCache; /* XXX: could remove to save memory */
    DynBuf pc2line;

    char *source;  /* raw source, utf-8 encoded */
    int sourceLength;

    struct JSCodegen *codegen; /* register IR emitted directly (compiler/codegen.cpp) */

    JSModuleDef *module; /* != NULL when parsing a module */
    BOOL hasAwait; /* TRUE if await is used (used in module eval) */
} JSFunctionDef;

typedef struct JSToken {
    int value;
    const uint8_t *pointer; /* position in the source */
    union {
        struct {
            JSValue str;
            int sep;
        } str;
        struct {
            JSValue value;
        } number;
        struct {
            JSAtom atom;
            BOOL hasEscape;
            BOOL isReserved;
        } identifier;
        struct {
            JSValue body;
            JSValue flags;
        } regexp;
    } u;
} JSToken;

typedef struct JSParseState {
    JSContext *context;
    const char *filename;
    JSToken token;
    BOOL gotLf; /* true if got line feed before the current token */
    const uint8_t *lastPointer;
    const uint8_t *buf_start;
    const uint8_t *buf_ptr;
    const uint8_t *buf_end;

    /* current function code */
    JSFunctionDef *currentFunction;
    BOOL isModule; /* parsing a module */
    BOOL allowHtmlComments;
    BOOL extensionJson; /* JSON parsing: true if accepting JSON superset */
    GetLineColCache getLineColCache;
    /* type aliases declared with 'type' ("use types" mode) */
    int decCount; /* decorators parsed and waiting for their target */
    JSAtom decAtoms[8];
    int accCount; /* auto-accessor storage names */
    BOOL decExpression; /* the next postfix expression is a decorator: no index access ('@d [x]() {}') */
    BOOL nanosecondsPending; /* the next function parsed is a namespace body */
    JSAtom nanosecondsPendingName;
    int nanosecondsCount; /* exported names of namespaces: (namespace, name) pairs, to re-open a namespace */
    JSAtom nanosecondsOwner[64];
    JSAtom nanosecondsMember[64];
    int aliasCount;
    JSAtom aliasName[32];
    JSStaticType aliasType[32];
} JSParseState;

static __exception int nextToken(JSParseState *s);

static void freeToken(JSParseState *s, JSToken *token)
{
    switch(token->value) {
    case TOK_NUMBER:
        s->context->FreeValue(token->u.number.value);
        break;
    case TOK_STRING:
    case TOK_TEMPLATE:
        s->context->FreeValue(token->u.str.str);
        break;
    case TOK_REGEXP:
        s->context->FreeValue(token->u.regexp.body);
        s->context->FreeValue(token->u.regexp.flags);
        break;
    case TOK_IDENT:
    case TOK_PRIVATE_NAME:
        s->context->FreeAtom(token->u.identifier.atom);
        break;
    default:
        if (token->value >= TOK_FIRST_KEYWORD &&
            token->value <= TOK_LAST_KEYWORD) {
            s->context->FreeAtom(token->u.identifier.atom);
        }
        break;
    }
}

/* return the zero based line and column number in the source. */
/* Note: we no longer support '\r' as line terminator */
static int getLineCol(int *pcolNumber, const uint8_t *buffer, size_t length)
{
    int line_num, colNumber, c;
    size_t i;
    
    line_num = 0;
    colNumber = 0;
    for(i = 0; i < length; i++) {
        c = buffer[i];
        if (c == '\n') {
            line_num++;
            colNumber = 0;
        } else if (c < 0x80 || c >= 0xc0) {
            colNumber++;
        }
    }
    *pcolNumber = colNumber;
    return line_num;
}

static int getLineColCached(GetLineColCache *s, int *pcolNumber, const uint8_t *pointer)
{
    int line_num, colNumber;
    if (pointer >= s->pointer) {
        line_num = getLineCol(&colNumber, s->pointer, pointer - s->pointer);
        if (line_num == 0) {
            s->colNumber += colNumber;
        } else {
            s->line_num += line_num;
            s->colNumber = colNumber;
        }
    } else {
        line_num = getLineCol(&colNumber, pointer, s->pointer - pointer);
        if (line_num == 0) {
            s->colNumber -= colNumber;
        } else {
            const uint8_t *p;
            s->line_num -= line_num;
            /* find the absolute column position */
            colNumber = 0;
            for(p = pointer - 1; p >= s->buf_start; p--) {
                if (*p == '\n') {
                    break;
                } else if (*p < 0x80 || *p >= 0xc0) {
                    colNumber++;
                }
            }
            s->colNumber = colNumber;
        }
    }
    s->pointer = pointer;
    *pcolNumber = s->colNumber;
    return s->line_num;
}

/* 'ptr' is the position of the error in the source */
static int jsParseErrorV(JSParseState *s, const uint8_t *pointer, const char *format, va_list ap)
{
    JSContext *context = s->context;
    int line_num, colNumber;
    line_num = getLineCol(&colNumber, s->buf_start, pointer - s->buf_start);
    context->ThrowError2(JS_SYNTAX_ERROR, format, ap, FALSE);
    buildBacktrace(context, context->runtime->current_exception, s->filename,
                    line_num + 1, colNumber + 1, 0);
    return -1;
}

static __attribute__((format(printf, 3, 4))) int jsParseErrorPosition(JSParseState *s, const uint8_t *pointer, const char *format, ...)
{
    va_list ap;
    int returnValue;
    
    va_start(ap, format);
    returnValue = jsParseErrorV(s, pointer, format, ap);
    va_end(ap);
    return returnValue;
}

static __attribute__((format(printf, 2, 3))) int jsParseError(JSParseState *s, const char *format, ...)
{
    va_list ap;
    int returnValue;
    
    va_start(ap, format);
    returnValue = jsParseErrorV(s, s->token.pointer, format, ap);
    va_end(ap);
    return returnValue;
}

static int jsParseExpect(JSParseState *s, int token)
{
    if (s->token.value != token) {
        /* XXX: dump token correctly in all cases */
        return jsParseError(s, "expecting '%c'", token);
    }
    return nextToken(s);
}

static int jsParseExpectSemi(JSParseState *s)
{
    if (s->token.value != ';') {
        /* automatic insertion of ';' */
        if (s->token.value == TOK_EOF || s->token.value == '}' || s->gotLf) {
            return 0;
        }
        return jsParseError(s, "expecting '%c'", ';');
    }
    return nextToken(s);
}

static int jsParseErrorReservedIdentifier(JSParseState *s)
{
    char buf1[ATOM_GET_STR_BUF_SIZE];
    return jsParseError(s, "'%s' is a reserved identifier",
                          JS_AtomGetStr(s->context, buf1, sizeof(buf1),
                                        s->token.u.identifier.atom));
}

static __exception int jsParseTemplatePart(JSParseState *s, const uint8_t *p)
{
    uint32_t c;
    StringBuffer bS, *b = &bS;
    JSValue str;

    /* p points to the first byte of the template part */
    if (stringBufferInitialize(s->context, b, 32))
        goto fail;
    for(;;) {
        if (p >= s->buf_end)
            goto unexpectedEof;
        c = *p++;
        if (c == '`') {
            /* template end part */
            break;
        }
        if (c == '$' && *p == '{') {
            /* template start or middle part */
            p++;
            break;
        }
        if (c == '\\') {
            if (stringBufferPutc8(b, c))
                goto fail;
            if (p >= s->buf_end)
                goto unexpectedEof;
            c = *p++;
        }
        /* newline sequences are normalized as single '\n' bytes */
        if (c == '\r') {
            if (*p == '\n')
                p++;
            c = '\n';
        }
        if (c >= 0x80) {
            const uint8_t *p_next;
            c = unicodeFromUtf8(p - 1, UTF8_CHAR_LEN_MAX, &p_next);
            if (c > 0x10FFFF) {
                jsParseErrorPosition(s, p - 1, "invalid UTF-8 sequence");
                goto fail;
            }
            p = p_next;
        }
        if (stringBufferPutc(b, c))
            goto fail;
    }
    str = stringBufferEnd(b);
    if (JS_IsException(str))
        return -1;
    s->token.value = TOK_TEMPLATE;
    s->token.u.str.sep = c;
    s->token.u.str.str = str;
    s->buf_ptr = p;
    return 0;

 unexpectedEof:
    jsParseError(s, "unexpected end of string");
 fail:
    stringBufferFree(b);
    return -1;
}

static __exception int jsParseString(JSParseState *s, int sep,
                                       BOOL doThrow, const uint8_t *p,
                                       JSToken *token, const uint8_t **pp)
{
    int returnValue;
    uint32_t c;
    StringBuffer bS, *b = &bS;
    const uint8_t *pEscape;
    JSValue str;

    /* string */
    if (stringBufferInitialize(s->context, b, 32))
        goto fail;
    for(;;) {
        if (p >= s->buf_end)
            goto invalidChar;
        c = *p;
        if (c < 0x20) {
            if (sep == '`') {
                if (c == '\r') {
                    if (p[1] == '\n')
                        p++;
                    c = '\n';
                }
                /* do not update s->line_num */
            } else if (c == '\n' || c == '\r')
                goto invalidChar;
        }
        p++;
        if (c == sep)
            break;
        if (c == '$' && *p == '{' && sep == '`') {
            /* template start or middle part */
            p++;
            break;
        }
        if (c == '\\') {
            pEscape = p - 1;
            c = *p;
            /* XXX: need a specific JSON case to avoid
               accepting invalid escapes */
            switch(c) {
            case '\0':
                if (p >= s->buf_end)
                    goto invalidChar;
                p++;
                break;
            case '\'':
            case '\"':
            case '\\':
                p++;
                break;
            case '\r':  /* accept DOS and MAC newline sequences */
                if (p[1] == '\n') {
                    p++;
                }
                /* fall thru */
            case '\n':
                /* ignore escaped newline sequence */
                p++;
                continue;
            default:
                if (c >= '0' && c <= '9') {
                    if (!(s->currentFunction->jsMode & JS_MODE_STRICT) && sep != '`')
                        goto parseEscape;
                    if (c == '0' && !(p[1] >= '0' && p[1] <= '9')) {
                        p++;
                        c = '\0';
                    } else {
                        if (c >= '8' || sep == '`') {
                            /* Note: according to ES2021, \8 and \9 are not
                               accepted in strict mode or in templates. */
                            goto invalidEscape;
                        } else {
                            if (doThrow)
                                jsParseErrorPosition(s, pEscape, "octal escape sequences are not allowed in strict mode");
                        }
                        goto fail;
                    }
                } else if (c >= 0x80) {
                    const uint8_t *p_next;
                    c = unicodeFromUtf8(p, UTF8_CHAR_LEN_MAX, &p_next);
                    if (c > 0x10FFFF) {
                        goto invalidUtf8;
                    }
                    p = p_next;
                    /* LS or PS are skipped */
                    if (c == CP_LS || c == CP_PS)
                        continue;
                } else {
                parseEscape:
                    returnValue = lreParseEscape(&p, TRUE);
                    if (returnValue == -1) {
                    invalidEscape:
                        if (doThrow)
                            jsParseErrorPosition(s, pEscape, "malformed escape sequence in string literal");
                        goto fail;
                    } else if (returnValue < 0) {
                        /* ignore the '\' (could output a warning) */
                        p++;
                    } else {
                        c = returnValue;
                    }
                }
                break;
            }
        } else if (c >= 0x80) {
            const uint8_t *p_next;
            c = unicodeFromUtf8(p - 1, UTF8_CHAR_LEN_MAX, &p_next);
            if (c > 0x10FFFF)
                goto invalidUtf8;
            p = p_next;
        }
        if (stringBufferPutc(b, c))
            goto fail;
    }
    str = stringBufferEnd(b);
    if (JS_IsException(str))
        return -1;
    token->value = TOK_STRING;
    token->u.str.sep = c;
    token->u.str.str = str;
    *pp = p;
    return 0;

 invalidUtf8:
    if (doThrow)
        jsParseError(s, "invalid UTF-8 sequence");
    goto fail;
 invalidChar:
    if (doThrow)
        jsParseError(s, "unexpected end of string");
 fail:
    stringBufferFree(b);
    return -1;
}

static inline BOOL tokenIsPseudoKeyword(JSParseState *s, JSAtom atom) {
    return s->token.value == TOK_IDENT && s->token.u.identifier.atom == atom &&
        !s->token.u.identifier.hasEscape;
}

static __exception int jsParseRegexp(JSParseState *s)
{
    const uint8_t *p;
    BOOL inClass;
    StringBuffer bS, *b = &bS;
    StringBuffer b2S, *b2 = &b2S;
    uint32_t c;
    JSValue bodyString, flagsString;

    p = s->buf_ptr;
    p++;
    inClass = FALSE;
    if (stringBufferInitialize(s->context, b, 32))
        return -1;
    if (stringBufferInitialize(s->context, b2, 1))
        goto fail;
    for(;;) {
        if (p >= s->buf_end) {
        eofError:
            jsParseError(s, "unexpected end of regexp");
            goto fail;
        }
        c = *p++;
        if (c == '\n' || c == '\r') {
            goto eolError;
        } else if (c == '/') {
            if (!inClass)
                break;
        } else if (c == '[') {
            inClass = TRUE;
        } else if (c == ']') {
            /* XXX: incorrect as the first character in a class */
            inClass = FALSE;
        } else if (c == '\\') {
            if (stringBufferPutc8(b, c))
                goto fail;
            c = *p++;
            if (c == '\n' || c == '\r')
                goto eolError;
            else if (c == '\0' && p >= s->buf_end)
                goto eofError;
            else if (c >= 0x80) {
                const uint8_t *p_next;
                c = unicodeFromUtf8(p - 1, UTF8_CHAR_LEN_MAX, &p_next);
                if (c > 0x10FFFF) {
                    goto invalidUtf8;
                }
                p = p_next;
                if (c == CP_LS || c == CP_PS)
                    goto eolError;
            }
        } else if (c >= 0x80) {
            const uint8_t *p_next;
            c = unicodeFromUtf8(p - 1, UTF8_CHAR_LEN_MAX, &p_next);
            if (c > 0x10FFFF) {
            invalidUtf8:
                jsParseErrorPosition(s, p - 1, "invalid UTF-8 sequence");
                goto fail;
            }
            /* LS or PS are considered as line terminator */
            if (c == CP_LS || c == CP_PS) {
            eolError:
                jsParseErrorPosition(s, p - 1, "unexpected line terminator in regexp");
                goto fail;
            }
            p = p_next;
        }
        if (stringBufferPutc(b, c))
            goto fail;
    }

    /* flags */
    for(;;) {
        const uint8_t *p_next = p;
        c = *p_next++;
        if (c >= 0x80) {
            c = unicodeFromUtf8(p, UTF8_CHAR_LEN_MAX, &p_next);
            if (c > 0x10FFFF) {
                p++;
                goto invalidUtf8;
            }
        }
        if (!lreJsIsIdentifierNext(c))
            break;
        if (stringBufferPutc(b2, c))
            goto fail;
        p = p_next;
    }

    bodyString = stringBufferEnd(b);
    flagsString = stringBufferEnd(b2);
    if (JS_IsException(bodyString) ||
        JS_IsException(flagsString)) {
        s->context->FreeValue(bodyString);
        s->context->FreeValue(flagsString);
        return -1;
    }
    s->token.value = TOK_REGEXP;
    s->token.u.regexp.body = bodyString;
    s->token.u.regexp.flags = flagsString;
    s->buf_ptr = p;
    return 0;
 fail:
    stringBufferFree(b);
    stringBufferFree(b2);
    return -1;
}

static __exception int identifierReallocate(JSContext *context, char **pbuf, size_t *psize,
                                     char *staticBuffer)
{
    char *buffer, *newBuffer;
    size_t size, new_size;

    buffer = *pbuf;
    size = *psize;
    if (size >= (SIZE_MAX / 3) * 2)
        new_size = SIZE_MAX;
    else
        new_size = size + (size >> 1);
    if (buffer == staticBuffer) {
        newBuffer = (char *)context->Malloc(new_size);
        if (!newBuffer)
            return -1;
        memcpy(newBuffer, buffer, size);
    } else {
        newBuffer = (char *)context->Realloc(buffer, new_size);
        if (!newBuffer)
            return -1;
    }
    *pbuf = newBuffer;
    *psize = new_size;
    return 0;
}

/* Walk up through arrow parameter contexts to find an ancestor with
   the given func_kind flags (JS_FUNC_ASYNC or JS_FUNC_GENERATOR) */
static BOOL functionHasAncestorKind(JSFunctionDef *functionDefinition, int forcedFunctionKind, int kindFlags)
{
    if (forcedFunctionKind >= 0)
        return (forcedFunctionKind & kindFlags) != 0;
    for(;;) {
        if (functionDefinition->functionKind & kindFlags)
            return TRUE;
        if (functionDefinition->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT && kindFlags == JS_FUNC_ASYNC)
            return TRUE;
        /* Arrow function parameters inherit binding from parent context */
        if (functionDefinition->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW && !functionDefinition->inFunctionBody && functionDefinition->parent) 
            functionDefinition = functionDefinition->parent;
        else
            break;
    }
    return FALSE;
}

/* convert a TOK_IDENT to a keyword when needed */
static void updateTokenIdentifier(JSParseState *s, int forcedFunctionKind)
{
    if (s->token.u.identifier.atom <= JS_ATOM_LAST_KEYWORD ||
        (s->token.u.identifier.atom <= JS_ATOM_LAST_STRICT_KEYWORD &&
         (s->currentFunction->jsMode & JS_MODE_STRICT)) ||
        (s->token.u.identifier.atom == JS_ATOM_yield &&
         (functionHasAncestorKind(s->currentFunction, forcedFunctionKind, JS_FUNC_GENERATOR))) ||
        (s->token.u.identifier.atom == JS_ATOM_await &&
         (s->isModule ||
          functionHasAncestorKind(s->currentFunction, forcedFunctionKind, JS_FUNC_ASYNC)))) {
        if (s->token.u.identifier.hasEscape) {
            s->token.u.identifier.isReserved = TRUE;
            s->token.value = TOK_IDENT;
        } else {
            /* The keywords atoms are pre allocated */
            s->token.value = s->token.u.identifier.atom - 1 + TOK_FIRST_KEYWORD;
        }
    }
}

/* if the current token is an identifier or keyword, reparse it
   according to the current function type */
static void reparseIdentifierToken(JSParseState *s, int forcedFunctionKind)
{
    if (s->token.value == TOK_IDENT ||
        (s->token.value >= TOK_FIRST_KEYWORD &&
         s->token.value <= TOK_LAST_KEYWORD)) {
        s->token.value = TOK_IDENT;
        s->token.u.identifier.isReserved = FALSE;
        updateTokenIdentifier(s, forcedFunctionKind);
    }
}

/* 'c' is the first character. Return JS_ATOM_NULL in case of error */
static JSAtom parseIdentifier(JSParseState *s, const uint8_t **pp,
                          BOOL *pidentHasEscape, int c, BOOL is_private)
{
    const uint8_t *p, *p1;
    char identifierBuffer[128], *buffer;
    size_t identifierSize, identifierPosition;
    JSAtom atom;

    p = *pp;
    buffer = identifierBuffer;
    identifierSize = sizeof(identifierBuffer);
    identifierPosition = 0;
    if (is_private)
        buffer[identifierPosition++] = '#';
    for(;;) {
        p1 = p;

        if (c < 128) {
            buffer[identifierPosition++] = c;
        } else {
            identifierPosition += unicodeToUtf8((uint8_t*)buffer + identifierPosition, c);
        }
        c = *p1++;
        if (c == '\\' && *p1 == 'u') {
            c = lreParseEscape(&p1, TRUE);
            *pidentHasEscape = TRUE;
        } else if (c >= 128) {
            c = unicodeFromUtf8(p, UTF8_CHAR_LEN_MAX, &p1);
        }
        if (!lreJsIsIdentifierNext(c))
            break;
        p = p1;
        if (unlikely(identifierPosition >= identifierSize - UTF8_CHAR_LEN_MAX)) {
            if (identifierReallocate(s->context, &buffer, &identifierSize, identifierBuffer)) {
                atom = JS_ATOM_NULL;
                goto done;
            }
        }
    }
    atom = s->context->NewAtomLen(buffer, identifierPosition);
 done:
    if (unlikely(buffer != identifierBuffer))
        s->context->Free(buffer);
    *pp = p;
    return atom;
}


static __exception int nextToken(JSParseState *s)
{
    const uint8_t *p;
    int c;
    BOOL identifierHasEscape;
    JSAtom atom;

    if (s->context->runtime->CheckStackOverflow(0)) {
        return jsParseError(s, "stack overflow");
    }

    freeToken(s, &s->token);

    p = s->lastPointer = s->buf_ptr;
    s->gotLf = FALSE;
 redo:
    s->token.pointer = p;
    c = *p;
    switch(c) {
    case 0:
        if (p >= s->buf_end) {
            s->token.value = TOK_EOF;
        } else {
            goto definitionToken;
        }
        break;
    case '`':
        if (jsParseTemplatePart(s, p + 1))
            goto fail;
        p = s->buf_ptr;
        break;
    case '\'':
    case '\"':
        if (jsParseString(s, c, TRUE, p + 1, &s->token, &p))
            goto fail;
        break;
    case '\r':  /* accept DOS and MAC newline sequences */
        if (p[1] == '\n') {
            p++;
        }
        /* fall thru */
    case '\n':
        p++;
    lineTerminator:
        s->gotLf = TRUE;
        goto redo;
    case '\f':
    case '\v':
    case ' ':
    case '\t':
        p++;
        goto redo;
    case '/':
        if (p[1] == '*') {
            /* comment */
            p += 2;
            for(;;) {
                if (*p == '\0' && p >= s->buf_end) {
                    jsParseError(s, "unexpected end of comment");
                    goto fail;
                }
                if (p[0] == '*' && p[1] == '/') {
                    p += 2;
                    break;
                }
                if (*p == '\n' || *p == '\r') {
                    s->gotLf = TRUE; /* considered as LF for ASI */
                    p++;
                } else if (*p >= 0x80) {
                    c = unicodeFromUtf8(p, UTF8_CHAR_LEN_MAX, &p);
                    if (c == CP_LS || c == CP_PS) {
                        s->gotLf = TRUE; /* considered as LF for ASI */
                    } else if (c == -1) {
                        p++; /* skip invalid UTF-8 */
                    }
                } else {
                    p++;
                }
            }
            goto redo;
        } else if (p[1] == '/') {
            /* line comment */
            p += 2;
        skipLineComment:
            for(;;) {
                if (*p == '\0' && p >= s->buf_end)
                    break;
                if (*p == '\r' || *p == '\n')
                    break;
                if (*p >= 0x80) {
                    c = unicodeFromUtf8(p, UTF8_CHAR_LEN_MAX, &p);
                    /* LS or PS are considered as line terminator */
                    if (c == CP_LS || c == CP_PS) {
                        break;
                    } else if (c == -1) {
                        p++; /* skip invalid UTF-8 */
                    }
                } else {
                    p++;
                }
            }
            goto redo;
        } else if (p[1] == '=') {
            p += 2;
            s->token.value = TOK_DIV_ASSIGN;
        } else {
            p++;
            s->token.value = c;
        }
        break;
    case '\\':
        if (p[1] == 'u') {
            const uint8_t *p1 = p + 1;
            int c1 = lreParseEscape(&p1, TRUE);
            if (c1 >= 0 && lreJsIsIdentifierFirst(c1)) {
                c = c1;
                p = p1;
                identifierHasEscape = TRUE;
                goto hasIdentifier;
            } else {
                /* XXX: syntax error? */
            }
        }
        goto definitionToken;
    case 'a': case 'b': case 'c': case 'd':
    case 'e': case 'f': case 'g': case 'h':
    case 'i': case 'j': case 'k': case 'l':
    case 'm': case 'n': case 'o': case 'p':
    case 'q': case 'r': case 's': case 't':
    case 'u': case 'v': case 'w': case 'x':
    case 'y': case 'z':
    case 'A': case 'B': case 'C': case 'D':
    case 'E': case 'F': case 'G': case 'H':
    case 'I': case 'J': case 'K': case 'L':
    case 'M': case 'N': case 'O': case 'P':
    case 'Q': case 'R': case 'S': case 'T':
    case 'U': case 'V': case 'W': case 'X':
    case 'Y': case 'Z':
    case '_':
    case '$':
        /* identifier */
        p++;
        identifierHasEscape = FALSE;
    hasIdentifier:
        atom = parseIdentifier(s, &p, &identifierHasEscape, c, FALSE);
        if (atom == JS_ATOM_NULL)
            goto fail;
        s->token.u.identifier.atom = atom;
        s->token.u.identifier.hasEscape = identifierHasEscape;
        s->token.u.identifier.isReserved = FALSE;
        s->token.value = TOK_IDENT;
        updateTokenIdentifier(s, -1);
        break;
    case '#':
        /* private name */
        {
            const uint8_t *p1;
            p++;
            p1 = p;
            c = *p1++;
            if (c == '\\' && *p1 == 'u') {
                c = lreParseEscape(&p1, TRUE);
            } else if (c >= 128) {
                c = unicodeFromUtf8(p, UTF8_CHAR_LEN_MAX, &p1);
            }
            if (!lreJsIsIdentifierFirst(c)) {
                jsParseError(s, "invalid first character of private name");
                goto fail;
            }
            p = p1;
            identifierHasEscape = FALSE; /* not used */
            atom = parseIdentifier(s, &p, &identifierHasEscape, c, TRUE);
            if (atom == JS_ATOM_NULL)
                goto fail;
            s->token.u.identifier.atom = atom;
            s->token.value = TOK_PRIVATE_NAME;
        }
        break;
    case '.':
        if (p[1] == '.' && p[2] == '.') {
            p += 3;
            s->token.value = TOK_ELLIPSIS;
            break;
        }
        if (p[1] >= '0' && p[1] <= '9') {
            goto parseNumber;
        } else {
            goto definitionToken;
        }
        break;
    case '0':
        /* in strict mode, octal literals are not accepted */
        if (isDigit(p[1]) && (s->currentFunction->jsMode & JS_MODE_STRICT)) {
            jsParseError(s, "octal literals are deprecated in strict mode");
            goto fail;
        }
        goto parseNumber;
    case '1': case '2': case '3': case '4':
    case '5': case '6': case '7': case '8':
    case '9':
        /* number */
    parseNumber:
        {
            JSValue returnValue;
            const uint8_t *p1;
            int flags;
            flags = ATOD_ACCEPT_BIN_OCT | ATOD_ACCEPT_LEGACY_OCTAL |
                ATOD_ACCEPT_UNDERSCORES | ATOD_ACCEPT_SUFFIX;
            returnValue = jsAtof(s->context, (const char *)p, (const char **)&p, 0,
                          flags);
            if (JS_IsException(returnValue))
                goto fail;
            /* reject `10instanceof Number` */
            if (returnValue.is_nan() ||
                lreJsIsIdentifierNext(unicodeFromUtf8(p, UTF8_CHAR_LEN_MAX, &p1))) {
                s->context->FreeValue(returnValue);
                jsParseError(s, "invalid number literal");
                goto fail;
            }
            s->token.value = TOK_NUMBER;
            s->token.u.number.value = returnValue;
        }
        break;
    case '*':
        if (p[1] == '=') {
            p += 2;
            s->token.value = TOK_MUL_ASSIGN;
        } else if (p[1] == '*') {
            if (p[2] == '=') {
                p += 3;
                s->token.value = TOK_POW_ASSIGN;
            } else {
                p += 2;
                s->token.value = TOK_POW;
            }
        } else {
            goto definitionToken;
        }
        break;
    case '%':
        if (p[1] == '=') {
            p += 2;
            s->token.value = TOK_MOD_ASSIGN;
        } else {
            goto definitionToken;
        }
        break;
    case '+':
        if (p[1] == '=') {
            p += 2;
            s->token.value = TOK_PLUS_ASSIGN;
        } else if (p[1] == '+') {
            p += 2;
            s->token.value = TOK_INC;
        } else {
            goto definitionToken;
        }
        break;
    case '-':
        if (p[1] == '=') {
            p += 2;
            s->token.value = TOK_MINUS_ASSIGN;
        } else if (p[1] == '-') {
            if (s->allowHtmlComments && p[2] == '>' &&
                (s->gotLf || s->lastPointer == s->buf_start)) {
                /* Annex B: `-->` at beginning of line is an html comment end.
                   It extends to the end of the line.
                 */
                goto skipLineComment;
            }
            p += 2;
            s->token.value = TOK_DEC;
        } else {
            goto definitionToken;
        }
        break;
    case '<':
        if (p[1] == '=') {
            p += 2;
            s->token.value = TOK_LTE;
        } else if (p[1] == '<') {
            if (p[2] == '=') {
                p += 3;
                s->token.value = TOK_SHL_ASSIGN;
            } else {
                p += 2;
                s->token.value = TOK_SHL;
            }
        } else if (s->allowHtmlComments &&
                   p[1] == '!' && p[2] == '-' && p[3] == '-') {
            /* Annex B: handle `<!--` single line html comments */
            goto skipLineComment;
        } else {
            goto definitionToken;
        }
        break;
    case '>':
        if (p[1] == '=') {
            p += 2;
            s->token.value = TOK_GTE;
        } else if (p[1] == '>') {
            if (p[2] == '>') {
                if (p[3] == '=') {
                    p += 4;
                    s->token.value = TOK_SHR_ASSIGN;
                } else {
                    p += 3;
                    s->token.value = TOK_SHR;
                }
            } else if (p[2] == '=') {
                p += 3;
                s->token.value = TOK_SAR_ASSIGN;
            } else {
                p += 2;
                s->token.value = TOK_SAR;
            }
        } else {
            goto definitionToken;
        }
        break;
    case '=':
        if (p[1] == '=') {
            if (p[2] == '=') {
                p += 3;
                s->token.value = TOK_STRICT_EQ;
            } else {
                p += 2;
                s->token.value = TOK_EQ;
            }
        } else if (p[1] == '>') {
            p += 2;
            s->token.value = TOK_ARROW;
        } else {
            goto definitionToken;
        }
        break;
    case '!':
        if (p[1] == '=') {
            if (p[2] == '=') {
                p += 3;
                s->token.value = TOK_STRICT_NEQ;
            } else {
                p += 2;
                s->token.value = TOK_NEQ;
            }
        } else {
            goto definitionToken;
        }
        break;
    case '&':
        if (p[1] == '=') {
            p += 2;
            s->token.value = TOK_AND_ASSIGN;
        } else if (p[1] == '&') {
            if (p[2] == '=') {
                p += 3;
                s->token.value = TOK_LAND_ASSIGN;
            } else {
                p += 2;
                s->token.value = TOK_LAND;
            }
        } else {
            goto definitionToken;
        }
        break;
    case '^':
        if (p[1] == '=') {
            p += 2;
            s->token.value = TOK_XOR_ASSIGN;
        } else {
            goto definitionToken;
        }
        break;
    case '|':
        if (p[1] == '=') {
            p += 2;
            s->token.value = TOK_OR_ASSIGN;
        } else if (p[1] == '|') {
            if (p[2] == '=') {
                p += 3;
                s->token.value = TOK_LOR_ASSIGN;
            } else {
                p += 2;
                s->token.value = TOK_LOR;
            }
        } else {
            goto definitionToken;
        }
        break;
    case '?':
        if (p[1] == '?') {
            if (p[2] == '=') {
                p += 3;
                s->token.value = TOK_DOUBLE_QUESTION_MARK_ASSIGN;
            } else {
                p += 2;
                s->token.value = TOK_DOUBLE_QUESTION_MARK;
            }
        } else if (p[1] == '.' && !(p[2] >= '0' && p[2] <= '9')) {
            p += 2;
            s->token.value = TOK_QUESTION_MARK_DOT;
        } else {
            goto definitionToken;
        }
        break;
    default:
        if (c >= 128) {
            /* unicode value */
            c = unicodeFromUtf8(p, UTF8_CHAR_LEN_MAX, &p);
            switch(c) {
            case CP_PS:
            case CP_LS:
                /* XXX: should avoid incrementing line_number, but
                   needed to handle HTML comments */
                goto lineTerminator;
            default:
                if (lreIsSpace(c)) {
                    goto redo;
                } else if (lreJsIsIdentifierFirst(c)) {
                    identifierHasEscape = FALSE;
                    goto hasIdentifier;
                } else {
                    jsParseError(s, "unexpected character");
                    goto fail;
                }
            }
        }
    definitionToken:
        s->token.value = c;
        p++;
        break;
    }
    s->buf_ptr = p;

    //    dump_token(s, &s->token);
    return 0;

 fail:
    s->token.value = TOK_ERROR;
    return -1;
}

/* 'c' is the first character. Return JS_ATOM_NULL in case of error */
/* XXX: accept unicode identifiers as JSON5 ? */
static JSAtom jsonParseIdentifier(JSParseState *s, const uint8_t **pp, int c)
{
    const uint8_t *p;
    char identifierBuffer[128], *buffer;
    size_t identifierSize, identifierPosition;
    JSAtom atom;

    p = *pp;
    buffer = identifierBuffer;
    identifierSize = sizeof(identifierBuffer);
    identifierPosition = 0;
    for(;;) {
        buffer[identifierPosition++] = c;
        c = *p;
        if (c >= 128 || !lreIsIdContinueByte(c))
            break;
        p++;
        if (unlikely(identifierPosition >= identifierSize - UTF8_CHAR_LEN_MAX)) {
            if (identifierReallocate(s->context, &buffer, &identifierSize, identifierBuffer)) {
                atom = JS_ATOM_NULL;
                goto done;
            }
        }
    }
    atom = s->context->NewAtomLen(buffer, identifierPosition);
 done:
    if (unlikely(buffer != identifierBuffer))
        s->context->Free(buffer);
    *pp = p;
    return atom;
}

static int jsonParseString(JSParseState *s, const uint8_t **pp, int sep)
{
    const uint8_t *p, *p_next;
    int i;
    uint32_t c;
    StringBuffer bS, *b = &bS;

    if (stringBufferInitialize(s->context, b, 32))
        goto fail;

    p = *pp;
    for(;;) {
        if (p >= s->buf_end) {
            goto endOfInput;
        }
        c = *p++;
        if (c == sep)
            break;
        if (c < 0x20) {
            jsParseErrorPosition(s, p - 1, "Bad control character in string literal");
            goto fail;
        }
        if (c == '\\') {
            c = *p++;
            switch(c) {
            case 'b':   c = '\b'; break;
            case 'f':   c = '\f'; break;
            case 'n':   c = '\n'; break;
            case 'r':   c = '\r'; break;
            case 't':   c = '\t'; break;
            case '\\':  break;
            case '/':   break; 
            case 'u':
                c = 0;
                for(i = 0; i < 4; i++) {
                    int h = fromHex(*p++);
                    if (h < 0) {
                        jsParseErrorPosition(s, p - 1, "Bad Unicode escape");
                        goto fail;
                    }
                    c = (c << 4) | h;
                }
                break;
            case '\n':
                if (s->extensionJson)
                    continue;
                goto badEscape;
            case 'v':
                if (s->extensionJson) {
                    c = '\v';
                    break;
                }
                goto badEscape;
            default:
                if (c == sep)
                    break;
                if (p > s->buf_end)
                    goto endOfInput;
            badEscape:
                jsParseErrorPosition(s, p - 1, "Bad escaped character");
                goto fail;
            }
        } else
        if (c >= 0x80) {
            c = unicodeFromUtf8(p - 1, UTF8_CHAR_LEN_MAX, &p_next);
            if (c > 0x10FFFF) {
                jsParseErrorPosition(s, p - 1, "Bad UTF-8 sequence");
                goto fail;
            }
            p = p_next;
        }
        if (stringBufferPutc(b, c))
            goto fail;
    }
    s->token.value = TOK_STRING;
    s->token.u.str.sep = sep;
    s->token.u.str.str = stringBufferEnd(b);
    *pp = p;
    return 0;

 endOfInput:
    jsParseError(s, "Unexpected end of JSON input");
 fail:
    stringBufferFree(b);
    return -1;
}

static int jsonParseNumber(JSParseState *s, const uint8_t **pp)
{
    const uint8_t *p = *pp;
    const uint8_t *pStart = p;
    int radix;
    double d;
    JSATODTempMem atodMemory;
    
    if (*p == '+' || *p == '-')
        p++;

    if (!isDigit(*p)) {
        if (s->extensionJson) {
            if (strstart((const char *)p, "Infinity", (const char **)&p)) {
                d = 1.0 / 0.0;
                if (*pStart == '-')
                    d = -d;
                goto done;
            } else if (strstart((const char *)p, "NaN", (const char **)&p)) {
                d = NAN;
                goto done;
            } else if (*p != '.') {
                goto unexpectedToken;
            }
        } else {
            goto unexpectedToken;
        }
    }

    if (p[0] == '0') {
        if (s->extensionJson) {
            /* also accepts base 16, 8 and 2 prefix for integers */
            radix = 10;
            if (p[1] == 'x' || p[1] == 'X') {
                p += 2;
                radix = 16;
            } else if ((p[1] == 'o' || p[1] == 'O')) {
                p += 2;
                radix = 8;
            } else if ((p[1] == 'b' || p[1] == 'B')) {
                p += 2;
                radix = 2;
            }
            if (radix != 10) {
                /* prefix is present */
                if (toDigit(*p) >= radix) {
                unexpectedToken:
                    return jsParseErrorPosition(s, p, "Unexpected token '%c'", *p);
                }
                d = jsAtod((const char *)pStart, (const char **)&p, 0,
                            JS_ATOD_INT_ONLY | JS_ATOD_ACCEPT_BIN_OCT, &atodMemory);
                goto done;
            }
        }
        if (isDigit(p[1]))
            return jsParseErrorPosition(s, p, "Unexpected number");
    }

    while (isDigit(*p))
        p++;

    if (*p == '.') {
        p++;
        if (!isDigit(*p))
            return jsParseErrorPosition(s, p, "Unterminated fractional number");
        while (isDigit(*p))
            p++;
    }
    if (*p == 'e' || *p == 'E') {
        p++;
        if (*p == '+' || *p == '-')
            p++;
        if (!isDigit(*p))
            return jsParseErrorPosition(s, p, "Exponent part is missing a number");
        while (isDigit(*p))
            p++;
    }
    d = jsAtod((const char *)pStart, NULL, 10, 0, &atodMemory);
 done:
    s->token.value = TOK_NUMBER;
    s->token.u.number.value = s->context->NewFloat64(d);
    *pp = p;
    return 0;
}

static __exception int jsonNextToken(JSParseState *s)
{
    const uint8_t *p;
    int c;
    JSAtom atom;

    if (s->context->runtime->CheckStackOverflow(0)) {
        return jsParseError(s, "stack overflow");
    }

    freeToken(s, &s->token);

    p = s->lastPointer = s->buf_ptr;
 redo:
    s->token.pointer = p;
    c = *p;
    switch(c) {
    case 0:
        if (p >= s->buf_end) {
            s->token.value = TOK_EOF;
        } else {
            goto definitionToken;
        }
        break;
    case '\'':
        if (!s->extensionJson) {
            /* JSON does not accept single quoted strings */
            goto definitionToken;
        }
        /* fall through */
    case '\"':
        p++;
        if (jsonParseString(s, &p, c))
            goto fail;
        break;
    case '\r':  /* accept DOS and MAC newline sequences */
        if (p[1] == '\n') {
            p++;
        }
        /* fall thru */
    case '\n':
        p++;
        goto redo;
    case '\f':
    case '\v':
        if (!s->extensionJson) {
            /* JSONWhitespace does not match <VT>, nor <FF> */
            goto definitionToken;
        }
        /* fall through */
    case ' ':
    case '\t':
        p++;
        goto redo;
    case '/':
        if (!s->extensionJson) {
            /* JSON does not accept comments */
            goto definitionToken;
        }
        if (p[1] == '*') {
            /* comment */
            p += 2;
            for(;;) {
                if (*p == '\0' && p >= s->buf_end) {
                    jsParseError(s, "unexpected end of comment");
                    goto fail;
                }
                if (p[0] == '*' && p[1] == '/') {
                    p += 2;
                    break;
                }
                if (*p >= 0x80) {
                    c = unicodeFromUtf8(p, UTF8_CHAR_LEN_MAX, &p);
                    if (c == -1) {
                        p++; /* skip invalid UTF-8 */
                    }
                } else {
                    p++;
                }
            }
            goto redo;
        } else if (p[1] == '/') {
            /* line comment */
            p += 2;
            for(;;) {
                if (*p == '\0' && p >= s->buf_end)
                    break;
                if (*p == '\r' || *p == '\n')
                    break;
                if (*p >= 0x80) {
                    c = unicodeFromUtf8(p, UTF8_CHAR_LEN_MAX, &p);
                    /* LS or PS are considered as line terminator */
                    if (c == CP_LS || c == CP_PS) {
                        break;
                    } else if (c == -1) {
                        p++; /* skip invalid UTF-8 */
                    }
                } else {
                    p++;
                }
            }
            goto redo;
        } else {
            goto definitionToken;
        }
        break;
    case 'a': case 'b': case 'c': case 'd':
    case 'e': case 'f': case 'g': case 'h':
    case 'i': case 'j': case 'k': case 'l':
    case 'm': case 'n': case 'o': case 'p':
    case 'q': case 'r': case 's': case 't':
    case 'u': case 'v': case 'w': case 'x':
    case 'y': case 'z':
    case 'A': case 'B': case 'C': case 'D':
    case 'E': case 'F': case 'G': case 'H':
    case 'I': case 'J': case 'K': case 'L':
    case 'M': case 'N': case 'O': case 'P':
    case 'Q': case 'R': case 'S': case 'T':
    case 'U': case 'V': case 'W': case 'X':
    case 'Y': case 'Z':
    case '_':
    case '$':
        p++;
        atom = jsonParseIdentifier(s, &p, c);
        if (atom == JS_ATOM_NULL)
            goto fail;
        s->token.u.identifier.atom = atom;
        s->token.u.identifier.hasEscape = FALSE;
        s->token.u.identifier.isReserved = FALSE;
        s->token.value = TOK_IDENT;
        break;
    case '+':
        if (!s->extensionJson)
            goto definitionToken;
        goto parseNumber;
    case '.':
        if (s->extensionJson && isDigit(p[1]))
            goto parseNumber;
        else
            goto definitionToken;
    case '-':
    case '0':
    case '1': case '2': case '3': case '4':
    case '5': case '6': case '7': case '8':
    case '9':
        /* number */
    parseNumber:
        if (jsonParseNumber(s, &p))
            goto fail;
        break;
    default:
        if (c >= 128) {
            jsParseError(s, "unexpected character");
            goto fail;
        }
    definitionToken:
        s->token.value = c;
        p++;
        break;
    }
    s->buf_ptr = p;

    //    dump_token(s, &s->token);
    return 0;

 fail:
    s->token.value = TOK_ERROR;
    return -1;
}

static int matchIdentifier(const uint8_t *p, const char *s) {
    uint32_t c;
    while (*s) {
        if ((uint8_t)*s++ != *p++)
            return 0;
    }
    c = *p;
    if (c >= 128)
        c = unicodeFromUtf8(p, UTF8_CHAR_LEN_MAX, &p);
    return !lreJsIsIdentifierNext(c);
}

/* simple_next_token() is used to check for the next token in simple cases.
   It is only used for ':' and '=>', 'let' or 'function' look-ahead.
   (*pp) is only set if TOK_IMPORT is returned for JS_DetectModule()
   Whitespace and comments are skipped correctly.
   Then the next token is analyzed, only for specific words.
   Return values:
   - '\n' if !no_line_terminator
   - TOK_ARROW, TOK_IN, TOK_IMPORT, TOK_OF, TOK_EXPORT, TOK_FUNCTION
   - TOK_IDENT is returned for other identifiers and keywords
   - otherwise the next character or unicode codepoint is returned.
 */
static int simpleNextToken(const uint8_t **pp, BOOL noLineTerminator)
{
    const uint8_t *p;
    uint32_t c;

    /* skip spaces and comments */
    p = *pp;
    for (;;) {
        switch(c = *p++) {
        case '\r':
        case '\n':
            if (noLineTerminator)
                return '\n';
            continue;
        case ' ':
        case '\t':
        case '\v':
        case '\f':
            continue;
        case '/':
            if (*p == '/') {
                if (noLineTerminator)
                    return '\n';
                while (*p && *p != '\r' && *p != '\n')
                    p++;
                continue;
            }
            if (*p == '*') {
                while (*++p) {
                    if ((*p == '\r' || *p == '\n') && noLineTerminator)
                        return '\n';
                    if (*p == '*' && p[1] == '/') {
                        p += 2;
                        break;
                    }
                }
                continue;
            }
            break;
        case '=':
            if (*p == '>')
                return TOK_ARROW;
            break;
        case 'i':
            if (matchIdentifier(p, "n"))
                return TOK_IN;
            if (matchIdentifier(p, "mport")) {
                *pp = p + 5;
                return TOK_IMPORT;
            }
            return TOK_IDENT;
        case 'o':
            if (matchIdentifier(p, "f"))
                return TOK_OF;
            return TOK_IDENT;
        case 'e':
            if (matchIdentifier(p, "xport"))
                return TOK_EXPORT;
            if (matchIdentifier(p, "num"))
                return TOK_ENUM;
            return TOK_IDENT;
        case 'f':
            if (matchIdentifier(p, "unction"))
                return TOK_FUNCTION;
            return TOK_IDENT;
        case '\\':
            if (*p == 'u') {
                if (lreJsIsIdentifierFirst(lreParseEscape(&p, TRUE)))
                    return TOK_IDENT;
            }
            break;
        default:
            if (c >= 128) {
                c = unicodeFromUtf8(p - 1, UTF8_CHAR_LEN_MAX, &p);
                if (noLineTerminator && (c == CP_PS || c == CP_LS))
                    return '\n';
            }
            if (lreIsSpace(c))
                continue;
            if (lreJsIsIdentifierFirst(c))
                return TOK_IDENT;
            break;
        }
        return c;
    }
}

static int peekToken(JSParseState *s, BOOL noLineTerminator)
{
    const uint8_t *p = s->buf_ptr;
    return simpleNextToken(&p, noLineTerminator);
}

static void skipShebang(const uint8_t **pp, const uint8_t *buf_end)
{
    const uint8_t *p = *pp;
    int c;

    if (p[0] == '#' && p[1] == '!') {
        p += 2;
        while (p < buf_end) {
            if (*p == '\n' || *p == '\r') {
                break;
            } else if (*p >= 0x80) {
                c = unicodeFromUtf8(p, UTF8_CHAR_LEN_MAX, &p);
                if (c == CP_LS || c == CP_PS) {
                    break;
                } else if (c == -1) {
                    p++; /* skip invalid UTF-8 */
                }
            } else {
                p++;
            }
        }
        *pp = p;
    }
}

/* return true if 'input' contains the source of a module
   (heuristic). 'input' must be a zero terminated.

   Heuristic: skip comments and expect 'import' keyword not followed
   by '(' or '.' or export keyword.
*/
BOOL JS_DetectModule(const char *input, size_t inputLength)
{
    const uint8_t *p = (const uint8_t *)input;
    int token;

    skipShebang(&p, p + inputLength);
    switch(simpleNextToken(&p, FALSE)) {
    case TOK_IMPORT:
        token = simpleNextToken(&p, FALSE);
        return (token != '.' && token != '(');
    case TOK_EXPORT:
        return TRUE;
    default:
        return FALSE;
    }
}

static inline int getPreviousOpcode(JSFunctionDef *functionDefinition) {
    return functionDefinition->lastOperation < 0 ? OP_invalid : functionDefinition->lastOperation;
}
