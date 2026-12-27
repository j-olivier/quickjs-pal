/*
 * Direct register emission (see ts_compliance.md section 5).
 *
 * A second pass over the tokens of a function body that emits the register
 * IR without going through the stack bytecode. It is an additional product:
 * the stack parser still runs and its bytecode is kept, so a function this
 * pass cannot handle (or whose IR is rejected later) runs through the
 * stack to register conversion exactly as before.
 *
 * Phase 1 (js_codegen_function, at the end of the function body): re-lexes
 * the body and records abstract instructions. Names are not resolved yet
 * because the enclosing function is still being parsed.
 * Phase 2 (js_codegen_build, in js_create_function before the variables are
 * resolved): resolves every name with the real resolver (the oracle), so
 * scoping, closures and globals behave exactly as in the stack path, then
 * builds the IRFunc.
 *
 * Temporaries: expression results live in T(d), d being the depth of the
 * virtual stack, like the slots of stack2reg. Any construct that is not
 * handled abandons the whole function with a reason that is counted.
 */

#define D_BT 0x20000000u /* the boolean temporary */
#define D_ARG(n) (0x28000000u + (n)) /* an argument register */
#define D_TI(n) (0x10000000u + (n)) /* typed scratch registers: i32 */
#define D_TF(n) (0x18000000u + (n)) /* and f64 */

enum { DK_PLAIN, DK_BIND, DK_VGET, DK_VPUT, DK_SCOPE, DK_LEAVE, DK_USING };

struct DInst {
    uint16_t op;
    uint8_t kind;
    uint32_t a, b, c;
    int32_t imm;
    uint32_t k;
    uint32_t label;
    uint32_t callee, thisreg, argumentsOff, argumentCount;
    uint32_t position; /* source offset + 1, 0 if unknown */
    uint64_t sig; /* VGET of a call target: the typed signature the emitter assumed, 0 if none */
};

struct DConst {
    ConstKind kind;
    uint64_t payload;
};

struct JSCodegen {
    DInst *instructions; int ninsts, instructionsSize;
    DConst *consts; int nconsts, constsSize;
    uint32_t *arguments; int parameterCountUsed, args_size;
    JSAtom *atoms; int natoms, atomsSize;
    int nlabels, maxtemp;
    int parameterCount, nlocals;
    bool usesThis, usesPriv, usesHome, usesSuperctor;
    bool usesArguments, usesNewtarget, usesFuncname;
    IRFunc *ir;
};

static void jsCodegenFree(JSContext *context, JSCodegen *D, bool keepAtoms)
{
    if (!D)
        return;
    if (!keepAtoms) {
        for (int i = 0; i < D->natoms; i++)
            context->FreeAtom(D->atoms[i]);
        context->Free(D->atoms);
    }
    if (D->ir) {
        D->ir->destroy();
        context->Free(D->ir);
    }
    context->Free(D->instructions);
    context->Free(D->consts);
    context->Free(D->arguments);
    context->Free(D);
}

struct DLoop { uint32_t brk, cont; JSAtom name; bool block; int tdepth, ctdepth, fin, scope; }; /* cont == IR_NO_LABEL: a switch or a labeled block */
struct DFin { /* a try with a finally block being compiled */
    int X, F;                 /* temps: the exception or return value, the completion code */
    uint32_t lc;              /* entry of the finally block with F set */
    int tdepth0, scope;       /* handler depth outside the try, scope of the statement */
    int npend;
    struct { int kind, li; } pend[6]; /* jumps (kind 1 break, 2 continue) left through the block, code 3 + index */
    bool hasReturnValue;             /* a return goes through the block, code 2 */
};
struct DUsing { /* the try-finally of a block that holds using declarations */
    int scope, X, F, S, savebase;
    uint32_t lfin, lc, lend;
    bool async;
};
struct DIter { int level, reg; bool isAsync; }; /* a for-of loop: the handler depth inside it and its iterator temp */
struct DLv { int kind; int end; int d; uint32_t position; }; /* 1 identifier, 2 member, 3 index */

struct DCtx {
    JSParseState *s;
    JSContext *context;
    JSFunctionDef *functionDefinition;
    JSCodegen *D;
    const char *why;
    bool hard;
    int chainKind; /* last_kind when the last optional chain ended: a property access */
    bool expressionComma; /* the last expression was a comma list */
    bool decExpression; /* a decorator expression: no index access */
    bool deleteNext, deleteDone; /* 'delete a?.b': the operand chain performs the deletion */
    const uint8_t *noinPointer;  /* the 'in' token that ends a for-in head initializer */
    uint32_t callEnd;     /* instruction count where the last call expression ended */
    uint32_t chainEndAt; /* instruction count where the last optional chain ended, 0 if none */
    int currentScope, nextScope;
    DLoop loops[16];
    int nloops;
    bool nolet;               /* the statement is a sub-statement: 'let' then a line break is an identifier */
    int nfinally; /* finally blocks seen (script completion value) */
    struct listHead *child_it; /* next child function in source order */
    int anonClass = -1;      /* the defclass instruction of an anonymous class expression, or -1 */
    int anonAt, anonDirect;      /* an anonymous function was just created in temp anon_d, ninsts == anon_at */
    int anonK;               /* index of the instruction to name it */
    int nanosecondsRi;                /* next exported statement of a namespace body */
    int enumOrd;             /* the enum blocks walked so far */
    int tdepth;               /* active exception handlers */
    int fin;                  /* of which belong to a try with a finally block */
    DFin fins[8];             /* the try-finally statements being compiled, innermost last */
    int nfins;
    DUsing usings[4];
    int nusings;
    int usingScope;          /* scope of the statement list that may hold using declarations, -1 if none */
    int fieldNext;           /* next class field mark of the function */
    int hidNext;             /* next hidden decorator variable of the function (JSFunctionDef::hid) */
    JSAtom cdec[8];           /* class decorators read before the class */
    int ncdec;
    DIter its[16];            /* the for-of loops being compiled, innermost last */
    int nits;
    int base;                 /* first free temporary of the statements (a switch keeps its value below) */
    JSAtom pendingLabel;     /* label of the loop that is about to start */
    int boundAt;
    DLv lv;
    int lastKind; /* 1 member, 2 index: the call below becomes a method call */
    int lastEnd;
    int plainTimeKind;              /* a member target of a pattern, made before its value: 2 named, 3 indexed */
    uint32_t plainTimeK;
    bool plainTimePv;
    int plainTimeRo;                /* the registers (temps) of the object and the key of that target */
    bool preref;              /* the reference of the next pattern target was made before its value was read */
    uint32_t parenLvalueEnd;    /* ninsts after a parenthesized name: (x) = function () {} does not name the function */
    int parenN0;
    int parenEnd; /* instruction count after the last parenthesized expression */
    int depth;
    uint32_t position;
    DInst dummy;
    bool types;               /* "use types" function: expression types are tracked */
    uint32_t litK;           /* constant index of the last integer literal */
    uint32_t storePosition;       /* position of the member store of the assignment being compiled */
    JSStaticType lvalueObject, lvalueIndex; /* types of the object and the index of the last element read */
    JSStaticType ety[256];    /* static type of the value in each temporary */
};

static void directHere(DCtx *c)
{
    c->position = (uint32_t)(c->s->token.pointer - c->s->buf_start) + 1;
}

static bool directBail(DCtx *c, const char *why)
{
    if (!c->why) {
        c->why = why;
        if (c->context->runtime->dumpIr) { char b[48]; int n = 0; const uint8_t *q = c->s->token.pointer; while (n < 40 && q[n] && q[n] != 10) { b[n] = (char)q[n]; n++; } b[n] = 0; jspal_printf(c->context->runtime->pal, "DWHY %s @ %s \x01%s\n", why, b, c->s->filename ? c->s->filename : "?"); }
    }
    return false;
}

static bool directNext(DCtx *c)
{
    if (nextToken(c->s)) {
        c->hard = true;
        if (!c->why)
            c->why = "lexer error";
        return false;
    }
    return true;
}

static uint32_t directTemporary(DCtx *c, int d)
{
    if (d < 0 || d > 200) {
        directBail(c, "expression too deep");
        return 0;
    }
    if (d + 2 > c->D->maxtemp)
        c->D->maxtemp = d + 2;
    return (uint32_t)d;
}

static inline JSStaticType directTy(DCtx *c, int d)
{
    return (d >= 0 && d < 256) ? c->ety[d] : JSStaticType::JS_TYPE_NONE;
}

static inline void directSetty(DCtx *c, int d, JSStaticType t)
{
    if (d >= 0 && d < 256)
        c->ety[d] = c->types ? t : JSStaticType::JS_TYPE_NONE;
}

static DInst *directNew(DCtx *c, uint16_t op, uint8_t kind)
{
    JSCodegen *D = c->D;
    DInst *in;
    if (D->ninsts >= (1 << 20)) {
        directBail(c, "function too large");
        return &c->dummy;
    }
    if (jsExpandArray(c->context, &D->instructions, &D->instructionsSize, D->ninsts + 1)) {
        c->hard = true;
        directBail(c, "out of memory");
        return &c->dummy;
    }
    in = &D->instructions[D->ninsts++];
    memset(in, 0, sizeof(*in));
    in->a = in->b = in->c = in->callee = in->thisreg = IR_NO_REG;
    in->k = IR_NO_REG;
    in->label = IR_NO_LABEL;
    in->position = c->position;
    if (c->storePosition && (kind == DK_VPUT || op == (uint16_t)IROp::setf_any || op == (uint16_t)IROp::setidx_any ||
                         op == (uint16_t)IROp::putpriv_any || op == (uint16_t)IROp::putsuperval_any))
        in->position = c->storePosition;
    in->op = op;
    in->kind = kind;
    return in;
}

static void directOperation(DCtx *c, IROp op, uint32_t a, uint32_t b = IR_NO_REG, uint32_t cc = IR_NO_REG)
{
    DInst *in = directNew(c, (uint16_t)op, DK_PLAIN);
    in->a = a; in->b = b; in->c = cc;
}

static void directImm(DCtx *c, IROp op, uint32_t a, uint32_t b, int32_t imm)
{
    DInst *in = directNew(c, (uint16_t)op, DK_PLAIN);
    in->a = a; in->b = b; in->imm = imm;
}

static void directK(DCtx *c, IROp op, uint32_t a, uint32_t b, uint32_t k)
{
    DInst *in = directNew(c, (uint16_t)op, DK_PLAIN);
    in->a = a; in->b = b; in->k = k;
}

/* private name access: a, b and k as for getf_any/setf_any; phase 2 resolves the name (scope in imm) */
static void directPriv(DCtx *c, IROp op, uint32_t a, uint32_t b, uint32_t k)
{
    DInst *in = directNew(c, (uint16_t)op, DK_PLAIN);
    in->a = a; in->b = b; in->k = k;
    in->imm = c->currentScope;
    c->D->usesPriv = true;
}

static void directSetm(DCtx *c, bool pv, uint32_t object, uint32_t value, uint32_t k)
{
    if (pv)
        directPriv(c, IROp::putpriv_any, object, value, k);
    else
        directK(c, IROp::setf_any, object, value, k);
}

static void directJump(DCtx *c, IROp op, uint32_t a, uint32_t label)
{
    DInst *in = directNew(c, (uint16_t)op, DK_PLAIN);
    in->a = a; in->label = label;
}

static uint32_t directLabel(DCtx *c)
{
    return (uint32_t)c->D->nlabels++;
}

static void directBind(DCtx *c, uint32_t label)
{
    DInst *in = directNew(c, 0, DK_BIND);
    in->label = label;
    c->boundAt = c->D->ninsts;
}

/* args are the consecutive temporaries first .. first + argc - 1 */
static void directCall(DCtx *c, IROp op, uint32_t destination, uint32_t callee, uint32_t thisreg,
                   uint32_t first, uint32_t argumentCount)
{
    JSCodegen *D = c->D;
    uint32_t off = (uint32_t)D->parameterCountUsed;
    if (argumentCount > 1024) {
        directBail(c, "too many arguments");
        return;
    }
    if (jsExpandArray(c->context, &D->arguments, &D->args_size, D->parameterCountUsed + (int)argumentCount + 1)) {
        c->hard = true;
        directBail(c, "out of memory");
        return;
    }
    for (uint32_t i = 0; i < argumentCount; i++)
        D->arguments[D->parameterCountUsed++] = first + i;
    DInst *in = directNew(c, (uint16_t)op, DK_PLAIN);
    in->a = destination; in->callee = callee; in->thisreg = thisreg;
    in->argumentsOff = off; in->argumentCount = argumentCount;
}

static uint32_t directConst(DCtx *c, ConstKind kind, uint64_t payload)
{
    JSCodegen *D = c->D;
    if (jsExpandArray(c->context, &D->consts, &D->constsSize, D->nconsts + 1)) {
        c->hard = true;
        directBail(c, "out of memory");
        return 0;
    }
    D->consts[D->nconsts].kind = kind;
    D->consts[D->nconsts].payload = payload;
    return (uint32_t)D->nconsts++;
}

/* the function keeps a reference on every atom it names */
static JSAtom directAtom(DCtx *c, JSAtom atom)
{
    JSCodegen *D = c->D;
    if (jsExpandArray(c->context, &D->atoms, &D->atomsSize, D->natoms + 1)) {
        c->hard = true;
        directBail(c, "out of memory");
        return atom;
    }
    D->atoms[D->natoms++] = c->context->DupAtom(atom);
    return atom;
}

static void directLdkInt(DCtx *c, uint32_t destination, int32_t v)
{
    directK(c, IROp::ldk_any, destination, IR_NO_REG, directConst(c, ConstKind::value, irValue(IR_VAL_INT, (uint32_t)v)));
}

static void directLdkBool(DCtx *c, uint32_t destination, bool v)
{
    directK(c, IROp::ldk_any, destination, IR_NO_REG, directConst(c, ConstKind::value, irValue(IR_VAL_BOOL, v)));
}

static void directLdkConstantPool(DCtx *c, uint32_t destination, int index)
{
    directK(c, IROp::ldk_any, destination, IR_NO_REG, directConst(c, ConstKind::value, irValue(IR_VAL_CPOOL, (uint32_t)index)));
}

/* the run-time check of a value stored into a typed variable or returned
   from a typed function (same operations as the converter emits) */
static void directCheck(DCtx *c, uint32_t r, JSStaticType t)
{
    switch (t) {
    case JSStaticType::JS_TYPE_I32:
        directOperation(c, IROp::unbox_i32, D_TI(0), r);
        directOperation(c, IROp::box_i32, r, D_TI(0));
        break;
    case JSStaticType::JS_TYPE_F64:
        directOperation(c, IROp::unbox_f64, D_TF(0), r);
        directOperation(c, IROp::box_f64, r, D_TF(0));
        break;
    case JSStaticType::JS_TYPE_F64ARR: directOperation(c, IROp::chk_f64arr, r); break;
    case JSStaticType::JS_TYPE_I32ARR: directOperation(c, IROp::chk_i32arr, r); break;
    case JSStaticType::JS_TYPE_BOOL: directOperation(c, IROp::chk_bool, r); break;
    case JSStaticType::JS_TYPE_STRING: directOperation(c, IROp::chk_str, r); break;
    default: directOperation(c, IROp::chk_obj, r); break;
    }
}

/* result type of a binary operator on typed operands (the rules of the
   stack path analysis in types.cpp) */
static JSStaticType directBinres(IROp op, JSStaticType a, JSStaticType b)
{
    switch (op) {
    case IROp::add_any: case IROp::sub_any: case IROp::mul_any:
        if (a == JSStaticType::JS_TYPE_I32 && b == JSStaticType::JS_TYPE_I32) return JSStaticType::JS_TYPE_I32;
        /* fall through */
    case IROp::mod_any:
        if (tpIsInt(a) && tpIsInt(b)) return JSStaticType::JS_TYPE_INT;
        return (tpIsNumber(a) && tpIsNumber(b)) ? JSStaticType::JS_TYPE_F64 : JSStaticType::JS_TYPE_NONE;
    case IROp::div_any: case IROp::pow_any: case IROp::shr_any:
        return (tpIsNumber(a) && tpIsNumber(b)) ? JSStaticType::JS_TYPE_F64 : JSStaticType::JS_TYPE_NONE;
    case IROp::band_any: case IROp::bor_any: case IROp::bxor_any:
    case IROp::shl_any: case IROp::sar_any:
        return (tpIsNumber(a) && tpIsNumber(b)) ? JSStaticType::JS_TYPE_I32 : JSStaticType::JS_TYPE_NONE;
    default:
        return JSStaticType::JS_TYPE_NONE;
    }
}

/* l = l op r. i32 + i32, i32 - i32 and i32 * i32 wrap around */
static JSStaticType directBinval(DCtx *c, IROp op, uint32_t l, uint32_t r, JSStaticType tl, JSStaticType tr)
{
    JSStaticType result = c->types ? directBinres(op, tl, tr) : JSStaticType::JS_TYPE_NONE;
    if (result == JSStaticType::JS_TYPE_I32 && (op == IROp::add_any || op == IROp::sub_any || op == IROp::mul_any)) {
        directOperation(c, IROp::unbox_i32, D_TI(0), l);
        directOperation(c, IROp::unbox_i32, D_TI(1), r);
        directOperation(c, op == IROp::add_any ? IROp::add_i32 : op == IROp::sub_any ? IROp::sub_i32 : IROp::mul_i32,
             D_TI(2), D_TI(0), D_TI(1));
        directOperation(c, IROp::box_i32, l, D_TI(2));
    } else {
        directOperation(c, op, l, l, r);
    }
    return result;
}

/* declared type of a name as the resolver will find it, from the variables
   known at the end of the function body */
static JSStaticType directVariableType(DCtx *c, JSAtom atom, int scope, const JSVarDef **pvd)
{
    JSFunctionDef *functionDefinition = c->functionDefinition;
    int index;
    *pvd = NULL;
    if (!c->types || scope < 0 || scope >= functionDefinition->scopeCount)
        return JSStaticType::JS_TYPE_NONE;
    for (index = functionDefinition->scopes[scope].first; index >= 0;) {
        const JSVarDef *variableDefinition = &functionDefinition->variables[index];
        if (variableDefinition->var_name == atom) {
            *pvd = variableDefinition;
            return variableDefinition->var_type;
        }
        index = variableDefinition->scopeNext;
    }
    if (index != ARG_SCOPE_END) {
        int v = findVariable(c->context, functionDefinition, atom);
        if (v >= 0) {
            const JSVarDef *variableDefinition = (v & ARGUMENT_VAR_OFFSET) ? &functionDefinition->arguments[v - ARGUMENT_VAR_OFFSET] : &functionDefinition->variables[v];
            *pvd = variableDefinition;
            return variableDefinition->var_type;
        }
    }
    return JSStaticType::JS_TYPE_NONE;
}

enum { DR_NONE, DR_LOC, DR_LOC_CHECK, DR_ARG, DR_CV, DR_GLOBAL, DR_CV_CHECK };

/* the typed signature of the function declaration a call target names, as the resolver will find it */
static uint64_t directCalleeSignature(DCtx *c, JSAtom atom)
{
    JSFunctionDef *functionDefinition = c->functionDefinition, *pf, *root;
    const JSVarDef *variableDefinition;
    if (!c->types)
        return 0;
    directVariableType(c, atom, c->currentScope, &variableDefinition);
    if (variableDefinition)
        return variableDefinition->sig && variableDefinition->is_const ? variableDefinition->sig : 0;
    for (pf = functionDefinition->parent; pf; pf = pf->parent) {
        int v = findVariable(c->context, pf, atom);
        if (v >= 0) {
            if (v & ARGUMENT_VAR_OFFSET)
                return 0;
            return pf->variables[v].sig && pf->variables[v].is_const ? pf->variables[v].sig : 0;
        }
    }
    root = functionDefinition;
    while (root->parent)
        root = root->parent;
    for (int i = 0; i < root->gsigCount; i++)
        if (root->gsigName[i] == atom)
            return root->gsig[i];
    return 0;
}

/* the same signature from the variable the resolver chose: kind and idx as decoded */
static uint64_t directActualSignature(JSFunctionDef *functionDefinition, int kind, int index)
{
    if (!(functionDefinition->jsMode & JS_MODE_TYPES))
        return 0;
    if (kind == DR_LOC || kind == DR_LOC_CHECK)
        return index < functionDefinition->variableCount && functionDefinition->variables[index].sig && functionDefinition->variables[index].is_const ? functionDefinition->variables[index].sig : 0;
    if (kind == DR_CV || kind == DR_CV_CHECK) {
        for (int depth = 0; depth < 64; depth++) {
            const JSClosureVar *closureVariableEntry;
            if (index < 0 || index >= functionDefinition->closureVariableCount || !functionDefinition->parent)
                return 0;
            closureVariableEntry = &functionDefinition->closureVariable[index];
            if (closureVariableEntry->closureType == JSClosureTypeEnum::JS_CLOSURE_REF) {
                index = closureVariableEntry->variableIndex;
                functionDefinition = functionDefinition->parent;
                continue;
            }
            if (closureVariableEntry->closureType != JSClosureTypeEnum::JS_CLOSURE_LOCAL)
                return 0;
            functionDefinition = functionDefinition->parent;
            if (closureVariableEntry->variableIndex >= functionDefinition->variableCount || !(functionDefinition->jsMode & JS_MODE_TYPES))
                return 0;
            return functionDefinition->variables[closureVariableEntry->variableIndex].sig && functionDefinition->variables[closureVariableEntry->variableIndex].is_const ? functionDefinition->variables[closureVariableEntry->variableIndex].sig : 0;
        }
        return 0;
    }
    if (kind == DR_GLOBAL) {
        JSAtom name;
        if (index < 0 || index >= functionDefinition->closureVariableCount)
            return 0;
        name = functionDefinition->closureVariable[index].var_name;
        for (int depth = 0; depth < 64; depth++) {
            const JSClosureVar *closureVariableEntry;
            if (index < 0 || index >= functionDefinition->closureVariableCount)
                return 0;
            closureVariableEntry = &functionDefinition->closureVariable[index];
            if (closureVariableEntry->closureType == JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF && functionDefinition->parent) {
                index = closureVariableEntry->variableIndex;
                functionDefinition = functionDefinition->parent;
                continue;
            }
            if (closureVariableEntry->closureType != JSClosureTypeEnum::JS_CLOSURE_GLOBAL &&
                closureVariableEntry->closureType != JSClosureTypeEnum::JS_CLOSURE_GLOBAL_DECL)
                return 0;
            break;
        }
        if (functionDefinition->parent || !(functionDefinition->jsMode & JS_MODE_TYPES))
            return 0;
        for (int i = 0; i < functionDefinition->gsigCount; i++)
            if (functionDefinition->gsigName[i] == name)
                return functionDefinition->gsig[i];
    }
    return 0;
}

static void directVget(DCtx *c, uint32_t destination, JSAtom atom, int mode)
{
    DInst *in = directNew(c, 0, DK_VGET);
    in->a = destination; in->imm = (int32_t)atom; in->b = (uint32_t)c->currentScope; in->c = (uint32_t)mode;
}

/* a static type error: the same SyntaxError the stack checker reports */
static bool directTypeErrorAssign(DCtx *c, JSAtom var, bool isReturnValue)
{
    JSFunctionDef *functionDefinition = c->functionDefinition;
    char fbuf[ATOM_GET_STR_BUF_SIZE], vbuf[ATOM_GET_STR_BUF_SIZE];
    const char *fname = functionDefinition->func_name == JS_ATOM_NULL ? "<anonymous>" : JS_AtomGetStr(c->context, fbuf, sizeof(fbuf), functionDefinition->func_name);
    const char *vname = isReturnValue || var == JS_ATOM_NULL ? "" : JS_AtomGetStr(c->context, vbuf, sizeof(vbuf), var);
    const uint8_t *p = c->position > 0 ? c->s->buf_start + (c->position - 1) : c->s->token.pointer;
    c->hard = true;
    return jsParseErrorPosition(c->s, p, "type error in '%s': cannot assign an f64 to the i32 %s%s%s (use | 0 to convert)",
                              fname, isReturnValue ? "return value" : "variable", vname[0] ? " " : "", vname) != 0 && false;
}

static void directVput(DCtx *c, uint32_t source, JSAtom atom, int mode)
{
    if (c->types && !c->hard && source < 256 && c->ety[source] == JSStaticType::JS_TYPE_F64) {
        const JSVarDef *variableDefinition;
        if (directVariableType(c, atom, c->currentScope, &variableDefinition) == JSStaticType::JS_TYPE_I32) {
            directTypeErrorAssign(c, atom, false);
            return;
        }
    }
    DInst *in = directNew(c, 0, DK_VPUT);
    in->a = source; in->imm = (int32_t)atom; in->b = (uint32_t)c->currentScope; in->c = (uint32_t)mode;
}

/* does a store to name have to be mirrored onto the namespace object (see js_namespace_mirror)? */
static JSAtom directNanosecondsMirrorArgument(DCtx *c, JSAtom name)
{
    if (!(c->functionDefinition->jsMode & JS_MODE_TYPES))
        return JS_ATOM_NULL;
    JSFunctionDef *f, *ns = NULL;
    int i, n = 0;
    for (f = c->functionDefinition; f; f = f->parent) {
        if (f->is_namespace) { ns = f; break; }
        for (i = 0; i < f->variableCount; i++)
            if (f->variables[i].var_name == name) return JS_ATOM_NULL;
        for (i = 0; i < f->arg_count; i++)
            if (f->arguments[i].var_name == name) return JS_ATOM_NULL;
    }
    if (!ns || ns->arg_count < 1)
        return JS_ATOM_NULL;
    for (i = 0; i < ns->variableCount; i++)
        if (ns->variables[i].var_name == name) {
            n++;
            if (!ns->variables[i].isNanosecondsExport) return JS_ATOM_NULL;
        }
    return n == 1 ? ns->arguments[0].var_name : JS_ATOM_NULL;
}

static void directNanosecondsMirror(DCtx *c, JSAtom name, int d)
{
    JSAtom nsarg = directNanosecondsMirrorArgument(c, name);
    if (nsarg == JS_ATOM_NULL)
        return;
    directAtom(c, nsarg);
    directVget(c, directTemporary(c, d), nsarg, 0);
    c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
    directVget(c, directTemporary(c, d + 1), name, 0);
    c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
    directAtom(c, name);
    directK(c, IROp::setf_any, directTemporary(c, d), directTemporary(c, d + 1), directConst(c, ConstKind::atom, name));
}

static void directScopeEnter(DCtx *c, int scope)
{
    DInst *in = directNew(c, 0, DK_SCOPE);
    in->imm = scope;
}

static bool directExpression(DCtx *c, int d);
static bool directSpreadRest(DCtx *c, int d0, int first, uint32_t n, int close);
static bool directSpreadLoop(DCtx *c, int d0, int close);
static bool directAssign(DCtx *c, int d);
static bool directSuspendReturn(DCtx *c, uint32_t t);
static bool directPat(DCtx *c, int d, int mode);
static DInst *directCut(DCtx *c, int i0, int *pn);
static bool directPaste(DCtx *c, DInst *block, int n);
static DInst *directLastGetidx(DCtx *c, int d);
static DInst *directGetidxRmw(DCtx *c, int d);

static void directPushLoop(DCtx *c, uint32_t brk, uint32_t cont)
{
    DLoop *l = &c->loops[c->nloops++];
    l->brk = brk; l->cont = cont;
    l->name = c->pendingLabel;
    l->block = false;
    l->tdepth = l->ctdepth = c->tdepth; l->fin = c->fin; l->scope = c->currentScope;
    c->pendingLabel = JS_ATOM_NULL;
}

/* close the async iterator in temp I: call return() unless the iterator is finished or has none, and
   await the result. The temps I + 1 and I + 2 are free by then. */
static void directAsyncClose(DCtx *c, int I)
{
    uint32_t it = directTemporary(c, I), r = directTemporary(c, I + 1), m = directTemporary(c, I + 2);
    uint32_t lskip = directLabel(c);
    directOperation(c, IROp::ld_undef, r);
    directOperation(c, IROp::seq_any, D_BT, it, r);
    directJump(c, IROp::jtrue_boolean, D_BT, lskip);
    directImm(c, IROp::itercall_any, r, it, 2);
    directJump(c, IROp::jtrue_any, m, lskip);
    directImm(c, IROp::susp, r, IR_NO_REG, 0);
    directOperation(c, IROp::recv_any, r);
    directBind(c, lskip);
}

/* leave the exception handlers down to the given depth, closing the iterators of the for-of loops left */
static void directUnwind(DCtx *c, int depth)
{
    for (int lvl = c->tdepth; lvl > depth; lvl--) {
        directOperation(c, IROp::endtry, IR_NO_REG);
        for (int i = c->nits - 1; i >= 0; i--)
            if (c->its[i].level == lvl) {
                if (c->its[i].isAsync)
                    directAsyncClose(c, c->its[i].reg);
                else
                    directOperation(c, IROp::iterclose, directTemporary(c, c->its[i].reg));
            }
    }
}
/* in a for head that starts with an expression: 1 if it is followed by 'in' and 2 by 'of' (at the top level),
   0 otherwise. The position is restored to hp. */
static int directForHeadKind(DCtx *c, const JSParsePos *hp)
{
    JSParseState *s = c->s;
    int depth = 0, result = 0;
    for (int n = 0; n < 400; n++) {
        int t = s->token.value;
        if (t == TOK_EOF)
            break;
        if (t == '(' || t == '[' || t == '{') {
            depth++;
        } else if (t == ')' || t == ']' || t == '}') {
            if (--depth < 0)
                break;
        } else if (depth == 0) {
            if (t == ';')
                break;
            if (t == TOK_IN) { result = 1; break; }
            if (tokenIsPseudoKeyword(s, JS_ATOM_of)) { result = 2; break; }
        }
        if (nextToken(s))
            break;
    }
    if (jsParseSeekToken(s, hp))
        c->hard = true;
    return result;
}
/* the first 'in' outside brackets, from the current token; the position is restored */
static const uint8_t *directFindIn(DCtx *c)
{
    JSParseState *s = c->s;
    JSParsePos position;
    int depth = 0;
    const uint8_t *r = NULL;
    jsParseGetPosition(s, &position);
    for (int n = 0; n < 2000; n++) {
        int t = s->token.value;
        if (t == TOK_EOF) break;
        if (t == '(' || t == '[' || t == '{') depth++;
        else if (t == ')' || t == ']' || t == '}') { if (--depth < 0) break; }
        else if (depth == 0 && (t == ';' || t == ',')) break;
        else if (depth == 0 && t == TOK_IN) { r = s->token.pointer; break; }
        if (nextToken(s)) break;
    }
    if (jsParseSeekToken(s, &position)) c->hard = true;
    return r;
}
/* 'using' starts a declaration in a for head: 'using x', or 'using of =' (but 'using of of' is an identifier) */
static bool directUsingHead(DCtx *c, bool await_)
{
    JSParseState *s = c->s;
    JSParsePos position;
    int nt;
    bool t2;
    if (!tokenIsPseudoKeyword(s, JS_ATOM_using))
        return false;
    nt = peekToken(s, FALSE);
    if (nt == TOK_IDENT)
        return true;
    if (nt != TOK_OF)
        return false;
    if (await_)
        return true;
    jsParseGetPosition(s, &position);
    if (nextToken(s) || nextToken(s)) { jsParseSeekToken(s, &position); c->hard = true; return false; }
    t2 = s->token.value == '=';
    if (jsParseSeekToken(s, &position)) c->hard = true;
    return t2;
}
/* after the current token: a call '(' or an optional call '?.(' */
static bool directCallFollows(JSParseState *s)
{
    const uint8_t *p = s->buf_ptr;
    while (p < s->buf_end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
        p++;
    if (p >= s->buf_end)
        return false;
    return *p == '(' || (p + 2 < s->buf_end && p[0] == '?' && p[1] == '.' && !(p[2] >= '0' && p[2] <= '9'));
}
static bool directStatement(DCtx *c);
static bool directSubtract(DCtx *c);
static bool directYieldStar(DCtx *c, int d);
static bool directClass(DCtx *c, int d, bool isExpression);
static bool directDecorators(DCtx *c, int d, JSAtom *list, int *n);

/* the next function defined in the source, in the order the stack parser created them */
static JSFunctionDef *directTakeChild(DCtx *c)
{
    JSFunctionDef *ch;
    if (c->child_it == &c->functionDefinition->childList)
        return NULL;
    ch = listEntry(c->child_it, JSFunctionDef, link);
    c->child_it = c->child_it->next;
    return ch;
}

/* the child function has been parsed by the stack path: continue after it */
static bool directSkipChild(DCtx *c, JSFunctionDef *ch)
{
    JSParsePos position;
    if (!ch->endPointer)
        return directBail(c, "function end unknown");
    position.pointer = ch->endPointer; position.gotLf = ch->endGotLf;
    if (jsParseSeekToken(c->s, &position)) {
        c->hard = true;
        return false;
    }
    return true;
}

/* a name read or written in the function: 'arguments' needs the arguments object, unless a parameter has that name */
static void directNoteName(DCtx *c, JSAtom atom)
{
    if (atom == JS_ATOM_arguments && c->functionDefinition->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW) {
        for (int i = 0; i < c->functionDefinition->arg_count; i++)
            if (c->functionDefinition->arguments[i].var_name == JS_ATOM_arguments)
                return;
        c->D->usesArguments = true;
    }
}

/* function expression or arrow function at the current token */
static bool directClosure(DCtx *c, int d)
{
    JSFunctionDef *ch = directTakeChild(c);
    if (!ch || ch->parentConstantPoolIndex < 0)
        return directBail(c, "missing function");
    if ((ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_EXPR &&
         ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW))
        return directBail(c, "unsupported function kind");
    directK(c, IROp::closure, directTemporary(c, d), IR_NO_REG, directConst(c, ConstKind::func, (uint64_t)ch->parentConstantPoolIndex));
    if (!directSkipChild(c, ch))
        return false;
    directSetty(c, d, JSStaticType::JS_TYPE_NONE);
    c->lv.kind = 0;
    c->lastKind = 0;
    c->anonClass = -1;
    c->anonAt = ch->func_name == JS_ATOM_NULL ? c->D->ninsts : -1;
    c->anonDirect = d;
    return true;
}

/* an anonymous function that is the whole value of a named binding takes its name */
static void directNameAnon(DCtx *c, int d, JSAtom name)
{
    if (c->anonAt == c->D->ninsts && c->anonDirect == d && c->anonClass >= 0) {
        /* the name is known to the class definition, before the static initializers run */
        uint32_t k = c->D->instructions[c->anonClass].k;
        c->D->consts[k].payload = (c->D->consts[k].payload & ~(uint64_t)0xffffffffu) | (uint64_t)directAtom(c, name);
    } else if (c->anonAt == c->D->ninsts && c->anonDirect == d)
        directK(c, IROp::setname_any, directTemporary(c, d), IR_NO_REG, directConst(c, ConstKind::atom, directAtom(c, name)));
}

#define D_TRY(x) do { if (!(x) || c->hard || c->why) return false; } while (0)

static void directSetLvalue(DCtx *c, int kind, int d)
{
    c->lv.kind = kind;
    c->lv.end = c->D->ninsts;
    c->lv.d = d;
    c->lv.position = c->position;
}

static void directCallTargetThrow(DCtx *c, uint32_t t)
{
    directK(c, IROp::throwerr, t, IR_NO_REG,
        directConst(c, ConstKind::atom, (uint64_t)JS_ATOM_NULL | ((uint64_t)JS_THROW_ERROR_INVALID_LVALUE_CALL << 32)));
}

static bool directLvalueValid(DCtx *c, int d)
{
    return c->lv.kind != 0 && c->lv.end == c->D->ninsts && c->lv.d == d;
}

static bool directExpect(DCtx *c, int token)
{
    if (c->s->token.value != token)
        return directBail(c, "unexpected token");
    return directNext(c);
}

static bool directSemi(DCtx *c)
{
    JSParseState *s = c->s;
    if (s->token.value == ';')
        return directNext(c);
    if (s->token.value == '}' || s->gotLf || s->token.value == TOK_EOF)
        return true;
    return directBail(c, "missing semicolon");
}

/* jump to label when the value in T(d) is falsy (or truthy). A comparison
   that has just been boxed jumps on its boolean directly. */
static void directConditionJump(DCtx *c, int d, bool ifTrue, uint32_t label, bool fuse = true)
{
    JSCodegen *D = c->D;
    uint32_t t = directTemporary(c, d);
    if (fuse && D->ninsts > 0 && D->ninsts != c->boundAt) {
        DInst *last = &D->instructions[D->ninsts - 1];
        if (last->kind == DK_PLAIN && last->op == (uint16_t)IROp::box_boolean &&
            last->a == t && last->b == D_BT) {
            D->ninsts--;
            directJump(c, ifTrue ? IROp::jtrue_boolean : IROp::jfalse_boolean, D_BT, label);
            return;
        }
    }
    directJump(c, ifTrue ? IROp::jtrue_any : IROp::jfalse_any, t, label);
}

static bool directArguments(DCtx *c, int d0, uint32_t *pargc, bool *spread = NULL);
static bool directTemplateArguments(DCtx *c, int base, uint32_t *argumentCount);

/* a property name taken from a string token */
static bool directStringAtom(DCtx *c, JSAtom *patom)
{
    JSAtom a = c->context->ValueToAtom(c->s->token.u.str.str);
    if (a == JS_ATOM_NULL) {
        c->hard = true;
        return directBail(c, "out of memory");
    }
    directAtom(c, a);
    c->context->FreeAtom(a);
    *patom = a;
    return true;
}

/* the function reads 'this' through a variable (arrow functions, derived constructors) */
static bool directThisVariable(DCtx *c)
{
    return (c->functionDefinition->isEval && c->functionDefinition->evalType == JS_EVAL_TYPE_DIRECT) || c->functionDefinition->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW ||
           c->functionDefinition->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR;
}

/* TypeScript parameter properties: this.x = x for each one (after the fields are defined) */
static void directParamProperties(DCtx *c, int d)
{
    JSFunctionDef *constructor = c->functionDefinition;
    while (constructor->parent && constructor->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW)
        constructor = constructor->parent;
    if (!constructor->hasParamProperties)
        return;
    for (int i = 0; i < constructor->arg_count; i++) {
        if (!constructor->arguments[i].isParamProperty)
            continue;
        JSAtom name = constructor->arguments[i].var_name;
        if (directThisVariable(c)) {
            directVget(c, directTemporary(c, d), JS_ATOM_this, 0);
            c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
        } else {
            directOperation(c, IROp::ldthis, directTemporary(c, d));
            c->D->usesThis = true;
        }
        {
            const JSVarDef *variableDefinition;
            JSStaticType vt = directVariableType(c, name, c->currentScope, &variableDefinition);
            directVget(c, directTemporary(c, d + 1), name, 0);
            c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)vt;
        }
        directAtom(c, name);
        directK(c, IROp::setf_any, directTemporary(c, d), directTemporary(c, d + 1), directConst(c, ConstKind::atom, name));
    }
}

/* call the class field initializer (if any) with the object in register obj */
static void directFieldInitialize(DCtx *c, uint32_t object, int d)
{
    uint32_t lskip = directLabel(c);
    directVget(c, directTemporary(c, d), JS_ATOM_class_fields_init, 0);
    c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
    directJump(c, IROp::jfalse_any, directTemporary(c, d), lskip);
    directCall(c, IROp::callm, directTemporary(c, d), directTemporary(c, d), object, directTemporary(c, d + 1), 0);
    directBind(c, lskip);
}

static bool directPrimary(DCtx *c, int d)
{
    JSParseState *s = c->s;
    uint32_t t = directTemporary(c, d);

    c->lv.kind = 0;
    c->lastKind = 0;
    directHere(c);
    directSetty(c, d, JSStaticType::JS_TYPE_NONE);
    switch (s->token.value) {
    case TOK_NUMBER: {
        JSValue v = s->token.u.number.value;
        if (v.tag() == JS_TAG_INT) {
            directLdkInt(c, t, v.as_int());
            c->litK = c->D->instructions[c->D->ninsts - 1].k;
            directSetty(c, d, JSStaticType::JS_TYPE_I32);
        } else if (JS_TAG_IS_FLOAT64(v.tag())) {
            directSetty(c, d, JSStaticType::JS_TYPE_F64);
            int index = constantPoolAdd(s, v);
            if (index < 0) {
                c->hard = true;
                return directBail(c, "out of memory");
            }
            directLdkConstantPool(c, t, index);
        } else if (v.tag() == JS_TAG_BIG_INT || v.tag() == JS_TAG_SHORT_BIG_INT) {
            int index = constantPoolAdd(s, c->context->DupValue(v));
            if (index < 0) {
                c->hard = true;
                return directBail(c, "out of memory");
            }
            directLdkConstantPool(c, t, index);
        } else {
            return directBail(c, "unsupported number literal");
        }
        return directNext(c);
    }
    case TOK_STRING: {
        int index = constantPoolAdd(s, c->context->DupValue(s->token.u.str.str));
        if (index < 0) {
            c->hard = true;
            return directBail(c, "out of memory");
        }
        directLdkConstantPool(c, t, index);
        return directNext(c);
    }
    case TOK_TEMPLATE: {
        /* an untagged template literal: the parts are added up as strings */
        int n = 0;
        while (s->token.value == TOK_TEMPLATE) {
            const uint8_t *p = s->token.pointer + 1;
            JSToken cooked = s->token;
            bool last;
            c->context->FreeValue(s->token.u.str.str);
            s->token.u.str.str = JS_UNDEFINED;
            if (jsParseString(s, '`', TRUE, p, &cooked, &p)) {
                c->hard = true;
                return directBail(c, "template string");
            }
            last = s->token.u.str.sep == '`';
            if (JS_VALUE_GET_STRING(cooked.u.str.str)->length != 0 || n == 0) {
                int index = constantPoolAdd(s, c->context->DupValue(cooked.u.str.str));
                if (index < 0) {
                    c->context->FreeValue(cooked.u.str.str);
                    c->hard = true;
                    return directBail(c, "out of memory");
                }
                if (n == 0) {
                    directLdkConstantPool(c, t, index);
                } else {
                    directLdkConstantPool(c, directTemporary(c, d + 1), index);
                    directOperation(c, IROp::add_any, t, t, directTemporary(c, d + 1));
                }
                n++;
            }
            c->context->FreeValue(cooked.u.str.str);
            if (last)
                break;
            if (!directNext(c) || !directExpression(c, d + 1))
                return false;
            directOperation(c, IROp::tostr_any, directTemporary(c, d + 1), directTemporary(c, d + 1));
            directOperation(c, IROp::add_any, t, t, directTemporary(c, d + 1));
            n++;
            if (s->token.value != '}')
                return directBail(c, "template expression");
            freeToken(s, &s->token);
            s->gotLf = FALSE;
            if (jsParseTemplatePart(s, s->buf_ptr)) {
                c->hard = true;
                return directBail(c, "template part");
            }
        }
        if (s->token.value != TOK_TEMPLATE)
            return directBail(c, "template end");
        return directNext(c);
    }
    case TOK_DIV_ASSIGN: case '/': {
        int ib, inlineCache;
        JSValue re;
        if (!c->context->compileRegexp)
            return directBail(c, "regexp unsupported");
        if (s->token.value == TOK_DIV_ASSIGN)
            s->buf_ptr -= 2;
        else
            s->buf_ptr--;
        if (jsParseRegexp(s)) {
            c->hard = true;
            return directBail(c, "regexp token");
        }
        re = c->context->compileRegexp(c->context, s->token.u.regexp.body, s->token.u.regexp.flags);
        if (JS_IsException(re)) {
            c->hard = true;
            return directBail(c, "regexp compile");
        }
        ib = constantPoolAdd(s, c->context->DupValue(s->token.u.regexp.body));
        inlineCache = constantPoolAdd(s, re);
        if (ib < 0 || inlineCache < 0) {
            c->hard = true;
            return directBail(c, "out of memory");
        }
        directLdkConstantPool(c, t, ib);
        directLdkConstantPool(c, directTemporary(c, d + 1), inlineCache);
        directOperation(c, IROp::regexp_any, t, t, directTemporary(c, d + 1));
        return directNext(c);
    }
    case TOK_FUNCTION:
        return directClosure(c, d) && !c->why && !c->hard;
    case TOK_TRUE: case TOK_FALSE:
        directK(c, IROp::ldk_any, t, IR_NO_REG,
            directConst(c, ConstKind::value, irValue(IR_VAL_BOOL, s->token.value == TOK_TRUE)));
        return directNext(c);
    case TOK_NULL:
        directOperation(c, IROp::ld_null_any, t);
        return directNext(c);
    case TOK_IDENT: {
        JSAtom atom = s->token.u.identifier.atom;
        if (s->token.u.identifier.isReserved)
            return directBail(c, "reserved identifier");
        if (atom == JS_ATOM_async && tokenIsPseudoKeyword(s, JS_ATOM_async) && peekToken(s, TRUE) == TOK_FUNCTION) {
            /* async function expression */
            D_TRY(directNext(c));
            return directClosure(c, d) && !c->why && !c->hard;
        }
        if (atom == JS_ATOM_arguments && c->functionDefinition->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW)
            directNoteName(c, atom);
        else if (c->functionDefinition->isFunctionExpression && atom == c->functionDefinition->func_name)
            c->D->usesFuncname = true;
        directAtom(c, atom);
        if (!directNext(c))
            return false;
        if (s->token.value == TOK_ARROW)
            return directBail(c, "arrow function");
        {
            const JSVarDef *variableDefinition;
            JSStaticType vt = directVariableType(c, atom, c->currentScope, &variableDefinition);
            directVget(c, t, atom, 0);
            c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)vt; /* the type the resolver must confirm */
            directSetty(c, d, vt);
        }
        directSetLvalue(c, 1, d);
        return true;
    }
    case '(':
        if (!directNext(c))
            return false;
        c->parenN0 = c->D->ninsts;
        D_TRY(directExpression(c, d));
        {
            int lk = c->lastKind;
            int lvk = c->lv.kind;
            int n1 = c->D->ninsts;
            D_TRY(directExpect(c, ')'));
            c->lastKind = 0;
            if (c->expressionComma)
                c->anonAt = -1; /* (0, function () {}) is not an anonymous function definition */
            if (lk && !c->expressionComma && (s->token.value == '(' || s->token.value == ')' || s->token.value == TOK_QUESTION_MARK_DOT) &&
                c->D->ninsts == c->lastEnd)
                c->lastKind = lk; /* (a.b)(x) keeps the this value */
            if (lvk == 1 && n1 - c->parenN0 == 1)
                c->parenLvalueEnd = (uint32_t)c->D->ninsts;
            if (lvk != 1 || n1 - c->parenN0 != 1)
                c->parenEnd = c->D->ninsts; /* a value, not a reference: (0, eval)(x) is an indirect eval */
            if (c->chainEndAt == (uint32_t)n1 && c->chainKind == 4 && (s->token.value == '(' || s->token.value == TOK_QUESTION_MARK_DOT)) {
                c->lastKind = 4;
                c->lastEnd = c->D->ninsts;
            }
            if (c->lastKind == 0 && ((lk && !c->expressionComma) || (c->chainEndAt == (uint32_t)n1 && c->chainKind)) && (s->token.value == '(' || s->token.value == TOK_QUESTION_MARK_DOT))
                return directBail(c, "parenthesized callee");
        }
        return true;
    case TOK_SUPER: {
        if (!directNext(c))
            return false;
        if (s->token.value == '(') {
            uint32_t argumentCount = 0;
            bool spread = false;
            if (!c->functionDefinition->superCallAllowed)
                return directBail(c, "super call outside a derived constructor");
            D_TRY(directNext(c));
            directVget(c, t, JS_ATOM_this_active_func, 0);
            c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
            directOperation(c, IROp::getsuper_any, t, t);
            directVget(c, directTemporary(c, d + 1), JS_ATOM_new_target, 0);
            c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
            D_TRY(directArguments(c, d + 2, &argumentCount, &spread));
            if (spread)
                directImm(c, IROp::applyfn, t, t, 1);
            else
                directCall(c, IROp::callnewt, t, t, directTemporary(c, d + 1), directTemporary(c, d + 2), argumentCount);
            directVput(c, t, JS_ATOM_this, 1);
            directFieldInitialize(c, t, d + 1);
            directParamProperties(c, d + 1);
            directSetty(c, d, JSStaticType::JS_TYPE_NONE);
            c->lv.kind = 0; c->lastKind = 0;
            c->D->usesSuperctor = true;
            return true;
        }
        if (s->token.value != '.' && s->token.value != '[')
            return directBail(c, "invalid super");
        if (!c->functionDefinition->superAllowed)
            return directBail(c, "super outside a method");
        if (directThisVariable(c)) {
            directVget(c, t, JS_ATOM_this, 0);
            c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
        } else {
            directOperation(c, IROp::ldthis, t);
            c->D->usesThis = true;
        }
        if (c->functionDefinition->hasThisBinding && c->functionDefinition->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW && !c->functionDefinition->isEval)
            c->D->usesHome = true; /* an arrow function finds the home object through its closure */
        directVget(c, directTemporary(c, d + 1), JS_ATOM_home_object, 0);
        c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
        directOperation(c, IROp::getsuper_any, directTemporary(c, d + 1), directTemporary(c, d + 1));
        if (s->token.value == '.') {
            JSValue kv;
            int index;
            D_TRY(directNext(c));
            if (!tokenIsIdentifier(s->token.value))
                return directBail(c, "unsupported member name");
            kv = c->context->AtomToString(s->token.u.identifier.atom);
            if (JS_IsException(kv)) { c->hard = true; return directBail(c, "out of memory"); }
            index = constantPoolAdd(s, kv);
            if (index < 0) { c->hard = true; return directBail(c, "out of memory"); }
            directLdkConstantPool(c, directTemporary(c, d + 2), index);
            D_TRY(directNext(c));
        } else {
            D_TRY(directNext(c));
            D_TRY(directExpression(c, d + 2));
            D_TRY(directExpect(c, ']'));
        }
        directOperation(c, IROp::getsuperval_any, t, t);
        directSetty(c, d, JSStaticType::JS_TYPE_NONE);
        directSetLvalue(c, 5, d);
        c->lastKind = 1;
        c->lastEnd = c->D->ninsts;
        return true;
    }
    case TOK_IMPORT:
        D_TRY(directNext(c));
        if (s->token.value == '.') {
            D_TRY(directNext(c));
            if (!tokenIsPseudoKeyword(s, JS_ATOM_meta) || !s->isModule)
                return directBail(c, "import.meta");
            D_TRY(directNext(c));
            directImm(c, IROp::special_any, t, IR_NO_REG, (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_IMPORT_META);
        } else {
            D_TRY(directExpect(c, '('));
            D_TRY(directAssign(c, d));
            if (s->token.value == ',') {
                D_TRY(directNext(c));
                if (s->token.value != ')') {
                    D_TRY(directAssign(c, d + 1));
                    if (s->token.value == ',')
                        D_TRY(directNext(c));
                } else {
                    directOperation(c, IROp::ld_undef, directTemporary(c, d + 1));
                }
            } else {
                directOperation(c, IROp::ld_undef, directTemporary(c, d + 1));
            }
            D_TRY(directExpect(c, ')'));
            directOperation(c, IROp::import_any, t, t, directTemporary(c, d + 1));
        }
        directSetty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->lastKind = 0;
        return true;
    case TOK_THIS:
        if (!directNext(c))
            return false;
        if (directThisVariable(c)) {
            directVget(c, t, JS_ATOM_this, 0);
            c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
            return true;
        }
        directOperation(c, IROp::ldthis, t);
        c->D->usesThis = true;
        return true;
    case TOK_NEW: {
        uint32_t argumentCount = 0;
        bool spread = false;
        if (!directNext(c))
            return false;
        if (s->token.value == '.') {
            D_TRY(directNext(c));
            if (s->token.value != TOK_IDENT || s->token.u.identifier.atom != JS_ATOM_target)
                return directBail(c, "unsupported new");
            D_TRY(directNext(c));
            c->D->usesNewtarget = true;
            directVget(c, t, JS_ATOM_new_target, 0);
            c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
            directSetLvalue(c, 1, d);
            return true;
        }
        D_TRY(directPrimary(c, d)); /* any primary expression, including function, class and new */
        bool nprop = false;
        for (;;) {
            if (s->token.value == TOK_TEMPLATE) {
                /* new tag`x`(...): the tagged template is the constructor expression */
                uint32_t targc = 0;
                DInst *lastn = c->D->ninsts > 0 ? &c->D->instructions[c->D->ninsts - 1] : NULL;
                if (nprop && lastn && lastn->kind == DK_PLAIN && lastn->a == t) {
                    lastn->a = directTemporary(c, d + 1);
                    D_TRY(directTemplateArguments(c, d + 2, &targc));
                    directCall(c, IROp::callm, t, directTemporary(c, d + 1), t, directTemporary(c, d + 2), targc);
                } else {
                    D_TRY(directTemplateArguments(c, d + 1, &targc));
                    directCall(c, IROp::call, t, t, IR_NO_REG, directTemporary(c, d + 1), targc);
                }
                nprop = false;
                continue;
            }
            if (s->token.value == '.') {
                JSAtom atom;
                nprop = true;
                D_TRY(directNext(c));
                if (!tokenIsIdentifier(s->token.value))
                    return directBail(c, "unsupported member name");
                atom = directAtom(c, s->token.u.identifier.atom);
                D_TRY(directNext(c));
                directK(c, IROp::getf_any, t, t, directConst(c, ConstKind::atom, atom));
            } else if (s->token.value == '[') {
                nprop = true;
                D_TRY(directNext(c));
                D_TRY(directExpression(c, d + 1));
                D_TRY(directExpect(c, ']'));
                directOperation(c, IROp::getidx_any, t, t, directTemporary(c, d + 1));
            } else {
                break;
            }
        }
        if (s->token.value == '<' && c->types && !s->gotLf) {
            /* explicit type arguments of new: erased */
            int r = jsIsTypeCall(s);
            if (r < 0 || (r && jsSkipTypeArguments(s, 0))) { c->hard = true; return directBail(c, "lexer error"); }
        }
        if (s->token.value == '(') {
            D_TRY(directNext(c));
            D_TRY(directArguments(c, d + 2, &argumentCount, &spread));
        }
        directOperation(c, IROp::mov_any, directTemporary(c, d + 1), t); /* new.target */
        if (spread)
            directImm(c, IROp::applyfn, t, t, 1);
        else
            directCall(c, IROp::callnewt, t, t, directTemporary(c, d + 1), directTemporary(c, d + 2), argumentCount);
        c->lv.kind = 0;
        c->lastKind = 0;
        directSetty(c, d, JSStaticType::JS_TYPE_NONE);
        return !c->why && !c->hard;
    }
    case '[': {
        uint32_t n = 0, hidx = 0;
        bool tail = false, lastHole = false;
        D_TRY(directNext(c));
        while (s->token.value != ']') {
            if (s->token.value == TOK_ELLIPSIS) {
                if (tail) {
                    /* the next element goes after the holes */
                    directLdkInt(c, directTemporary(c, d + 1), (int32_t)hidx);
                    D_TRY(directSpreadLoop(c, d, ']'));
                } else {
                    D_TRY(directSpreadRest(c, d, d + 1, n, ']'));
                }
                D_TRY(directNext(c));
                c->lv.kind = 0;
                c->lastKind = 0;
                return !c->why && !c->hard;
            }
            if (s->token.value == ',') {
                if (!tail) {
                    /* the elements before the first hole */
                    directCall(c, IROp::arrayfrom, t, t, IR_NO_REG, directTemporary(c, d + 1), n);
                    tail = true;
                    hidx = n;
                }
                hidx++;
                lastHole = true;
                D_TRY(directNext(c));
                continue;
            }
            if (!tail && n >= 32) {
                /* a long list: the next elements are defined one at a time */
                directCall(c, IROp::arrayfrom, t, t, IR_NO_REG, directTemporary(c, d + 1), n);
                tail = true;
                hidx = n;
            }
            if (tail) {
                D_TRY(directAssign(c, d + 1));
                directLdkInt(c, directTemporary(c, d + 2), (int32_t)hidx);
                directOperation(c, IROp::defidx_any, t, directTemporary(c, d + 2), directTemporary(c, d + 1));
                hidx++;
                lastHole = false;
            } else {
                D_TRY(directAssign(c, d + 1 + (int)n));
                n++;
            }
            if (s->token.value == ',') {
                D_TRY(directNext(c));
            } else if (s->token.value != ']') {
                return directBail(c, "bad array literal");
            }
        }
        D_TRY(directNext(c));
        if (!tail) {
            directCall(c, IROp::arrayfrom, t, t, IR_NO_REG, directTemporary(c, d + 1), n);
        } else if (lastHole) {
            directLdkInt(c, directTemporary(c, d + 1), (int32_t)hidx);
            directK(c, IROp::setf_any, t, directTemporary(c, d + 1), directConst(c, ConstKind::atom, directAtom(c, JS_ATOM_length)));
        }
        c->lv.kind = 0;
        c->lastKind = 0;
        directSetty(c, d, JSStaticType::JS_TYPE_NONE);
        return !c->why && !c->hard;
    }
    case '{': {
        D_TRY(directNext(c));
        directOperation(c, IROp::new_object, t);
        while (s->token.value != '}') {
            JSAtom key = JS_ATOM_NULL;
            bool shorthandOk = false, computed = false, keyed = false;
            int mkind = 0; /* 1 method, 2 getter, 3 setter */
            if (s->token.value == TOK_ELLIPSIS) {
                D_TRY(directNext(c));
                D_TRY(directAssign(c, d + 1));
                directOperation(c, IROp::copydata_any, t, directTemporary(c, d + 1));
                goto next_member;
            }
            if (s->token.value == '*') {
                D_TRY(directNext(c));
                mkind = 1;
            } else if (s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved &&
                (s->token.u.identifier.atom == JS_ATOM_get || s->token.u.identifier.atom == JS_ATOM_set ||
                 s->token.u.identifier.atom == JS_ATOM_async)) {
                int nt = peekToken(s, FALSE);
                if (!(nt == '(' || nt == ',' || nt == ':' || nt == '}' || nt == '=')) {
                    if (s->token.u.identifier.atom == JS_ATOM_async) {
                        D_TRY(directNext(c));
                        if (s->gotLf)
                            return directBail(c, "async line break");
                        mkind = 1;
                        if (s->token.value == '*')
                            D_TRY(directNext(c));
                    } else {
                        mkind = s->token.u.identifier.atom == JS_ATOM_get ? 2 : 3;
                        D_TRY(directNext(c));
                    }
                }
            }
            if (s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved) {
                key = directAtom(c, s->token.u.identifier.atom);
                shorthandOk = mkind == 0;
            } else if (tokenIsIdentifier(s->token.value)) {
                key = directAtom(c, s->token.u.identifier.atom); /* a keyword or reserved word */
            } else if (s->token.value == TOK_STRING) {
                if (!directStringAtom(c, &key))
                    return false;
            } else if (s->token.value == TOK_NUMBER) {
                JSValue v = s->token.u.number.value;
                keyed = true;
                if (v.tag() == JS_TAG_INT) {
                    directLdkInt(c, directTemporary(c, d + 1), v.as_int());
                } else if (JS_TAG_IS_FLOAT64(v.tag())) {
                    int index = constantPoolAdd(s, v);
                    if (index < 0) {
                        c->hard = true;
                        return directBail(c, "out of memory");
                    }
                    directLdkConstantPool(c, directTemporary(c, d + 1), index);
                } else if (v.tag() == JS_TAG_BIG_INT || v.tag() == JS_TAG_SHORT_BIG_INT) {
                    int index = constantPoolAdd(s, c->context->DupValue(v));
                    if (index < 0) {
                        c->hard = true;
                        return directBail(c, "out of memory");
                    }
                    directLdkConstantPool(c, directTemporary(c, d + 1), index);
                } else {
                    return directBail(c, "unsupported property name");
                }
            } else if (s->token.value == '[') {
                D_TRY(directNext(c));
                D_TRY(directAssign(c, d + 1));
                if (s->token.value != ']')
                    return directBail(c, "bad computed key");
                computed = true;
                keyed = true;
                directOperation(c, IROp::tokey_any, directTemporary(c, d + 1), directTemporary(c, d + 1), t); /* before the value is evaluated */
            } else {
                return directBail(c, "unsupported property name");
            }
            D_TRY(directNext(c));
            if (c->types && s->token.value == '<') {
                /* type parameters of a method: erased */
                if (jsSkipTypeParams(s)) { c->hard = true; return directBail(c, "lexer error"); }
            }
            if (mkind != 0 || s->token.value == '(') {
                JSFunctionDef *ch;
                if (s->token.value != '(')
                    return directBail(c, "unsupported property");
                if (!keyed && key != JS_ATOM_NULL) {
                    /* the key as a string value, for the operations taking a key register */
                    JSValue kv = c->context->AtomToString(key);
                    int index;
                    if (JS_IsException(kv)) {
                        c->hard = true;
                        return directBail(c, "out of memory");
                    }
                    index = constantPoolAdd(s, kv);
                    if (index < 0) {
                        c->hard = true;
                        return directBail(c, "out of memory");
                    }
                    directLdkConstantPool(c, directTemporary(c, d + 1), index);
                }

                if (mkind == 0)
                    mkind = 1;
                ch = directTakeChild(c);
                if (!ch || ch->parentConstantPoolIndex < 0)
                    return directBail(c, "missing function");
                if ((ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_METHOD &&
                     ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_GETTER &&
                     ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_SETTER))
                    return directBail(c, "unsupported function kind");
                directK(c, IROp::closure, directTemporary(c, d + 2), IR_NO_REG,
                    directConst(c, ConstKind::func, (uint64_t)ch->parentConstantPoolIndex));
                if (!directSkipChild(c, ch))
                    return false;
                directOperation(c, mkind == 1 ? IROp::defmeth_any : mkind == 2 ? IROp::defget_any : IROp::defset_any,
                     t, directTemporary(c, d + 1), directTemporary(c, d + 2));
                c->anonAt = -1;
                goto next_member;
            }
            if (s->token.value == ':') {
                D_TRY(directNext(c));
                if (keyed) {
                    D_TRY(directAssign(c, d + 2));
                    if (c->anonAt == c->D->ninsts && c->anonDirect == d + 2)
                        directOperation(c, IROp::setnamec_any, directTemporary(c, d + 2), directTemporary(c, d + 1)); /* named by the key */
                    directOperation(c, IROp::defidx_any, t, directTemporary(c, d + 1), directTemporary(c, d + 2));
                    goto next_member;
                }
                D_TRY(directAssign(c, d + 1));
                if (key == JS_ATOM___proto__) {
                    directOperation(c, IROp::setproto_any, t, directTemporary(c, d + 1));
                    goto next_member;
                }
                directNameAnon(c, d + 1, key);
            } else if (shorthandOk && (s->token.value == ',' || s->token.value == '}')) {
                directNoteName(c, key);
                directVget(c, directTemporary(c, d + 1), key, 0);
                directSetty(c, d + 1, JSStaticType::JS_TYPE_NONE);
            } else {
                return directBail(c, "unsupported property");
            }
            directK(c, IROp::deff_any, t, directTemporary(c, d + 1), directConst(c, ConstKind::atom, key));
        next_member:
            if (s->token.value == ',') {
                D_TRY(directNext(c));
            } else if (s->token.value != '}') {
                return directBail(c, "bad object literal");
            }
        }
        D_TRY(directNext(c));
        c->lv.kind = 0;
        c->lastKind = 0;
        directSetty(c, d, JSStaticType::JS_TYPE_NONE);
        return !c->why && !c->hard;
    }
    case '@':
        if (!c->types)
            return directBail(c, "decorator");
        D_TRY(directDecorators(c, d, c->cdec, &c->ncdec));
        if (s->token.value != TOK_CLASS)
            return directBail(c, "decorator");
        return directClass(c, d, true);
    case TOK_CLASS:
        return directClass(c, d, true);
    default:
        return directBail(c, "unsupported expression");
    }
}

/* the elements of a list that has spread: the first n are in temporaries from d0. The
   array is built in d0 with the next index in d0+1; the elements go through d0+2. */
static bool directSpreadRest(DCtx *c, int d0, int first, uint32_t n, int close)
{
    JSParseState *s = c->s;
    directCall(c, IROp::arrayfrom, directTemporary(c, d0), directTemporary(c, d0), IR_NO_REG, directTemporary(c, first), n);
    directLdkInt(c, directTemporary(c, d0 + 1), (int32_t)n);
    return directSpreadLoop(c, d0, close);
}

/* the elements from a spread on are appended to the array in d0 */
static bool directSpreadLoop(DCtx *c, int d0, int close)
{
    JSParseState *s = c->s;
    bool lastHole = false;
    directTemporary(c, d0 + 2);
    while (s->token.value != close) {
        if (s->token.value == TOK_ELLIPSIS) {
            D_TRY(directNext(c));
            D_TRY(directAssign(c, d0 + 2));
            directOperation(c, IROp::arrappend, directTemporary(c, d0), directTemporary(c, d0 + 2));
        } else if (s->token.value == ',') {
            if (close != ']')
                return directBail(c, "array hole");
            /* a hole: the next index moves on */
            directOperation(c, IROp::inc_any, directTemporary(c, d0 + 1), directTemporary(c, d0 + 1));
            lastHole = true;
        } else {
            lastHole = false;
            D_TRY(directAssign(c, d0 + 2));
            directOperation(c, IROp::arrpush, directTemporary(c, d0), directTemporary(c, d0 + 2));
        }
        if (s->token.value == ',') {
            D_TRY(directNext(c));
        } else if (s->token.value != close) {
            return directBail(c, "bad list");
        }
    }
    if (lastHole)
        directK(c, IROp::setf_any, directTemporary(c, d0), directTemporary(c, d0 + 1), directConst(c, ConstKind::atom, directAtom(c, JS_ATOM_length)));
    return true;
}

static bool directArguments(DCtx *c, int d0, uint32_t *pargc, bool *spread)
{
    /* the current token is after '(' */
    JSParseState *s = c->s;
    uint32_t n = 0;
    while (s->token.value != ')') {
        if (s->token.value == TOK_ELLIPSIS) {
            if (!spread)
                return directBail(c, "spread argument");
            *spread = true;
            D_TRY(directSpreadRest(c, d0, d0, n, ')'));
            break;
        }
        D_TRY(directAssign(c, d0 + (int)n));
        n++;
        if (s->token.value == ',') {
            if (!directNext(c))
                return false;
        } else if (s->token.value != ')') {
            return directBail(c, "bad argument list");
        }
    }
    *pargc = n;
    return directNext(c);
}

/* the arguments of a tagged template: the template object (a constant of the function, one per
   site) followed by the values of the substitutions. The current token is the first part. */
static bool directTemplateArguments(DCtx *c, int base, uint32_t *argumentCount)
{
    JSParseState *s = c->s;
    JSContext *context = c->context;
    JSValue tobj = context->NewArray(), raw = JS_UNDEFINED;
    int index, n = 1, depth = 0;
    if (JS_IsException(tobj)) { c->hard = true; return directBail(c, "out of memory"); }
    raw = context->NewArray();
    if (JS_IsException(raw) || context->DefinePropertyValue(tobj, JS_ATOM_raw, context->DupValue(raw), JS_PROP_THROW) < 0) {
        context->FreeValue(raw); context->FreeValue(tobj);
        c->hard = true;
        return directBail(c, "out of memory");
    }
    index = constantPoolAdd(s, context->DupValue(tobj));
    if (index < 0) {
        context->FreeValue(raw); context->FreeValue(tobj);
        c->hard = true;
        return directBail(c, "out of memory");
    }
    directLdkConstantPool(c, directTemporary(c, base), index);
    while (s->token.value == TOK_TEMPLATE) {
        const uint8_t *p = s->token.pointer + 1;
        JSToken cooked = s->token;
        if (context->DefinePropertyValueUint32(raw, depth, context->DupValue(s->token.u.str.str),
                                           JS_PROP_ENUMERABLE | JS_PROP_THROW) < 0 ||
            (jsParseString(s, '`', FALSE, p, &cooked, &p) ? (cooked.u.str.str = JS_UNDEFINED, 0) : 0,
             context->DefinePropertyValueUint32(tobj, depth, cooked.u.str.str,
                                            JS_PROP_ENUMERABLE | JS_PROP_THROW) < 0)) {
            context->FreeValue(raw); context->FreeValue(tobj);
            c->hard = true;
            return directBail(c, "template object");
        }
        depth++;
        if (s->token.u.str.sep == '`')
            break;
        if (!directNext(c) || !directExpression(c, base + n)) {
            context->FreeValue(raw); context->FreeValue(tobj);
            return false;
        }
        n++;
        if (s->token.value != '}') {
            context->FreeValue(raw); context->FreeValue(tobj);
            return directBail(c, "template expression");
        }
        freeToken(s, &s->token);
        s->gotLf = FALSE;
        if (jsParseTemplatePart(s, s->buf_ptr)) {
            context->FreeValue(raw); context->FreeValue(tobj);
            c->hard = true;
            return directBail(c, "template part");
        }
    }
    sealTemplateObject(context, raw);
    sealTemplateObject(context, tobj);
    context->FreeValue(raw);
    context->FreeValue(tobj);
    *argumentCount = (uint32_t)n;
    return directNext(c);
}

static bool directDecorators(DCtx *c, int d, JSAtom *list, int *n);
static bool directPostfix(DCtx *c, int d)
{
    JSParseState *s = c->s;
    uint32_t t = directTemporary(c, d);

    uint32_t lchain = IR_NO_LABEL; /* where an optional chain that meets null or undefined ends */
    bool optCall;
    bool del = c->deleteNext;
    bool noIndex = c->decExpression;
    c->deleteNext = false;
    c->decExpression = false;
    auto chainTest = [&](uint32_t reg) {
        if (lchain == IR_NO_LABEL)
            lchain = directLabel(c);
        directOperation(c, IROp::isundefnull_any, D_BT, reg);
        directJump(c, IROp::jtrue_boolean, D_BT, lchain);
    };
    D_TRY(directPrimary(c, d));
    for (;;) {
        int token = s->token.value;
        optCall = false;
        if (token == '<' && c->types && !s->gotLf) {
            /* explicit type arguments of a call: erased */
            int r = jsIsTypeCall(s);
            if (r < 0 || (r && jsSkipTypeArguments(s, 0))) { c->hard = true; return directBail(c, "lexer error"); }
            token = s->token.value;
        }
        if (token == '!' && c->types && !s->gotLf) {
            /* non-null assertion: erased */
            D_TRY(directNext(c));
            continue;
        }
        directHere(c);
        uint32_t mpos = c->position; /* an access is reported at its '.' or '[' */
        if (token == TOK_QUESTION_MARK_DOT) {
            int nt = peekToken(s, FALSE);
            if (nt == '(') {
                if (!directNext(c))
                    return false;
                token = '(';
                optCall = true;
            } else if (nt == '[') {
                chainTest(t);
                if (!directNext(c))
                    return false;
                token = '[';
            } else {
                chainTest(t);
                token = '.';
            }
        }
        if (token == '.') {
            JSAtom atom;
            if (!directNext(c))
                return false;
            if (s->token.value == TOK_PRIVATE_NAME) {
                atom = directAtom(c, s->token.u.identifier.atom);
                if (!directNext(c))
                    return false;
                c->position = mpos;
                directPriv(c, IROp::getpriv_any, t, t, directConst(c, ConstKind::atom, atom));
                directSetty(c, d, JSStaticType::JS_TYPE_NONE);
                directSetLvalue(c, 2, d);
                c->lastKind = 1;
            } else {
                if (!tokenIsIdentifier(s->token.value))
                    return directBail(c, "unsupported member name");
                atom = directAtom(c, s->token.u.identifier.atom);
                if (!directNext(c))
                    return false;
                c->position = mpos;
                directK(c, IROp::getf_any, t, t, directConst(c, ConstKind::atom, atom));
                directSetty(c, d, JSStaticType::JS_TYPE_NONE);
                directSetLvalue(c, 2, d);
                c->lastKind = 1;
            }
        } else if (token == '[' && !noIndex) {
            if (!directNext(c))
                return false;
            D_TRY(directExpression(c, d + 1));
            D_TRY(directExpect(c, ']'));
            c->position = mpos;
            {
                JSStaticType ta = directTy(c, d), ti = directTy(c, d + 1);
                c->lvalueObject = ta;
                c->lvalueIndex = ti;
                if (ti == JSStaticType::JS_TYPE_I32 && ta == JSStaticType::JS_TYPE_F64ARR) {
                    directOperation(c, IROp::unbox_i32, D_TI(0), directTemporary(c, d + 1));
                    directOperation(c, IROp::getel_f64, D_TF(0), t, D_TI(0));
                    directOperation(c, IROp::box_f64, t, D_TF(0));
                    directSetty(c, d, JSStaticType::JS_TYPE_F64);
                } else if (ti == JSStaticType::JS_TYPE_I32 && ta == JSStaticType::JS_TYPE_I32ARR) {
                    directOperation(c, IROp::unbox_i32, D_TI(0), directTemporary(c, d + 1));
                    directOperation(c, IROp::getel_i32, D_TI(1), t, D_TI(0));
                    directOperation(c, IROp::box_i32, t, D_TI(1));
                    directSetty(c, d, JSStaticType::JS_TYPE_I32);
                } else {
                    directOperation(c, IROp::getidx_any, t, t, directTemporary(c, d + 1));
                    directSetty(c, d, JSStaticType::JS_TYPE_NONE);
                }
            }
            directSetLvalue(c, 3, d);
            c->lastKind = 2;
        } else if (token == '(' || (token == TOK_TEMPLATE && lchain == IR_NO_LABEL)) {
            uint32_t argumentCount;
            bool method = false;
            uint32_t callpos = c->position; /* the call is reported at its parenthesis */
            DInst *last = c->D->ninsts > 0 ? &c->D->instructions[c->D->ninsts - 1] : NULL;
            auto arguments = [&](int base, bool *spreadOut) {
                if (token == TOK_TEMPLATE) {
                    *spreadOut = false;
                    return directTemplateArguments(c, base, &argumentCount);
                }
                return directArguments(c, base, &argumentCount, spreadOut);
            };
            if (token == '(' && !directNext(c))
                return false;
            if (token == '(' && last && last->kind == DK_VGET && last->a == t && (JSAtom)last->imm == JS_ATOM_eval &&
                lchain == IR_NO_LABEL && !optCall && c->lastKind == 0 && c->parenEnd != c->D->ninsts) {
                /* a direct eval: the code sees the variables of the scope of the call */
                bool stackPointer = false;
                last->thisreg = 0;
                directSetty(c, d, JSStaticType::JS_TYPE_NONE);
                D_TRY(directArguments(c, d + 1, &argumentCount, &stackPointer));
                c->position = callpos;
                if (stackPointer)
                    directImm(c, IROp::evalapply_any, t, IR_NO_REG, c->currentScope);
                else
                    directImm(c, IROp::evalcall_any, t, IR_NO_REG, (int32_t)(argumentCount | ((uint32_t)c->currentScope << 16)));
                c->lv.kind = 0;
                c->lastKind = 0;
                c->lastEnd = c->D->ninsts;
                continue;
            }
            if (token == '(' && last && last->kind == DK_VGET && last->a == t && (JSAtom)last->imm == JS_ATOM_eval && !optCall && c->parenEnd != c->D->ninsts)
                return directBail(c, "direct eval form");
            uint64_t csig = 0;
            JSAtom cname = JS_ATOM_NULL;
            bool wcall = false;
            if (last && last->kind == DK_VGET && last->a == t) {
                if (hasWithScope(c->functionDefinition, c->currentScope)) {
                    /* a binding found in a with object is called with that object as this */
                    last->thisreg = 2;
                    wcall = method = true;
                } else {
                    last->thisreg = 1; /* a call target: phase 2 checks the signature */
                    last->sig = csig = directCalleeSignature(c, cname = (JSAtom)last->imm);
                }
            }
            directSetty(c, d, JSStaticType::JS_TYPE_NONE);
            if (c->lastKind == 4) {
                method = true; /* a parenthesized optional chain: this and the function are in place */
            } else if (c->lastKind != 0 && last && c->D->ninsts == c->lastEnd && last->kind == DK_PLAIN &&
                last->a == t) {
                /* the callee is a property: keep the object as the this value */
                last->a = directTemporary(c, d + 1);
                if (c->lastKind == 2)
                    last->c = directTemporary(c, d + 1);
                method = true;
            }
            bool spread = false;
            if (optCall)
                chainTest(method && !wcall ? directTemporary(c, d + 1) : t);
            if (method) {
                D_TRY(arguments(d + 2, &spread));
                if (spread && wcall) {
                    /* func, this, array are in place */
                } else if (spread) {
                    /* func, this, array */
                    directOperation(c, IROp::mov_any, directTemporary(c, d + 3), t);
                    directOperation(c, IROp::mov_any, t, directTemporary(c, d + 1));
                    directOperation(c, IROp::mov_any, directTemporary(c, d + 1), directTemporary(c, d + 3));
                } else if (wcall) {
                    c->position = callpos;
                    directCall(c, IROp::callm, t, t, directTemporary(c, d + 1), directTemporary(c, d + 2), argumentCount);
                } else {
                    c->position = callpos;
                    directCall(c, IROp::callm, t, directTemporary(c, d + 1), t, directTemporary(c, d + 2), argumentCount);
                }
            } else {
                D_TRY(arguments(d + 1, &spread));
                if (spread) {
                    directOperation(c, IROp::mov_any, directTemporary(c, d + 2), directTemporary(c, d + 1));
                    directOperation(c, IROp::ld_undef, directTemporary(c, d + 1));
                } else {
                    c->position = callpos;
                    directCall(c, IROp::call, t, t, IR_NO_REG, directTemporary(c, d + 1), argumentCount);
                }
            }
            if (spread) {
                c->position = callpos;
                directImm(c, IROp::applyfn, t, t, 0);
            }
            if (csig && !method) {
                /* a proven argument error is reported by the stack path */
                int np = (int)((csig >> 4) & 15);
                for (int i = 0; i < np && !spread; i++) {
                    JSStaticType pt = (JSStaticType)((csig >> (8 + 4 * i)) & 15);
                    JSStaticType at = i < (int)argumentCount ? directTy(c, d + 1 + i) : JSStaticType::JS_TYPE_NONE;
                    if (tpArgumentMismatch(pt, at) || (pt != JSStaticType::JS_TYPE_NONE && i >= (int)argumentCount)) {
                        JSFunctionDef *functionDefinition = c->functionDefinition;
                        char fbuf[ATOM_GET_STR_BUF_SIZE], vbuf[ATOM_GET_STR_BUF_SIZE];
                        const char *fname = functionDefinition->func_name == JS_ATOM_NULL ? "<anonymous>" : JS_AtomGetStr(c->context, fbuf, sizeof(fbuf), functionDefinition->func_name);
                        const char *vname = JS_AtomGetStr(c->context, vbuf, sizeof(vbuf), cname);
                        const uint8_t *ep = callpos > 0 ? s->buf_start + (callpos - 1) : s->token.pointer;
                        c->hard = true;
                        if (i >= (int)argumentCount)
                            jsParseErrorPosition(s, ep, "type error in '%s': missing argument %d in the call of '%s'",
                                               fname, i + 1, vname);
                        else
                            jsParseErrorPosition(s, ep, "type error in '%s': cannot pass %s as argument %d of '%s' (%s parameter%s)",
                                               fname, tpTypeName(at), i + 1, vname, tpTypeName(pt),
                                               pt == JSStaticType::JS_TYPE_I32 && at == JSStaticType::JS_TYPE_F64 ? ", use | 0 to convert" : "");
                        return false;
                    }
                }
                directSetty(c, d, (JSStaticType)(csig & 15));
            }
            c->lv.kind = 0;
            c->lastKind = 0;
            c->callEnd = (uint32_t)c->D->ninsts;
        } else if ((token == TOK_INC || token == TOK_DEC) && !s->gotLf) {
            IROp op = token == TOK_INC ? IROp::inc_any : IROp::dec_any;
            if (!directLvalueValid(c, d) && c->callEnd == (uint32_t)c->D->ninsts) {
                /* Annex B: a call as the operand throws a ReferenceError once evaluated */
                directCallTargetThrow(c, t);
                directSetty(c, d, JSStaticType::JS_TYPE_NONE);
                if (!directNext(c)) return false;
                continue;
            }
            if (!directLvalueValid(c, d))
                return directBail(c, "bad postfix operand");
            if (!tpIsNumber(directTy(c, d)))
                directSetty(c, d, JSStaticType::JS_TYPE_NONE);
            if (c->lv.kind == 1) {
                /* VGET t; t = ToNumeric(t); u = t + 1; store u */
                JSCodegen *D = c->D;
                DInst *g = &D->instructions[D->ninsts - 1];
                JSAtom atom = (JSAtom)g->imm;
                if (hasWithScope(c->functionDefinition, (int)g->b)) {
                    /* the reference is resolved once: t, t + 1 */
                    g->c = 3;
                    directOperation(c, IROp::getrefv_any, directTemporary(c, d + 2), t, directTemporary(c, d + 1));
                    directOperation(c, IROp::tonum_any, directTemporary(c, d + 2), directTemporary(c, d + 2));
                    directOperation(c, op, directTemporary(c, d + 3), directTemporary(c, d + 2));
                    directOperation(c, IROp::putrefv_any, t, directTemporary(c, d + 1), directTemporary(c, d + 3));
                    directOperation(c, IROp::mov_any, t, directTemporary(c, d + 2));
                } else {
                    directOperation(c, IROp::tonum_any, t, t);
                    directOperation(c, op, directTemporary(c, d + 1), t);
                    directVput(c, directTemporary(c, d + 1), atom, 0);
                    directNanosecondsMirror(c, atom, d + 2);
                }
            } else if (c->lv.kind == 2) {
                DInst *g = &c->D->instructions[c->D->ninsts - 1];
                uint32_t k = g->k; bool pv = g->op == (uint16_t)IROp::getpriv_any;
                g->a = directTemporary(c, d + 1); /* keep the object in t */
                directOperation(c, IROp::tonum_any, directTemporary(c, d + 1), directTemporary(c, d + 1));
                directOperation(c, op, directTemporary(c, d + 2), directTemporary(c, d + 1));
                directSetm(c, pv, t, directTemporary(c, d + 2), k);
                directOperation(c, IROp::mov_any, t, directTemporary(c, d + 1));
            } else if (c->lv.kind == 3 && directGetidxRmw(c, d)) {
                c->D->instructions[c->D->ninsts - 1].a = directTemporary(c, d + 2);
                directOperation(c, IROp::tonum_any, directTemporary(c, d + 2), directTemporary(c, d + 2));
                directOperation(c, op, directTemporary(c, d + 3), directTemporary(c, d + 2));
                directOperation(c, IROp::setidx_any, t, directTemporary(c, d + 1), directTemporary(c, d + 3));
                directOperation(c, IROp::mov_any, t, directTemporary(c, d + 2));
            } else if (c->lv.kind == 5 && c->D->instructions[c->D->ninsts - 1].op == (uint16_t)IROp::getsuperval_any) {
                c->D->instructions[c->D->ninsts - 1].a = directTemporary(c, d + 4);
                directOperation(c, IROp::tonum_any, directTemporary(c, d + 4), directTemporary(c, d + 4));
                directOperation(c, op, directTemporary(c, d + 3), directTemporary(c, d + 4));
                directOperation(c, IROp::putsuperval_any, t);
                directOperation(c, IROp::mov_any, t, directTemporary(c, d + 4));
            } else {
                return directBail(c, "postfix on an index");
            }
            c->lv.kind = 0;
            c->lastKind = 0;
            if (!directNext(c))
                return false;
        } else {
            break;
        }
        c->lastEnd = c->D->ninsts;
        if (c->why || c->hard)
            return false;
    }
    if (lchain != IR_NO_LABEL) {
        uint32_t lend = directLabel(c);
        if (del) {
            /* 'delete a?.b': the last access is the deletion, true when the chain is cut short */
            JSCodegen *D = c->D;
            DInst *g = D->ninsts > 0 ? &D->instructions[D->ninsts - 1] : NULL;
            if (directLvalueValid(c, d) && c->lv.kind == 2 && g && g->kind == DK_PLAIN &&
                g->op == (uint16_t)IROp::getf_any && g->a == t && g->b == t) {
                JSAtom atom = (JSAtom)D->consts[g->k].payload;
                JSValue kv = c->context->AtomToString(atom);
                int index;
                if (JS_IsException(kv)) { c->hard = true; return directBail(c, "out of memory"); }
                index = constantPoolAdd(s, kv);
                if (index < 0) { c->hard = true; return directBail(c, "out of memory"); }
                D->ninsts--;
                directLdkConstantPool(c, directTemporary(c, d + 1), index);
                directOperation(c, IROp::delete_any, D_BT, t, directTemporary(c, d + 1));
            } else if (directLvalueValid(c, d) && c->lv.kind == 3 && directLastGetidx(c, d)) {
                c->D->ninsts--;
                directOperation(c, IROp::delete_any, D_BT, t, directTemporary(c, d + 1));
            } else if (!directLvalueValid(c, d) && c->callEnd == (uint32_t)D->ninsts) {
                /* 'delete a?.()': the call is evaluated and the result is true */
                directLdkBool(c, t, true);
                directJump(c, IROp::jmp, IR_NO_REG, lend);
                directBind(c, lchain);
                directLdkBool(c, t, true);
                directBind(c, lend);
                directSetty(c, d, JSStaticType::JS_TYPE_NONE);
                c->lv.kind = 0;
                c->lastKind = 0;
                c->deleteDone = true;
                return true;
            } else {
                return directBail(c, "delete of an optional chain");
            }
            directOperation(c, IROp::box_boolean, t, D_BT);
            directJump(c, IROp::jmp, IR_NO_REG, lend);
            directBind(c, lchain);
            directLdkBool(c, t, true);
            directBind(c, lend);
            directSetty(c, d, JSStaticType::JS_TYPE_NONE);
            c->lv.kind = 0;
            c->lastKind = 0;
            c->deleteDone = true;
            return true;
        }
        bool split = false;
        {
            /* '(a?.b)(x)': the callee is split in the this value (t) and the function (d + 1) */
            DInst *g = c->D->ninsts > 0 ? &c->D->instructions[c->D->ninsts - 1] : NULL;
            if (c->lastKind != 0 && s->token.value == ')' && !c->expressionComma &&
                directCallFollows(s) &&
                c->D->ninsts == c->lastEnd && g && g->kind == DK_PLAIN && g->a == t) {
                g->a = directTemporary(c, d + 1);
                if (c->lastKind == 2)
                    g->c = directTemporary(c, d + 1);
                split = true;
            }
        }
        directJump(c, IROp::jmp, IR_NO_REG, lend);
        directBind(c, lchain);
        directOperation(c, IROp::ld_undef, t);
        if (split)
            directOperation(c, IROp::ld_undef, directTemporary(c, d + 1));
        directBind(c, lend);
        directSetty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0;
        c->chainKind = split ? 4 : c->lastKind;
        c->lastKind = 0;
        c->chainEndAt = c->D->ninsts;
    }
    return true;
}

static bool directBinary(DCtx *c, int d, int minprec);

static bool directUnary(DCtx *c, int d)
{
    JSParseState *s = c->s;
    uint32_t t = directTemporary(c, d);
    int token = s->token.value;
    uint32_t oppos = (uint32_t)(s->token.pointer - s->buf_start) + 1; /* errors are reported at the operator */

    if (++c->depth > 150) {
        c->depth--;
        return directBail(c, "nesting too deep");
    }
    bool ok = true;
    switch (token) {
    case '-': case '+': case '~': {
        if (!directNext(c)) { ok = false; break; }
        if (!directUnary(c, d)) { ok = false; break; }
        {
            JSCodegen *D = c->D;
            DInst *last = D->ninsts > 0 ? &D->instructions[D->ninsts - 1] : NULL;
            JSStaticType ot = directTy(c, d);
            if (token == '-' && last && last->kind == DK_PLAIN && last->op == (uint16_t)IROp::ldk_any &&
                last->a == t && last->k == c->litK && ot == JSStaticType::JS_TYPE_I32 &&
                D->consts[last->k].kind == ConstKind::value) {
                /* -literal is a literal (like the constant folding of the stack path) */
                int32_t v = (int32_t)(uint32_t)D->consts[last->k].payload;
                if (v != 0 && v != INT32_MIN) {
                    D->ninsts--;
                    directLdkInt(c, t, -v);
                    c->litK = D->instructions[D->ninsts - 1].k;
                    c->lv.kind = 0; c->lastKind = 0;
                    break;
                }
            }
            c->position = oppos;
            directOperation(c, token == '-' ? IROp::neg_any : token == '+' ? IROp::plus_any : IROp::bnot_any, t, t);
            directSetty(c, d, token == '+' ? (ot == JSStaticType::JS_TYPE_I32 ? JSStaticType::JS_TYPE_I32 : JSStaticType::JS_TYPE_F64) :
                    token == '~' ? (tpIsNumber(ot) ? JSStaticType::JS_TYPE_I32 : JSStaticType::JS_TYPE_NONE) :
                    tpIsInt(ot) ? JSStaticType::JS_TYPE_INT : tpIsNumber(ot) ? JSStaticType::JS_TYPE_F64 : JSStaticType::JS_TYPE_NONE);
        }
        c->lv.kind = 0; c->lastKind = 0;
        break;
    }
    case '!':
        if (!directNext(c) || !directUnary(c, d)) { ok = false; break; }
        c->position = oppos;
        directOperation(c, IROp::lnot_any, D_BT, t);
        directOperation(c, IROp::box_boolean, t, D_BT);
        directSetty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->lastKind = 0;
        break;
    case TOK_VOID:
        if (!directNext(c) || !directUnary(c, d)) { ok = false; break; }
        directOperation(c, IROp::ld_undef, t);
        directSetty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->lastKind = 0;
        break;
    case TOK_TYPEOF: {
        if (!directNext(c) || !directUnary(c, d)) { ok = false; break; }
        JSCodegen *D = c->D;
        if (directLvalueValid(c, d) && c->lv.kind == 1 && D->ninsts > 0 &&
            D->instructions[D->ninsts - 1].kind == DK_VGET) {
            D->instructions[D->ninsts - 1].c = 1; /* typeof of an unresolvable name does not throw */
        }
        directOperation(c, IROp::typeof_any, t, t);
        directSetty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->lastKind = 0;
        break;
    }
    case TOK_INC: case TOK_DEC: {
        IROp op = token == TOK_INC ? IROp::inc_any : IROp::dec_any;
        if (!directNext(c) || !directUnary(c, d)) { ok = false; break; }
        if (!directLvalueValid(c, d) && c->callEnd == (uint32_t)c->D->ninsts) {
            directCallTargetThrow(c, directTemporary(c, d));
            directSetty(c, d, JSStaticType::JS_TYPE_NONE);
            break;
        }
        if (!directLvalueValid(c, d)) { ok = directBail(c, "bad prefix operand"); break; }
        {
            JSStaticType ot = directTy(c, d);
            directSetty(c, d, tpIsInt(ot) ? JSStaticType::JS_TYPE_INT : tpIsNumber(ot) ? JSStaticType::JS_TYPE_F64 : JSStaticType::JS_TYPE_NONE);
            if (c->lv.kind == 1 && c->D->ninsts > 0 && c->D->instructions[c->D->ninsts - 1].kind == DK_VGET &&
                (JSStaticType)c->D->instructions[c->D->ninsts - 1].argumentCount == JSStaticType::JS_TYPE_I32)
                directSetty(c, d, JSStaticType::JS_TYPE_I32); /* the checked value of an i32 variable */
        }
        c->position = oppos;
        if (c->lv.kind == 1) {
            JSCodegen *D = c->D;
            JSAtom atom = (JSAtom)D->instructions[D->ninsts - 1].imm;
            if (hasWithScope(c->functionDefinition, (int)D->instructions[D->ninsts - 1].b)) {
                D->instructions[D->ninsts - 1].c = 3;
                directOperation(c, IROp::getrefv_any, directTemporary(c, d + 2), t, directTemporary(c, d + 1));
                directOperation(c, op, directTemporary(c, d + 2), directTemporary(c, d + 2));
                directOperation(c, IROp::putrefv_any, t, directTemporary(c, d + 1), directTemporary(c, d + 2));
                directOperation(c, IROp::mov_any, t, directTemporary(c, d + 2));
            } else {
                directOperation(c, op, t, t);
                directVput(c, t, atom, 0);
                directNanosecondsMirror(c, atom, d + 1);
            }
        } else if (c->lv.kind == 2) {
            DInst *g = &c->D->instructions[c->D->ninsts - 1];
            uint32_t k = g->k; bool pv = g->op == (uint16_t)IROp::getpriv_any;
            g->a = directTemporary(c, d + 1);
            directOperation(c, op, directTemporary(c, d + 1), directTemporary(c, d + 1));
            directSetm(c, pv, t, directTemporary(c, d + 1), k);
            directOperation(c, IROp::mov_any, t, directTemporary(c, d + 1));
        } else if (c->lv.kind == 3 && directGetidxRmw(c, d)) {
            c->D->instructions[c->D->ninsts - 1].a = directTemporary(c, d + 2);
            directOperation(c, op, directTemporary(c, d + 2), directTemporary(c, d + 2));
            directOperation(c, IROp::setidx_any, t, directTemporary(c, d + 1), directTemporary(c, d + 2));
            directOperation(c, IROp::mov_any, t, directTemporary(c, d + 2));
        } else if (c->lv.kind == 5 && c->D->instructions[c->D->ninsts - 1].op == (uint16_t)IROp::getsuperval_any) {
            c->D->instructions[c->D->ninsts - 1].a = directTemporary(c, d + 3);
            directOperation(c, op, directTemporary(c, d + 3), directTemporary(c, d + 3));
            directOperation(c, IROp::putsuperval_any, t);
            directOperation(c, IROp::mov_any, t, directTemporary(c, d + 3));
        } else {
            ok = directBail(c, "prefix on an index");
            break;
        }
        c->lv.kind = 0; c->lastKind = 0;
        break;
    }
    case TOK_DELETE: {
        JSCodegen *D;
        DInst *g;
        if (!directNext(c)) { ok = false; break; }
        c->deleteNext = s->token.value == TOK_IDENT || s->token.value == TOK_THIS || s->token.value == '(' || s->token.value == '[' ||
                         s->token.value == '{' || s->token.value == TOK_STRING || s->token.value == TOK_NUMBER ||
                         s->token.value == TOK_NULL || s->token.value == TOK_TRUE || s->token.value == TOK_FALSE;
        c->deleteDone = false;
        if (!directUnary(c, d)) { c->deleteNext = false; ok = false; break; }
        c->deleteNext = false;
        if (c->deleteDone) {
            c->deleteDone = false;
            break;
        }
        D = c->D;
        g = D->ninsts > 0 ? &D->instructions[D->ninsts - 1] : NULL;
        if (directLvalueValid(c, d) && c->lv.kind == 1 && (JSAtom)D->instructions[D->ninsts - 1].imm == JS_ATOM_new_target) {
            directLdkBool(c, t, true); /* not a reference: delete (new.target) is true */
        } else if (directLvalueValid(c, d) && c->lv.kind == 1) {
            /* the read of the name becomes its deletion: false for a variable, true or the result of the
               deletion for a global */
            D->instructions[D->ninsts - 1].c = 2;
            directTemporary(c, d + 1);
        } else if (directLvalueValid(c, d) && c->lv.kind == 2 && g && g->kind == DK_PLAIN &&
                   g->op == (uint16_t)IROp::getf_any && g->a == t && g->b == t) {
            JSAtom atom = (JSAtom)D->consts[g->k].payload;
            JSValue kv = c->context->AtomToString(atom);
            int index;
            if (JS_IsException(kv)) { c->hard = true; ok = directBail(c, "out of memory"); break; }
            index = constantPoolAdd(s, kv);
            if (index < 0) { c->hard = true; ok = directBail(c, "out of memory"); break; }
            D->ninsts--;
            directLdkConstantPool(c, directTemporary(c, d + 1), index);
            directOperation(c, IROp::delete_any, D_BT, t, directTemporary(c, d + 1));
            directOperation(c, IROp::box_boolean, t, D_BT);
        } else if (directLvalueValid(c, d) && c->lv.kind == 3 && directLastGetidx(c, d)) {
            D->ninsts--;
            directOperation(c, IROp::delete_any, D_BT, t, directTemporary(c, d + 1));
            directOperation(c, IROp::box_boolean, t, D_BT);
        } else if (directLvalueValid(c, d) && c->lv.kind == 5 && g && g->kind == DK_PLAIN && g->op == (uint16_t)IROp::getsuperval_any) {
            /* delete super.x: a reference error once the operands were evaluated */
            D->ninsts--;
            directK(c, IROp::throwerr, t, IR_NO_REG,
                directConst(c, ConstKind::atom, (uint64_t)JS_ATOM_NULL | ((uint64_t)JS_THROW_ERROR_DELETE_SUPER << 32)));
        } else if (directLvalueValid(c, d)) {
            ok = directBail(c, "delete of a reference");
        } else if (c->chainEndAt && c->chainEndAt == D->ninsts) {
            ok = directBail(c, "delete of an optional chain");
        } else {
            directLdkBool(c, t, true);
        }
        directSetty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->lastKind = 0;
        break;
    }
    case TOK_AWAIT:
        if (!(c->functionDefinition->functionKind & JS_FUNC_ASYNC)) {
            ok = directBail(c, "await outside an async function");
            break;
        }
        if (!directNext(c) || !directUnary(c, d)) { ok = false; break; }
        directImm(c, IROp::susp, t, IR_NO_REG, 0);
        directOperation(c, IROp::recv_any, t);
        directSetty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->lastKind = 0;
        break;
    case TOK_PRIVATE_NAME: {
        /* #x in obj */
        JSAtom pn = directAtom(c, s->token.u.identifier.atom);
        if (!directNext(c)) { ok = false; break; }
        if (s->token.value != TOK_IN) { ok = directBail(c, "unsupported expression"); break; }
        if (!directNext(c) || !directBinary(c, d, 9)) { ok = false; break; }
        directPriv(c, IROp::privin_any, t, t, directConst(c, ConstKind::atom, pn));
        directSetty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->lastKind = 0;
        break;
    }
    case '<':
        if (c->functionDefinition->jsMode & JS_MODE_TYPES) {
            /* <T>expr: the same as 'expr as T' */
            JSStaticType ty;
            if (jsParseType(s, &ty)) { c->hard = true; ok = directBail(c, "lexer error"); break; }
            if (s->token.value != '>') { c->hard = true; ok = directBail(c, "type assertion"); break; }
            if (!directNext(c) || !directUnary(c, d)) { ok = false; break; }
            if (ty == JSStaticType::JS_TYPE_I32) {
                directLdkInt(c, directTemporary(c, d + 1), 0);
                directSetty(c, d, directBinval(c, IROp::bor_any, t, directTemporary(c, d + 1), directTy(c, d), JSStaticType::JS_TYPE_I32));
            } else if (ty == JSStaticType::JS_TYPE_F64) {
                directOperation(c, IROp::plus_any, t, t);
                directSetty(c, d, JSStaticType::JS_TYPE_F64);
            }
            c->lv.kind = 0; c->lastKind = 0;
            break;
        }
        ok = directPostfix(c, d);
        break;
    default:
        ok = directPostfix(c, d);
        break;
    }
    c->depth--;
    return ok && !c->hard && !c->why;
}

struct DBin { int prec; IROp op; int kind; }; /* kind: 0 value, 1 compare, 2 && , 3 ||, 4 ?? */

static bool directBinop(DCtx *c, DBin *b)
{
    switch (c->s->token.value) {
    case TOK_DOUBLE_QUESTION_MARK: *b = { 1, IROp::nop, 4 }; return true;
    case TOK_LOR: *b = { 2, IROp::nop, 3 }; return true;
    case TOK_LAND: *b = { 3, IROp::nop, 2 }; return true;
    case '|': *b = { 4, IROp::bor_any, 0 }; return true;
    case '^': *b = { 5, IROp::bxor_any, 0 }; return true;
    case '&': *b = { 6, IROp::band_any, 0 }; return true;
    case TOK_EQ: *b = { 7, IROp::eq_any, 1 }; return true;
    case TOK_NEQ: *b = { 7, IROp::ne_any, 1 }; return true;
    case TOK_STRICT_EQ: *b = { 7, IROp::seq_any, 1 }; return true;
    case TOK_STRICT_NEQ: *b = { 7, IROp::sne_any, 1 }; return true;
    case '<': *b = { 8, IROp::lt_any, 1 }; return true;
    case TOK_LTE: *b = { 8, IROp::le_any, 1 }; return true;
    case '>': *b = { 8, IROp::gt_any, 1 }; return true;
    case TOK_GTE: *b = { 8, IROp::ge_any, 1 }; return true;
    case TOK_INSTANCEOF: *b = { 8, IROp::instanceof_any, 1 }; return true;
    case TOK_IN: *b = { 8, IROp::in_any, 1 }; return true;
    case TOK_SHL: *b = { 9, IROp::shl_any, 0 }; return true;
    case TOK_SAR: *b = { 9, IROp::sar_any, 0 }; return true;
    case TOK_SHR: *b = { 9, IROp::shr_any, 0 }; return true;
    case '+': *b = { 10, IROp::add_any, 0 }; return true;
    case '-': *b = { 10, IROp::sub_any, 0 }; return true;
    case '*': *b = { 11, IROp::mul_any, 0 }; return true;
    case '/': *b = { 11, IROp::div_any, 0 }; return true;
    case '%': *b = { 11, IROp::mod_any, 0 }; return true;
    case TOK_POW: *b = { 12, IROp::pow_any, 0 }; return true;
    default: return false;
    }
}

static bool directBinary(DCtx *c, int d, int minprec)
{
    JSParseState *s = c->s;
    uint32_t t = directTemporary(c, d);
    DBin b;

    if (++c->depth > 150) {
        c->depth--;
        return directBail(c, "nesting too deep");
    }
    bool ok = directUnary(c, d);
    for (;;) {
        if (!ok)
            break;
        if (s->token.value == TOK_IDENT && !s->gotLf && minprec <= 8 && (c->functionDefinition->jsMode & JS_MODE_TYPES) &&
            (s->token.u.identifier.atom == JS_ATOM_as || s->token.u.identifier.atom == JS_ATOM_satisfies)) {
            bool conv = s->token.u.identifier.atom == JS_ATOM_as;
            JSStaticType ty;
            if (jsParseType(s, &ty)) { c->hard = true; ok = directBail(c, "lexer error"); break; }
            if (conv && ty == JSStaticType::JS_TYPE_I32) {
                directLdkInt(c, directTemporary(c, d + 1), 0);
                directSetty(c, d, directBinval(c, IROp::bor_any, t, directTemporary(c, d + 1), directTy(c, d), JSStaticType::JS_TYPE_I32));
            } else if (conv && ty == JSStaticType::JS_TYPE_F64) {
                directOperation(c, IROp::plus_any, t, t);
                directSetty(c, d, JSStaticType::JS_TYPE_F64);
            }
            c->lv.kind = 0; c->lastKind = 0;
            continue;
        }
        if (!directBinop(c, &b) || b.prec < minprec)
            break;
        if (c->noinPointer && s->token.pointer == c->noinPointer)
            break;  /* the 'in' of a for-in head */
        uint32_t oppos = (uint32_t)(s->token.pointer - s->buf_start) + 1; /* errors are reported at the operator */
        /* in "use types" code '<' may open explicit type arguments */
        if (s->token.value == '<' && (c->functionDefinition->jsMode & JS_MODE_TYPES)) {
            int r = jsIsTypeCall(s);
            if (r != 0) {
                if (r < 0)
                    c->hard = true;
                ok = directBail(c, "type arguments");
                break;
            }
        }
        if (!directNext(c)) { ok = false; break; }
        if (b.kind >= 2) {
            uint32_t lend = directLabel(c);
            if (b.kind == 4) {
                directOperation(c, IROp::isundefnull_any, D_BT, t);
                directJump(c, IROp::jfalse_boolean, D_BT, lend);
            } else {
                directConditionJump(c, d, b.kind == 3, lend, false);
            }
            {
                JSStaticType tl = directTy(c, d);
                if (!directBinary(c, d, b.prec + 1)) { ok = false; break; }
                directSetty(c, d, typeJoin(tl, directTy(c, d)));
            }
            directBind(c, lend);
        } else {
            if (!directBinary(c, d + 1, b.prec == 12 ? b.prec : b.prec + 1)) { ok = false; break; }
            c->position = oppos;
            if (b.kind == 1) {
                directOperation(c, b.op, D_BT, t, directTemporary(c, d + 1));
                directOperation(c, IROp::box_boolean, t, D_BT);
                directSetty(c, d, JSStaticType::JS_TYPE_NONE);
            } else {
                directSetty(c, d, directBinval(c, b.op, t, directTemporary(c, d + 1), directTy(c, d), directTy(c, d + 1)));
            }
        }
        c->lv.kind = 0; c->lastKind = 0;
    }
    c->depth--;
    return ok && !c->hard && !c->why;
}

static bool directCondition(DCtx *c, int d)
{
    JSParseState *s = c->s;
    D_TRY(directBinary(c, d, 1));
    if (s->token.value == '?') {
        uint32_t lelse = directLabel(c), lend = directLabel(c);
        if (!directNext(c))
            return false;
        directConditionJump(c, d, false, lelse);
        D_TRY(directAssign(c, d));
        {
            JSStaticType tthen = directTy(c, d);
            D_TRY(directExpect(c, ':'));
            directJump(c, IROp::jmp, IR_NO_REG, lend);
            directBind(c, lelse);
            D_TRY(directAssign(c, d));
            directSetty(c, d, typeJoin(tthen, directTy(c, d)));
        }
        directBind(c, lend);
        c->lv.kind = 0; c->lastKind = 0;
    }
    return true;
}

/* the operation of a compound assignment is reported at its operator */
static JSStaticType directBinvalAt(DCtx *c, uint32_t position, IROp op, uint32_t a, uint32_t b, JSStaticType ta, JSStaticType tb)
{
    c->position = position;
    return directBinval(c, op, a, b, ta, tb);
}

static IROp directCompoundOperation(int token)
{
    switch (token) {
    case TOK_MUL_ASSIGN: return IROp::mul_any;
    case TOK_DIV_ASSIGN: return IROp::div_any;
    case TOK_MOD_ASSIGN: return IROp::mod_any;
    case TOK_PLUS_ASSIGN: return IROp::add_any;
    case TOK_MINUS_ASSIGN: return IROp::sub_any;
    case TOK_SHL_ASSIGN: return IROp::shl_any;
    case TOK_SAR_ASSIGN: return IROp::sar_any;
    case TOK_SHR_ASSIGN: return IROp::shr_any;
    case TOK_AND_ASSIGN: return IROp::band_any;
    case TOK_XOR_ASSIGN: return IROp::bxor_any;
    case TOK_OR_ASSIGN: return IROp::bor_any;
    case TOK_POW_ASSIGN: return IROp::pow_any;
    default: return IROp::nop;
    }
}

/* the last instruction reads an element with the generic path: the object and the index stay in place */
static DInst *directLastGetidx(DCtx *c, int d)
{
    JSCodegen *D = c->D;
    DInst *g = D->ninsts > 0 ? &D->instructions[D->ninsts - 1] : NULL;
    if (g && g->kind == DK_PLAIN && g->op == (uint16_t)IROp::getidx_any && g->a == directTemporary(c, d) &&
        g->b == g->a && g->c == directTemporary(c, d + 1))
        return g;
    return NULL;
}

/* the read of an element that is read and then written: the key is converted once, before the read */
static DInst *directGetidxRmw(DCtx *c, int d)
{
    JSCodegen *D = c->D;
    if (c->types && c->lvalueIndex == JSStaticType::JS_TYPE_I32 && D->ninsts >= 3 &&
        (c->lvalueObject == JSStaticType::JS_TYPE_F64ARR || c->lvalueObject == JSStaticType::JS_TYPE_I32ARR) &&
        D->instructions[D->ninsts - 3].op == (uint16_t)IROp::unbox_i32 &&
        D->instructions[D->ninsts - 2].op == (uint16_t)(c->lvalueObject == JSStaticType::JS_TYPE_F64ARR ? IROp::getel_f64 : IROp::getel_i32) &&
        D->instructions[D->ninsts - 1].op == (uint16_t)(c->lvalueObject == JSStaticType::JS_TYPE_F64ARR ? IROp::box_f64 : IROp::box_i32)) {
        /* a read-modify-write goes through the generic element access */
        uint32_t t = directTemporary(c, d);
        D->ninsts -= 3;
        directOperation(c, IROp::getidx_any, t, t, directTemporary(c, d + 1));
    }
    if (!directLastGetidx(c, d))
        return NULL;
    DInst save = D->instructions[D->ninsts - 1];
    uint32_t key = directTemporary(c, d + 1);
    D->ninsts--;
    directOperation(c, IROp::tokey_any, key, key, directTemporary(c, d));
    DInst *n = directNew(c, 0, DK_PLAIN);
    *n = save;
    c->lv.end = D->ninsts;
    return n;
}

/* jump to label if the value in the register keeps a logical assignment from storing */
static void directLogicSkip(DCtx *c, int token, uint32_t reg, uint32_t label)
{
    if (token == TOK_LAND_ASSIGN) {
        directJump(c, IROp::jfalse_any, reg, label);
    } else if (token == TOK_LOR_ASSIGN) {
        directJump(c, IROp::jtrue_any, reg, label);
    } else {
        directOperation(c, IROp::isundefnull_any, D_BT, reg);
        directJump(c, IROp::jfalse_boolean, D_BT, label);
    }
}

static bool directAssign(DCtx *c, int d)
{
    JSParseState *s = c->s;
    uint32_t t = directTemporary(c, d);
    int token;
    bool ok;

    if (++c->depth > 150) {
        c->depth--;
        return directBail(c, "nesting too deep");
    }
    if (s->token.value == TOK_YIELD) {
        uint32_t t1 = directTemporary(c, d + 1), lnext = directLabel(c);
        if (!(c->functionDefinition->functionKind & JS_FUNC_GENERATOR)) {
            c->depth--;
            return directBail(c, "yield outside a generator");
        }
        if (!directNext(c)) { c->depth--; return false; }
        if (s->token.value != ';' && s->token.value != ')' && s->token.value != ']' &&
            s->token.value != '}' && s->token.value != ',' && s->token.value != ':' && !s->gotLf) {
            if (s->token.value == '*') {
                bool r;
                if (!directNext(c)) { c->depth--; return false; }
                r = directYieldStar(c, d);
                c->depth--;
                return r && !c->why && !c->hard;
            }
            if (!directAssign(c, d)) { c->depth--; return false; }
        } else {
            directOperation(c, IROp::ld_undef, t);
        }
        if (c->functionDefinition->functionKind == JS_FUNC_ASYNC_GENERATOR) {
            directImm(c, IROp::susp, t, IR_NO_REG, 0);
            directOperation(c, IROp::recv_any, t);
        }
        directImm(c, IROp::susp, t, IR_NO_REG, 1);
        directOperation(c, IROp::recv2_any, t, t1);
        directJump(c, IROp::jfalse_any, t1, lnext);
        ok = directSuspendReturn(c, t);
        if (ok)
            directBind(c, lnext);
        directSetty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->lastKind = 0;
        c->depth--;
        return ok && !c->why && !c->hard;
    }
    if ((s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved && peekToken(s, FALSE) == TOK_ARROW) ||
        (s->token.value == '(' && jsParseSkipParensToken(s, NULL, FALSE) == TOK_ARROW) ||
        (c->types && (s->token.value == '(' || s->token.value == '<') && jsIsArrowParams(s))) {
        ok = directClosure(c, d);
        c->depth--;
        return ok && !c->why && !c->hard;
    }
    if (tokenIsPseudoKeyword(s, JS_ATOM_async)) {
        int nt = peekToken(s, TRUE);
        if (nt != TOK_FUNCTION && nt != '\n') {
            JSParsePos position;
            bool arrow;
            jsParseGetPosition(s, &position);
            if (nextToken(s)) { c->hard = true; c->depth--; return directBail(c, "lexer error"); }
            arrow = ((s->token.value == '(' || (c->types && s->token.value == '<')) && jsIsArrowParams(s)) ||
                    ((s->token.value == TOK_OF || (s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved)) && peekToken(s, TRUE) == TOK_ARROW);
            if (jsParseSeekToken(s, &position)) { c->hard = true; c->depth--; return directBail(c, "lexer error"); }
            if (arrow) {
                ok = directClosure(c, d);
                c->depth--;
                return ok && !c->why && !c->hard;
            }
        }
    }
    if (s->token.value == '[' || s->token.value == '{') {
        int bits;
        if (jsParseSkipParensToken(s, &bits, FALSE) == '=') {
            /* an assignment pattern: the value stays in temp d as the result */
            int i0 = c->D->ninsts, n;
            DInst *block;
            if (!directPat(c, d + 1, 0)) { c->depth--; return false; }
            block = directCut(c, i0, &n);
            if (c->hard || c->why) { c->context->Free(block); c->depth--; return false; }
            if (!directNext(c) || !directAssign(c, d)) { c->context->Free(block); c->depth--; return false; }
            directOperation(c, IROp::mov_any, directTemporary(c, d + 1), t);
            ok = directPaste(c, block, n);
            directSetty(c, d, JSStaticType::JS_TYPE_NONE);
            c->lv.kind = 0; c->lastKind = 0;
            c->depth--;
            return ok;
        }
    }
    ok = directCondition(c, d);
    token = s->token.value;
    uint32_t oppos = (uint32_t)(s->token.pointer - s->buf_start) + 1;
    if (ok && (token == '=' || (token >= TOK_MUL_ASSIGN && token <= TOK_DOUBLE_QUESTION_MARK_ASSIGN))) {
        IROp cop = directCompoundOperation(token);
        JSCodegen *D = c->D;
        uint32_t savedStackPointer = c->storePosition;
        c->storePosition = c->lv.kind >= 1 ? c->lv.position : 0;
        struct SpRestore { DCtx *c; uint32_t v; ~SpRestore() { c->storePosition = v; } } stackPointerRestore = { c, savedStackPointer };
        if (!directLvalueValid(c, d) && c->callEnd == (uint32_t)D->ninsts &&
            (token == '=' || token == TOK_PLUS_ASSIGN || cop != IROp::nop)) {
            directCallTargetThrow(c, t);
            ok = directNext(c) && directAssign(c, d + 1);
            directSetty(c, d, JSStaticType::JS_TYPE_NONE);
        } else if (!directLvalueValid(c, d)) {
            ok = directBail(c, "bad assignment target");
        } else if (token != '=' && cop == IROp::nop) {
            /* a &&= b, a ||= b and a ??= b store only if the left side does not decide */
            DInst *g = &D->instructions[D->ninsts - 1];
            uint32_t lshort = directLabel(c);
            if (!directNext(c)) {
                ok = false;
            } else if (c->lv.kind == 1 && hasWithScope(c->functionDefinition, (int)g->b)) {
                JSAtom atom = (JSAtom)g->imm;
                bool parenlhs = c->parenLvalueEnd == (uint32_t)D->ninsts;
                g->c = 3;
                directOperation(c, IROp::getrefv_any, directTemporary(c, d + 2), t, directTemporary(c, d + 1));
                directLogicSkip(c, token, directTemporary(c, d + 2), lshort);
                ok = directAssign(c, d + 2);
                if (ok) {
                    if (!parenlhs)
                        directNameAnon(c, d + 2, atom);
                    directOperation(c, IROp::putrefv_any, t, directTemporary(c, d + 1), directTemporary(c, d + 2));
                    directBind(c, lshort);
                    directOperation(c, IROp::mov_any, t, directTemporary(c, d + 2));
                    directSetty(c, d, JSStaticType::JS_TYPE_NONE);
                }
            } else if (c->lv.kind == 1) {
                JSAtom atom = (JSAtom)g->imm;
                int scope = (int)g->b;
                bool parenlhs = c->parenLvalueEnd == (uint32_t)D->ninsts;
                directLogicSkip(c, token, t, lshort);
                ok = directAssign(c, d);
                if (ok) {
                    if (!parenlhs)
                        directNameAnon(c, d, atom);
                    DInst *p = directNew(c, 0, DK_VPUT);
                    p->a = t; p->imm = (int32_t)atom; p->b = (uint32_t)scope; p->c = 0;
                    directNanosecondsMirror(c, atom, d + 1);
                    directBind(c, lshort);
                    directSetty(c, d, JSStaticType::JS_TYPE_NONE);
                }
            } else if (c->lv.kind == 2) {
                uint32_t k = g->k; bool pv = g->op == (uint16_t)IROp::getpriv_any;
                g->a = directTemporary(c, d + 1);
                directLogicSkip(c, token, directTemporary(c, d + 1), lshort);
                ok = directAssign(c, d + 1);
                if (ok) {
                    directSetm(c, pv, t, directTemporary(c, d + 1), k);
                    directBind(c, lshort);
                    directOperation(c, IROp::mov_any, t, directTemporary(c, d + 1));
                    directSetty(c, d, JSStaticType::JS_TYPE_NONE);
                }
            } else if (c->lv.kind == 3 && directGetidxRmw(c, d)) {
                g = &D->instructions[D->ninsts - 1];
                g->a = directTemporary(c, d + 2);
                directLogicSkip(c, token, directTemporary(c, d + 2), lshort);
                ok = directAssign(c, d + 2);
                if (ok) {
                    directOperation(c, IROp::setidx_any, t, directTemporary(c, d + 1), directTemporary(c, d + 2));
                    directBind(c, lshort);
                    directOperation(c, IROp::mov_any, t, directTemporary(c, d + 2));
                    directSetty(c, d, JSStaticType::JS_TYPE_NONE);
                }
            } else if (c->lv.kind == 5 && g->op == (uint16_t)IROp::getsuperval_any) {
                g->a = directTemporary(c, d + 3);
                directLogicSkip(c, token, directTemporary(c, d + 3), lshort);
                ok = directAssign(c, d + 3);
                if (ok) {
                    directOperation(c, IROp::putsuperval_any, t);
                    directBind(c, lshort);
                    directOperation(c, IROp::mov_any, t, directTemporary(c, d + 3));
                    directSetty(c, d, JSStaticType::JS_TYPE_NONE);
                }
            } else {
                ok = directBail(c, "logical assignment to an index");
            }
        } else if (!directNext(c)) {
            ok = false;
        } else if (c->lv.kind == 1) {
            DInst *g = &D->instructions[D->ninsts - 1];
            JSAtom atom = (JSAtom)g->imm;
            int scope = (int)g->b;
            JSStaticType tt = (JSStaticType)g->argumentCount;
            bool withref = false;
            if (hasWithScope(c->functionDefinition, scope)) {
                /* the reference is resolved before the right side runs */
                bool parenlhs = c->parenLvalueEnd == (uint32_t)D->ninsts;
                g->c = 3;
                withref = true;
                if (token == '=') {
                    ok = directAssign(c, d + 2);
                    if (ok && !parenlhs)
                        directNameAnon(c, d + 2, atom);
                } else {
                    directOperation(c, IROp::getrefv_any, directTemporary(c, d + 2), t, directTemporary(c, d + 1));
                    ok = directAssign(c, d + 3);
                    if (ok)
                        directBinvalAt(c, oppos, cop, directTemporary(c, d + 2), directTemporary(c, d + 3), JSStaticType::JS_TYPE_NONE, directTy(c, d + 3));
                }
                if (ok) {
                    directOperation(c, IROp::putrefv_any, t, directTemporary(c, d + 1), directTemporary(c, d + 2));
                    directOperation(c, IROp::mov_any, t, directTemporary(c, d + 2));
                    directSetty(c, d, JSStaticType::JS_TYPE_NONE);
                }
            } else if (token == '=') {
                bool parenlhs = c->parenLvalueEnd == (uint32_t)D->ninsts;
                D->ninsts--; /* no read of the old value */
                ok = directAssign(c, d);
                if (ok && !parenlhs)
                    directNameAnon(c, d, atom);
            } else {
                ok = directAssign(c, d + 1);
                if (ok)
                    directSetty(c, d, directBinvalAt(c, oppos, cop, t, directTemporary(c, d + 1), directTy(c, d), directTy(c, d + 1)));
            }
            if (ok && !withref && tt == JSStaticType::JS_TYPE_I32)
                directSetty(c, d, JSStaticType::JS_TYPE_I32); /* the checked value of an i32 variable */
            if (ok && !withref) {
                DInst *p = directNew(c, 0, DK_VPUT);
                p->a = t; p->imm = (int32_t)atom; p->b = (uint32_t)scope; p->c = 0;
                directNanosecondsMirror(c, atom, d + 2);
            }
        } else if (c->lv.kind == 2) {
            DInst *g = &D->instructions[D->ninsts - 1];
            uint32_t k = g->k; bool pv = g->op == (uint16_t)IROp::getpriv_any;
            if (token == '=') {
                D->ninsts--;
                ok = directAssign(c, d + 1);
                if (ok) {
                    directSetm(c, pv, t, directTemporary(c, d + 1), k);
                    directOperation(c, IROp::mov_any, t, directTemporary(c, d + 1));
                    directSetty(c, d, directTy(c, d + 1));
                }
            } else {
                g->a = directTemporary(c, d + 1);
                directSetty(c, d + 1, JSStaticType::JS_TYPE_NONE);
                ok = directAssign(c, d + 2);
                if (ok) {
                    directSetty(c, d + 1, directBinvalAt(c, oppos, cop, directTemporary(c, d + 1), directTemporary(c, d + 2),
                                               directTy(c, d + 1), directTy(c, d + 2)));
                    directSetm(c, pv, t, directTemporary(c, d + 1), k);
                    directOperation(c, IROp::mov_any, t, directTemporary(c, d + 1));
                    directSetty(c, d, directTy(c, d + 1));
                }
            }
        } else if (c->lv.kind == 5) {
            DInst *g = &D->instructions[D->ninsts - 1];
            if (token == '=') {
                D->ninsts--;
                ok = directAssign(c, d + 3);
            } else {
                g->a = directTemporary(c, d + 3);
                directSetty(c, d + 3, JSStaticType::JS_TYPE_NONE);
                ok = directAssign(c, d + 4);
                if (ok)
                    directSetty(c, d + 3, directBinvalAt(c, oppos, cop, directTemporary(c, d + 3), directTemporary(c, d + 4),
                                               JSStaticType::JS_TYPE_NONE, directTy(c, d + 4)));
            }
            if (ok) {
                directOperation(c, IROp::putsuperval_any, t);
                directOperation(c, IROp::mov_any, t, directTemporary(c, d + 3));
                directSetty(c, d, directTy(c, d + 3));
            }
        } else if (c->lv.kind == 3 && token == '=') {
            JSStaticType lo = c->lvalueObject, li = c->lvalueIndex;
            D->ninsts--;
            ok = directAssign(c, d + 2);
            if (ok) {
                JSStaticType tv = directTy(c, d + 2);
                if (c->types && li == JSStaticType::JS_TYPE_I32 && lo == JSStaticType::JS_TYPE_F64ARR && tpIsNumber(tv)) {
                    directOperation(c, IROp::unbox_i32, D_TI(0), directTemporary(c, d + 1));
                    directOperation(c, IROp::unbox_f64, D_TF(0), directTemporary(c, d + 2));
                    directOperation(c, IROp::setel_f64, t, D_TI(0), D_TF(0));
                } else if (c->types && li == JSStaticType::JS_TYPE_I32 && lo == JSStaticType::JS_TYPE_I32ARR && tv == JSStaticType::JS_TYPE_I32) {
                    directOperation(c, IROp::unbox_i32, D_TI(0), directTemporary(c, d + 1));
                    directOperation(c, IROp::unbox_i32, D_TI(1), directTemporary(c, d + 2));
                    directOperation(c, IROp::setel_i32, t, D_TI(0), D_TI(1));
                } else {
                    directOperation(c, IROp::setidx_any, t, directTemporary(c, d + 1), directTemporary(c, d + 2));
                }
                directOperation(c, IROp::mov_any, t, directTemporary(c, d + 2));
                directSetty(c, d, directTy(c, d + 2));
            }
        } else if (c->lv.kind == 3 && directGetidxRmw(c, d)) {
            DInst *g = &D->instructions[D->ninsts - 1];
            g->a = directTemporary(c, d + 2);
            directSetty(c, d + 2, JSStaticType::JS_TYPE_NONE);
            ok = directAssign(c, d + 3);
            if (ok) {
                directSetty(c, d + 2, directBinvalAt(c, oppos, cop, directTemporary(c, d + 2), directTemporary(c, d + 3),
                                           JSStaticType::JS_TYPE_NONE, directTy(c, d + 3)));
                directOperation(c, IROp::setidx_any, t, directTemporary(c, d + 1), directTemporary(c, d + 2));
                directOperation(c, IROp::mov_any, t, directTemporary(c, d + 2));
                directSetty(c, d, JSStaticType::JS_TYPE_NONE);
            }
        } else {
            ok = directBail(c, "compound assignment to an index");
        }
        c->lv.kind = 0; c->lastKind = 0;
    }
    c->depth--;
    return ok && !c->hard && !c->why;
}

static bool directExpression(DCtx *c, int d)
{
    bool comma = false;
    D_TRY(directAssign(c, d));
    while (c->s->token.value == ',') {
        comma = true;
        if (!directNext(c))
            return false;
        D_TRY(directAssign(c, d));
    }
    c->expressionComma = comma;
    return true;
}

/* ---- statements ---- */

static bool directParenExpression(DCtx *c, int d)
{
    D_TRY(directExpect(c, '('));
    D_TRY(directExpression(c, d));
    return directExpect(c, ')');
}

/* leaving a scope detaches the closures of its captured variables */
static void directLeave(DCtx *c, int scope)
{
    DInst *in = directNew(c, 0, DK_LEAVE);
    in->imm = scope;
}

static void directPopScope(DCtx *c, int prev)
{
    directLeave(c, c->currentScope);
    c->currentScope = prev;
}

static int directPushScope(DCtx *c)
{
    int scope = c->nextScope++;
    int prev = c->currentScope;
    c->currentScope = scope;
    directScopeEnter(c, scope);
    return prev;
}

/* the code emitted since instruction i0 is taken out so that it can be put back after the code
   of an expression that comes later in the source but runs first */
static DInst *directCut(DCtx *c, int i0, int *pn)
{
    int n = c->D->ninsts - i0;
    DInst *block = NULL;
    *pn = n;
    if (n > 0) {
        block = (DInst *)c->context->Malloc((size_t)n * sizeof(DInst));
        if (!block) {
            c->hard = true;
            directBail(c, "out of memory");
            *pn = 0;
            return NULL;
        }
        memcpy(block, c->D->instructions + i0, (size_t)n * sizeof(DInst));
        c->D->ninsts = i0;
    }
    return block;
}

static bool directPaste(DCtx *c, DInst *block, int n)
{
    for (int i = 0; i < n && !c->hard && !c->why; i++) {
        DInst *in = directNew(c, 0, DK_PLAIN);
        *in = block[i];
    }
    c->context->Free(block);
    c->boundAt = -1;
    c->anonAt = -1;
    return !c->hard && !c->why;
}

/* the target of a destructuring element whose value is in temp V: a variable, or a nested
   pattern, followed by an optional default value. `name` is a shorthand property name
   that was already read. */
/* in a with statement the binding of a variable target is resolved before the value is read:
   the reference goes to temps V + 1, V + 2 */
static void directPatPreref(DCtx *c, int V, int mode, JSAtom name)
{
    JSParseState *s = c->s;
    c->preref = false;
    c->plainTimeKind = 0;
    if (mode != 0)
        return;
    if (name == JS_ATOM_NULL) {
        int nt;
        if (s->token.value == '[' || s->token.value == '{') {
            int after = jsParseSkipParensToken(s, NULL, FALSE);
            if (after == ',' || after == '=' || after == '}' || after == ']')
                return;
            nt = 0;
        } else
        nt = s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved ? peekToken(s, FALSE) : 0;
        if (nt == 0 || (nt != ',' && nt != '=' && nt != '}' && nt != ']')) {
            /* a property of an object: its reference is made before the value is read */
            DInst *g;
            if (!directPostfix(c, V + 1))
                return;
            g = c->D->ninsts > 0 ? &c->D->instructions[c->D->ninsts - 1] : NULL;
            if (directLvalueValid(c, V + 1) && c->lv.kind == 2 && g && g->kind == DK_PLAIN &&
                (g->op == (uint16_t)IROp::getf_any || g->op == (uint16_t)IROp::getpriv_any) &&
                g->a == directTemporary(c, V + 1) && g->b == g->a) {
                c->plainTimeRo = V + 1;
                c->plainTimeKind = 2; c->plainTimeK = g->k; c->plainTimePv = g->op == (uint16_t)IROp::getpriv_any;
                c->D->ninsts--;
            } else if (directLvalueValid(c, V + 1) && c->lv.kind == 1 && g && g->kind == DK_VGET && g->c == 0 &&
                       !hasWithScope(c->functionDefinition, (int)g->b)) {
                /* a variable in parentheses */
                c->plainTimeRo = V + 1;
                c->plainTimeKind = 1;
                c->plainTimeK = (uint32_t)g->imm;
                c->D->ninsts--;
            } else if (directLvalueValid(c, V + 1) && c->lv.kind == 3 && directLastGetidx(c, V + 1)) {
                c->plainTimeRo = V + 1;
                c->plainTimeKind = 3;
                c->D->ninsts--;
            } else if (directLvalueValid(c, V + 1) && c->lv.kind == 5 && g && g->kind == DK_PLAIN &&
                       g->op == (uint16_t)IROp::getsuperval_any) {
                /* super.x or super[k]: the operands stay in V + 1 .. V + 3, the value goes to V + 4 */
                c->plainTimeRo = V + 1;
                c->plainTimeKind = 4;
                c->D->ninsts--;
                directTemporary(c, V + 4);
            } else {
                directBail(c, "destructuring target");
            }
            c->lv.kind = 0; c->lastKind = 0;
            directTemporary(c, V + 2);
            return;
        }
        if (!hasWithScope(c->functionDefinition, c->currentScope))
            return;
        name = s->token.u.identifier.atom;
    } else if (!hasWithScope(c->functionDefinition, c->currentScope))
        return;
    directAtom(c, name);
    directVget(c, directTemporary(c, V + 1), name, 3);
    directTemporary(c, V + 2);
    c->preref = true;
}

static bool directPatTarget(DCtx *c, int V, int mode, JSAtom name)
{
    JSParseState *s = c->s;
    if (name == JS_ATOM_NULL && !c->plainTimeKind && (s->token.value == '[' || s->token.value == '{')) {
        int i0 = c->D->ninsts, n;
        DInst *block;
        int after = jsParseSkipParensToken(s, NULL, FALSE);
        if (after != ',' && after != '=' && after != '}' && after != ']')
            return directBail(c, "destructuring target");
        D_TRY(directPat(c, V, mode));
        block = directCut(c, i0, &n);
        if (c->hard || c->why) { c->context->Free(block); return false; }
        if (s->token.value == '=') {
            uint32_t lskip = directLabel(c);
            directOperation(c, IROp::isundef_any, D_BT, directTemporary(c, V));
            directJump(c, IROp::jfalse_boolean, D_BT, lskip);
            if (!directNext(c) || !directAssign(c, V)) { c->context->Free(block); return false; }
            directBind(c, lskip);
        }
        return directPaste(c, block, n);
    }
    if (c->plainTimeKind) {
        int kind = c->plainTimeKind;
        c->plainTimeKind = 0;
        if (s->token.value == '=') {
            uint32_t lhas = directLabel(c);
            directOperation(c, IROp::isundef_any, D_BT, directTemporary(c, V));
            directJump(c, IROp::jfalse_boolean, D_BT, lhas);
            D_TRY(directNext(c));
            int dv = kind == 4 ? V + 5 : V + 3;
            D_TRY(directAssign(c, dv));
            directOperation(c, IROp::mov_any, directTemporary(c, V), directTemporary(c, dv));
            directBind(c, lhas);
        }
        if (kind == 4) {
            directOperation(c, IROp::mov_any, directTemporary(c, c->plainTimeRo + 3), directTemporary(c, V));
            directOperation(c, IROp::putsuperval_any, directTemporary(c, c->plainTimeRo));
            return true;
        }
        if (kind == 1) {
            directVput(c, directTemporary(c, V), (JSAtom)c->plainTimeK, 0);
            return true;
        }
        if (kind == 2)
            directSetm(c, c->plainTimePv, directTemporary(c, c->plainTimeRo), directTemporary(c, V), c->plainTimeK);
        else
            directOperation(c, IROp::setidx_any, directTemporary(c, c->plainTimeRo), directTemporary(c, c->plainTimeRo + 1), directTemporary(c, V));
        return true;
    }
    if (name == JS_ATOM_NULL) {
        if (s->token.value != TOK_IDENT || s->token.u.identifier.isReserved)
            return directBail(c, "destructuring target");
        name = s->token.u.identifier.atom;
        {
            int nt = peekToken(s, FALSE);
            if (nt != ',' && nt != '=' && nt != '}' && nt != ']')
                return directBail(c, "destructuring target");
        }
        directAtom(c, name);
        D_TRY(directNext(c));
    }
    directNoteName(c, name);
    bool withref = mode == 0 && hasWithScope(c->functionDefinition, c->currentScope);
    if (s->token.value == '=') {
        uint32_t lhas = directLabel(c);
        directOperation(c, IROp::isundef_any, D_BT, directTemporary(c, V));
        directJump(c, IROp::jfalse_boolean, D_BT, lhas);
        D_TRY(directNext(c));
        D_TRY(directAssign(c, V));
        directNameAnon(c, V, name);
        directBind(c, lhas);
    }
    if (mode == 0 && directNanosecondsMirrorArgument(c, name) != JS_ATOM_NULL)
        return directBail(c, "namespace destructuring");
    if (withref) {
        /* the reference is resolved here, after the value was read */
        if (!c->preref)
            directVget(c, directTemporary(c, V + 1), name, 3);
        c->preref = false;
        directOperation(c, IROp::putrefv_any, directTemporary(c, V + 1), directTemporary(c, V + 2), directTemporary(c, V));
        return true;
    }
    directVput(c, directTemporary(c, V), name, mode);
    return true;
}

/* a destructuring pattern at the current token ('[' or '{'); the value is in temp d and the
   temps above d are used. mode: 0 assigns (var and plain assignment), 1 initialises (let, const) */
static bool directPat(DCtx *c, int d, int mode)
{
    JSParseState *s = c->s;
    if (d > 110 || c->tdepth > 12)
        return directBail(c, "destructuring too deep");
    if (s->token.value == '{') {
        int bits = 0, X = -1, b = d + 1;
        jsParseSkipParensToken(s, &bits, FALSE);
        if (bits & SKIP_HAS_ELLIPSIS) {
            X = d + 1; b = d + 2;
            directOperation(c, IROp::new_object, directTemporary(c, X));
        }
        D_TRY(directNext(c));
        directOperation(c, IROp::chkcoerce_any, directTemporary(c, d));
        while (s->token.value != '}') {
            JSAtom atom = JS_ATOM_NULL, shorthand = JS_ATOM_NULL;
            bool computed = false;
            if (s->token.value == TOK_ELLIPSIS) {
                JSAtom name;
                if (X < 0)
                    return directBail(c, "object rest");
                D_TRY(directNext(c));
                if (s->token.value != TOK_IDENT || s->token.u.identifier.isReserved || peekToken(s, FALSE) != '}') {
                    /* a property of an object */
                    directPatPreref(c, b, mode, JS_ATOM_NULL);
                    D_TRY(!c->why && !c->hard);
                    if (!c->plainTimeKind)
                        return directBail(c, "rest target");
                    if (s->token.value != '}')
                        return directBail(c, "rest must be last");
                    directOperation(c, IROp::copyrest_any, directTemporary(c, b), directTemporary(c, d), directTemporary(c, X));
                    return directPatTarget(c, b, mode, JS_ATOM_NULL) && directExpect(c, '}');
                }
                name = s->token.u.identifier.atom;
                directNoteName(c, name);
                directAtom(c, name);
                D_TRY(directNext(c));
                if (s->token.value != '}')
                    return directBail(c, "rest must be last");
                directOperation(c, IROp::copyrest_any, directTemporary(c, b), directTemporary(c, d), directTemporary(c, X));
                directVput(c, directTemporary(c, b), name, mode);
                break;
            }
            if (s->token.value == TOK_IDENT) {
                atom = directAtom(c, s->token.u.identifier.atom);
                if (!s->token.u.identifier.isReserved)
                    shorthand = atom;
                D_TRY(directNext(c));
            } else if (s->token.value == TOK_STRING) {
                D_TRY(directStringAtom(c, &atom));
                D_TRY(directNext(c));
            } else if (tokenIsIdentifier(s->token.value)) {
                atom = directAtom(c, s->token.u.identifier.atom); /* a keyword */
                D_TRY(directNext(c));
            } else if (s->token.value == TOK_NUMBER) {
                JSValue v = s->token.u.number.value;
                computed = true;
                if (v.tag() == JS_TAG_INT) {
                    directLdkInt(c, directTemporary(c, b), v.as_int());
                } else if (JS_TAG_IS_FLOAT64(v.tag())) {
                    int index = constantPoolAdd(s, v);
                    if (index < 0) {
                        c->hard = true;
                        return directBail(c, "out of memory");
                    }
                    directLdkConstantPool(c, directTemporary(c, b), index);
                } else if (v.tag() == JS_TAG_BIG_INT || v.tag() == JS_TAG_SHORT_BIG_INT) {
                    int index = constantPoolAdd(s, c->context->DupValue(v));
                    if (index < 0) {
                        c->hard = true;
                        return directBail(c, "out of memory");
                    }
                    directLdkConstantPool(c, directTemporary(c, b), index);
                } else {
                    return directBail(c, "pattern property name");
                }
                D_TRY(directNext(c));
                directOperation(c, IROp::tokey_any, directTemporary(c, b), directTemporary(c, b), directTemporary(c, d));
            } else if (s->token.value == '[') {
                computed = true;
                D_TRY(directNext(c));
                D_TRY(directAssign(c, b));
                D_TRY(directExpect(c, ']'));
                directOperation(c, IROp::tokey_any, directTemporary(c, b), directTemporary(c, b), directTemporary(c, d));
            } else {
                return directBail(c, "pattern property name");
            }
            if (s->token.value == ':') {
                shorthand = JS_ATOM_NULL;
                D_TRY(directNext(c));
            } else if (shorthand == JS_ATOM_NULL) {
                return directBail(c, "pattern property");
            } else {
                directNoteName(c, shorthand);
            }
            if (computed) {
                if (X >= 0) {
                    directOperation(c, IROp::ld_null_any, directTemporary(c, b + 1));
                    directOperation(c, IROp::defidx_any, directTemporary(c, X), directTemporary(c, b), directTemporary(c, b + 1));
                }
                directPatPreref(c, b, mode, shorthand);
                directOperation(c, IROp::getidx_any, directTemporary(c, b), directTemporary(c, d), directTemporary(c, b));
            } else {
                if (X >= 0) {
                    directOperation(c, IROp::ld_null_any, directTemporary(c, b));
                    directK(c, IROp::deff_any, directTemporary(c, X), directTemporary(c, b), directConst(c, ConstKind::atom, atom));
                }
                directPatPreref(c, b, mode, shorthand);
                directK(c, IROp::getf_any, directTemporary(c, b), directTemporary(c, d), directConst(c, ConstKind::atom, atom));
            }
            D_TRY(directPatTarget(c, b, mode, shorthand));
            if (s->token.value == '}')
                break;
            D_TRY(directExpect(c, ','));
        }
        return directExpect(c, '}');
    }
    if (s->token.value == '[') {
        int I = d + 1, E = d + 3, V = d + 4;
        uint32_t lexc = directLabel(c), lend = directLabel(c);
        D_TRY(directNext(c));
        directOperation(c, IROp::forof_start, directTemporary(c, I), directTemporary(c, d));
        directTemporary(c, I + 1);
        directTemporary(c, V + 2);
        if (c->nits >= 15) return directBail(c, "pattern too deep");
        directJump(c, IROp::settry, directTemporary(c, E), lexc);
        c->tdepth++;
        /* a return from a generator at a yield inside the pattern closes the iterator */
        c->its[c->nits].level = c->tdepth;
        c->its[c->nits].isAsync = false;
        c->its[c->nits++].reg = I;
        while (s->token.value != ']') {
            uint32_t ln = directLabel(c);
            DInst *nx;
            if (s->token.value == ',') {
                nx = directNew(c, (uint16_t)IROp::forof_next, DK_PLAIN);
                nx->a = directTemporary(c, V); nx->b = directTemporary(c, I); nx->label = ln;
                directBind(c, ln);
                D_TRY(directNext(c));
                continue;
            }
            if (s->token.value == TOK_ELLIPSIS) {
                uint32_t lloop = directLabel(c), ldn = directLabel(c);
                D_TRY(directNext(c));
                c->plainTimeKind = 0;
                if (mode == 0) {
                    int nt = s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved ? peekToken(s, FALSE) : 0;
                    if (nt != ']') {
                        /* the property of an object is resolved first */
                        directPatPreref(c, V + 2, mode, JS_ATOM_NULL);
                        D_TRY(!c->why && !c->hard);
                    }
                }
                directCall(c, IROp::arrayfrom, directTemporary(c, V), directTemporary(c, V), IR_NO_REG, directTemporary(c, V), 0);
                directLdkInt(c, directTemporary(c, V + 1), 0);
                directBind(c, lloop);
                nx = directNew(c, (uint16_t)IROp::forof_next, DK_PLAIN);
                nx->a = directTemporary(c, V + 2); nx->b = directTemporary(c, I); nx->label = ldn;
                directOperation(c, IROp::arrpush, directTemporary(c, V), directTemporary(c, V + 2));
                directJump(c, IROp::jmp, IR_NO_REG, lloop);
                directBind(c, ldn);
                D_TRY(directPatTarget(c, V, mode, JS_ATOM_NULL));
                if (s->token.value != ']')
                    return directBail(c, "rest must be last");
                break;
            }
            directPatPreref(c, V, mode, JS_ATOM_NULL);
            nx = directNew(c, (uint16_t)IROp::forof_next, DK_PLAIN);
            nx->a = directTemporary(c, V); nx->b = directTemporary(c, I); nx->label = ln;
            directBind(c, ln);
            D_TRY(directPatTarget(c, V, mode, JS_ATOM_NULL));
            if (s->token.value == ']')
                break;
            D_TRY(directExpect(c, ','));
        }
        D_TRY(directNext(c));
        directOperation(c, IROp::endtry, IR_NO_REG);
        c->tdepth--; c->nits--;
        directOperation(c, IROp::iterclose, directTemporary(c, I));
        directJump(c, IROp::jmp, IR_NO_REG, lend);
        directBind(c, lexc);
        directOperation(c, IROp::iterclose_throw, directTemporary(c, I), directTemporary(c, E));
        directBind(c, lend);
        return true;
    }
    return directBail(c, "pattern");
}

/* var, let and const declarations; the keyword token has been consumed */
static bool directVariable(DCtx *c, int token)
{
    JSParseState *s = c->s;
    for (;;) {
        JSAtom atom;
        if (s->token.value == '[' || s->token.value == '{') {
            /* a pattern: its code is made first, as the stack path does, and runs after the value */
            int i0 = c->D->ninsts, n;
            DInst *block;
            D_TRY(directPat(c, c->base, token == TOK_VAR ? 0 : 1));
            block = directCut(c, i0, &n);
            if (c->hard || c->why) { c->context->Free(block); return false; }
            if (s->token.value != '=') { c->context->Free(block); return directBail(c, "pattern without value"); }
            if (!directNext(c) || !directAssign(c, c->base)) { c->context->Free(block); return false; }
            D_TRY(directPaste(c, block, n));
            if (s->token.value == ',') {
                D_TRY(directNext(c));
                continue;
            }
            break;
        }
        if (s->token.value != TOK_IDENT || s->token.u.identifier.isReserved)
            return directBail(c, "unsupported declaration");
        atom = s->token.u.identifier.atom;
        directNoteName(c, atom);
        directAtom(c, atom);
        D_TRY(directNext(c));
        if (s->token.value == '!' && c->types && !s->gotLf && peekToken(s, FALSE) == ':')
            D_TRY(directNext(c));
        if (s->token.value == ':') {
            /* the annotation was parsed by the stack path, which gave the variable its type */
            if (!c->types)
                return directBail(c, "type annotation");
            if (jsSkipColonType(s)) {
                c->hard = true;
                return directBail(c, "bad type");
            }
        }
        if (s->token.value == '=') {
            uint32_t t = directTemporary(c, c->base);
            if (token == TOK_VAR && hasWithScope(c->functionDefinition, c->currentScope)) {
                /* the binding is resolved before the value */
                directVget(c, t, atom, 3);
                D_TRY(directNext(c));
                D_TRY(directAssign(c, c->base + 2));
                directNameAnon(c, c->base + 2, atom);
                directOperation(c, IROp::putrefv_any, t, directTemporary(c, c->base + 1), directTemporary(c, c->base + 2));
            } else {
                D_TRY(directNext(c));
                D_TRY(directAssign(c, c->base));
                directNameAnon(c, c->base, atom);
                directVput(c, t, atom, token == TOK_VAR ? 0 : 1);
            }
        } else if (s->token.value == ',' || s->token.value == ';' || s->token.value == '}' || s->token.value == TOK_EOF || s->gotLf) {
            if (token == TOK_CONST)
                return directBail(c, "const without value");
            if (token == TOK_LET) {
                directOperation(c, IROp::ld_undef, directTemporary(c, c->base));
                directVput(c, directTemporary(c, c->base), atom, 1);
            }
        } else {
            return directBail(c, "unsupported declaration");
        }
        if (s->token.value == ',') {
            D_TRY(directNext(c));
            continue;
        }
        break;
    }
    return true;
}

static void directSetCode(DCtx *c, int F, int code)
{
    directK(c, IROp::ldk_any, directTemporary(c, F), IR_NO_REG,
        directConst(c, ConstKind::value, irValue(IR_VAL_INT, code)));
}

/* return of the value in register t from inside a try with a finally block: the
   value is kept and the block runs first */
static bool directRedirectReturn(DCtx *c, uint32_t t)
{
    DFin *f = &c->fins[c->nfins - 1];
    directUnwind(c, f->tdepth0);
    directOperation(c, IROp::mov_any, directTemporary(c, f->X), t);
    directSetCode(c, f->F, 2);
    directJump(c, IROp::jmp, IR_NO_REG, f->lc);
    f->hasReturnValue = true;
    return true;
}

/* the final return of the value in register t, once every finally block has run */
static bool directFinalReturn(DCtx *c, uint32_t t)
{
    if (c->fin > 0)
        return directRedirectReturn(c, t);
    if (c->nits > 0 || (c->tdepth > 0 && c->functionDefinition->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR))
        directUnwind(c, 0); /* the check of the returned value must not be caught by the try blocks left */
    if (c->functionDefinition->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR) {
        /* an object is returned as is, undefined returns this, anything else is an error */
        uint32_t u = directTemporary(c, (int)t + 1), lret = directLabel(c);
        directOperation(c, IROp::chkctorret_any, u, t);
        directJump(c, IROp::jfalse_any, u, lret);
        directVget(c, t, JS_ATOM_this, 0);
        c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
        directBind(c, lret);
    }
    directOperation(c, c->functionDefinition->functionKind != JS_FUNC_NORMAL ? IROp::retasync : IROp::ret_any, t);
    return true;
}

/* jump to the break or continue target of loop li, through the finally blocks left */
static bool directEmitJump(DCtx *c, int li, bool isBreak)
{
    DLoop *target = &c->loops[li];
    int kind = isBreak ? 1 : 2;
    if (c->fin > target->fin) {
        DFin *f = &c->fins[c->nfins - 1];
        int k;
        for (k = 0; k < f->npend; k++)
            if (f->pend[k].kind == kind && f->pend[k].li == li)
                break;
        if (k == f->npend) {
            if (k >= 6)
                return directBail(c, "too many jumps out of try-finally");
            f->pend[k].kind = kind; f->pend[k].li = li; f->npend++;
        }
        for (int sc = c->currentScope; sc > f->scope; sc = c->functionDefinition->scopes[sc].parent)
            directLeave(c, sc);
        directUnwind(c, f->tdepth0);
        directSetCode(c, f->F, 3 + k);
        directJump(c, IROp::jmp, IR_NO_REG, f->lc);
        return true;
    }
    for (int sc = c->currentScope; sc > target->scope; sc = c->functionDefinition->scopes[sc].parent)
        directLeave(c, sc);
    directUnwind(c, isBreak ? target->tdepth : target->ctdepth);
    directJump(c, IROp::jmp, IR_NO_REG, isBreak ? target->brk : target->cont);
    return true;
}

/* yield* operand: the delegation loop of the generator protocol. The iterator is in temp d
   (next method in d + 1), the received value in d + 2, the done/missing flag in d + 3 */
static bool directSuspendReturn(DCtx *c, uint32_t t);
static bool directYieldStar(DCtx *c, int d)
{
    bool as = c->functionDefinition->functionKind == JS_FUNC_ASYNC_GENERATOR;
    uint32_t I = directTemporary(c, d), V = directTemporary(c, d + 2), R = directTemporary(c, d + 3), K = directTemporary(c, d + 4);
    uint32_t lloop = directLabel(c), lyield = directLabel(c), lnext = directLabel(c), lthrow = directLabel(c);
    uint32_t lret1 = directLabel(c), lthrow1 = directLabel(c), lthrow2 = directLabel(c);
    JSAtom aDone = directAtom(c, JS_ATOM_done), aValue = directAtom(c, JS_ATOM_value);
    auto awaitV = [&]() {
        if (as) {
            directImm(c, IROp::susp, V, IR_NO_REG, 0);
            directOperation(c, IROp::recv_any, V);
        }
    };
    directTemporary(c, d + 1);
    if (!directAssign(c, d))
        return false;
    directOperation(c, as ? IROp::forawait_start : IROp::forof_start, I, I);
    directOperation(c, IROp::ld_undef, V);
    directBind(c, lloop);
    directOperation(c, IROp::iternext_any, V, I);
    awaitV();
    directOperation(c, IROp::chkiterobj, V);
    directK(c, IROp::getf_any, R, V, directConst(c, ConstKind::atom, aDone));
    directJump(c, IROp::jfalse_any, R, lyield);
    directJump(c, IROp::jmp, IR_NO_REG, lnext);
    directBind(c, lyield);
    if (as)
        directK(c, IROp::getf_any, V, V, directConst(c, ConstKind::atom, aValue));
    directImm(c, IROp::susp, V, IR_NO_REG, 2);
    directOperation(c, IROp::recv2_any, V, R);
    directJump(c, IROp::jfalse_any, R, lloop);
    directLdkInt(c, K, 2);
    directOperation(c, IROp::seq_any, D_BT, R, K);
    directJump(c, IROp::jtrue_boolean, D_BT, lthrow);
    /* return */
    awaitV();
    directImm(c, IROp::itercall_any, V, I, 0);
    directJump(c, IROp::jtrue_any, R, lret1);
    awaitV();
    directOperation(c, IROp::chkiterobj, V);
    directK(c, IROp::getf_any, R, V, directConst(c, ConstKind::atom, aDone));
    directJump(c, IROp::jfalse_any, R, lyield);
    directK(c, IROp::getf_any, V, V, directConst(c, ConstKind::atom, aValue));
    directBind(c, lret1);
    if (!directSuspendReturn(c, V))
        return false;
    /* throw */
    directBind(c, lthrow);
    directImm(c, IROp::itercall_any, V, I, 1);
    directJump(c, IROp::jtrue_any, R, lthrow1);
    awaitV();
    directOperation(c, IROp::chkiterobj, V);
    directK(c, IROp::getf_any, R, V, directConst(c, ConstKind::atom, aDone));
    directJump(c, IROp::jfalse_any, R, lyield);
    directJump(c, IROp::jmp, IR_NO_REG, lnext);
    directBind(c, lthrow1);
    directImm(c, IROp::itercall_any, V, I, 2);
    directJump(c, IROp::jtrue_any, R, lthrow2);
    awaitV();
    directBind(c, lthrow2);
    directK(c, IROp::throwerr, K, IR_NO_REG,
        directConst(c, ConstKind::atom, (uint64_t)JS_ATOM_NULL | ((uint64_t)JS_THROW_ERROR_ITERATOR_THROW << 32)));
    directBind(c, lnext);
    directK(c, IROp::getf_any, I, V, directConst(c, ConstKind::atom, aValue));
    directSetty(c, d, JSStaticType::JS_TYPE_NONE);
    return !c->why && !c->hard;
}

/* return of the value in register t from a generator or an async function */
static bool directSuspendReturn(DCtx *c, uint32_t t)
{
    if (c->functionDefinition->functionKind == JS_FUNC_ASYNC_GENERATOR) {
        directImm(c, IROp::susp, t, IR_NO_REG, 0);
        directOperation(c, IROp::recv_any, t);
    }
    return directFinalReturn(c, t);
}

/* return without a value: a typed function reports it at run time */
static void directReturnValueVoid(DCtx *c)
{
    if (c->functionDefinition->functionKind != JS_FUNC_NORMAL) {
        directOperation(c, IROp::ld_undef, directTemporary(c, c->base));
        directFinalReturn(c, directTemporary(c, c->base));
        return;
    }
    if (c->functionDefinition->returnValueType != JSStaticType::JS_TYPE_NONE) {
        directOperation(c, IROp::ld_undef, directTemporary(c, c->base));
        directCheck(c, directTemporary(c, c->base), c->functionDefinition->returnValueType);
        directFinalReturn(c, directTemporary(c, c->base));
    } else if (c->fin > 0 || c->functionDefinition->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR) {
        directOperation(c, IROp::ld_undef, directTemporary(c, c->base));
        directFinalReturn(c, directTemporary(c, c->base));
    } else {
        if (c->nits > 0)
            directUnwind(c, 0);
        directOperation(c, IROp::retvoid, IR_NO_REG);
    }
}

/* at the '{' after try: does a catch or a finally clause follow the block?
   The token position is restored. */
static bool directTryScan(DCtx *c, bool *hasCatch, bool *hasFinally)
{
    JSParseState *s = c->s;
    JSParsePos position, e1, e2;
    int token;
    bool ok = false;
    *hasCatch = *hasFinally = false;
    if (s->token.value != TOK_TRY)
        return false;
    jsParseGetPosition(s, &position);
    if (nextToken(s) || s->token.value != '{')
        goto done;
    token = jsParseSkipGroup(s, NULL, FALSE, &e1);
    if (token == TOK_CATCH) {
        *hasCatch = true;
        if (jsParseSeekToken(s, &e1) || nextToken(s))
            goto done;
        if (s->token.value == '(') {
            if (jsParseSkipGroup(s, NULL, FALSE, &e2) < 0 || jsParseSeekToken(s, &e2))
                goto done;
        }
        if (s->token.value != '{')
            goto done;
        token = jsParseSkipGroup(s, NULL, FALSE, &e2);
    }
    if (token == TOK_FINALLY)
        *hasFinally = true;
    else if (!*hasCatch)
        goto done;
    ok = true;
 done:
    if (jsParseSeekToken(s, &position))
        c->hard = true;
    return ok;
}

/* after a finally block: continue with what was pending when it was entered (code F: 0 nothing, 1 rethrow X,
   2 return X, 3 + k the pending jump k) */
static bool directFinEpilogue(DCtx *c, DFin *fep, int X, int F, uint32_t lend)
{
    DFin &fe = *fep;
    bool ok = true;
    directJump(c, IROp::jfalse_any, directTemporary(c, F), lend);
    {
        uint32_t lret = IR_NO_LABEL, ljmp[6];
        int k;
        if (fe.hasReturnValue) {
            lret = directLabel(c);
            directSetCode(c, c->base, 2);
            directOperation(c, IROp::seq_any, D_BT, directTemporary(c, F), directTemporary(c, c->base));
            directJump(c, IROp::jtrue_boolean, D_BT, lret);
        }
        for (k = 0; k < fe.npend; k++) {
            ljmp[k] = directLabel(c);
            directSetCode(c, c->base, 3 + k);
            directOperation(c, IROp::seq_any, D_BT, directTemporary(c, F), directTemporary(c, c->base));
            directJump(c, IROp::jtrue_boolean, D_BT, ljmp[k]);
        }
        directOperation(c, IROp::throw_any, directTemporary(c, X));
        if (fe.hasReturnValue) {
            directBind(c, lret);
            directFinalReturn(c, directTemporary(c, X));
        }
        for (k = 0; k < fe.npend; k++) {
            directBind(c, ljmp[k]);
            if (!directEmitJump(c, fe.pend[k].li, fe.pend[k].kind == 1)) { ok = false; break; }
        }
    }
    return ok;
}

/* using declarations: the rest of the block runs in a try-finally whose finally part disposes the resources */
static bool directUsingOpen(DCtx *c, bool async)
{
    DUsing *u;
    if (c->nusings > 0 && c->usings[c->nusings - 1].scope == c->currentScope) {
        if (async)
            c->usings[c->nusings - 1].async = true;
        return true;
    }
    if (c->nusings >= 4 || c->tdepth > 12 || c->base > 140 || c->nfins >= 8)
        return directBail(c, "using too deep");
    u = &c->usings[c->nusings++];
    memset(u, 0, sizeof(*u));
    u->scope = c->currentScope; u->savebase = c->base; u->async = async;
    u->X = c->base; u->F = c->base + 1; u->S = c->base + 2;
    c->base += 3;
    u->lfin = directLabel(c); u->lc = directLabel(c); u->lend = directLabel(c);
    directJump(c, IROp::settry, directTemporary(c, u->X), u->lfin);
    {
        DFin *f = &c->fins[c->nfins++];
        memset(f, 0, sizeof(*f));
        f->X = u->X; f->F = u->F; f->lc = u->lc;
        f->tdepth0 = c->tdepth; f->scope = c->currentScope;
    }
    c->tdepth++; c->fin++;
    return true;
}

/* the end of the statement list of the block with the using declarations */
static bool directUsingClose(DCtx *c)
{
    DUsing u = c->usings[--c->nusings];
    JSFunctionDef *functionDefinition = c->functionDefinition;
    DFin fe;
    uint32_t lskip = directLabel(c);
    directOperation(c, IROp::endtry, IR_NO_REG);
    c->tdepth--; c->fin--;
    fe = c->fins[--c->nfins];
    directSetCode(c, u.F, 0);
    directJump(c, IROp::jmp, IR_NO_REG, u.lc);
    directBind(c, u.lfin);
    directSetCode(c, u.F, 1);
    directBind(c, u.lc);
    /* the error state: the exception when leaving by one, else uninitialized */
    directOperation(c, IROp::ld_uninit, directTemporary(c, u.S));
    directSetCode(c, c->base, 1);
    directOperation(c, IROp::seq_any, D_BT, directTemporary(c, u.F), directTemporary(c, c->base));
    directJump(c, IROp::jfalse_boolean, D_BT, lskip);
    directOperation(c, IROp::mov_any, directTemporary(c, u.S), directTemporary(c, u.X));
    directBind(c, lskip);
    for (int vi = functionDefinition->scopes[u.scope].first; vi >= 0;) {
        JSVarDef *variableDefinition = &functionDefinition->variables[vi];
        if (variableDefinition->scopeLevel != u.scope)
            break;
        if (variableDefinition->variableKind == JSVarKindEnum::JS_VAR_USING) {
            if (u.async) {
                uint32_t R = directTemporary(c, c->base), E = directTemporary(c, c->base + 1);
                uint32_t lcatch = directLabel(c), lnext = directLabel(c);
                directJump(c, IROp::settry, E, lcatch);
                c->tdepth++;
                DInst *in = directNew(c, 0, DK_USING);
                in->imm = vi; in->a = R; in->c = 1;
                directImm(c, IROp::susp, R, IR_NO_REG, 0);
                directOperation(c, IROp::recv_any, R);
                directOperation(c, IROp::endtry, IR_NO_REG);
                c->tdepth--;
                directJump(c, IROp::jmp, IR_NO_REG, lnext);
                directBind(c, lcatch);
                directOperation(c, IROp::usingmerge_any, directTemporary(c, u.S), E);
                directBind(c, lnext);
            } else {
                DInst *in = directNew(c, 0, DK_USING);
                in->imm = vi; in->a = directTemporary(c, u.S); in->c = 0;
            }
        }
        vi = variableDefinition->scopeNext;
    }
    directOperation(c, IROp::usingend_any, directTemporary(c, u.S));
    if (!directFinEpilogue(c, &fe, u.X, u.F, u.lend))
        return false;
    directBind(c, u.lend);
    c->base = u.savebase;
    return !c->why && !c->hard;
}

/* 'using a = x, b = y;' and 'await using a = x;' (the current token is the first name) */
static bool directUsingDeclaration(DCtx *c, bool async)
{
    JSParseState *s = c->s;
    if (c->usingScope != c->currentScope || c->currentScope < 0)
        return directBail(c, "using context");
    D_TRY(directUsingOpen(c, async));
    for (;;) {
        JSAtom name, mname;
        JSValue nv;
        uint32_t t, m;
        if (s->token.value != TOK_IDENT || s->token.u.identifier.isReserved)
            return directBail(c, "using binding");
        name = directAtom(c, s->token.u.identifier.atom);
        nv = c->context->AtomToString(name);
        if (JS_IsException(nv)) { c->hard = true; return directBail(c, "out of memory"); }
        nv = JS_ConcatString(c->context, c->context->NewString(CSTR("<dispose>")), nv);
        if (JS_IsException(nv)) { c->hard = true; return directBail(c, "out of memory"); }
        mname = c->context->ValueToAtom(nv);
        c->context->FreeValue(nv);
        if (mname == JS_ATOM_NULL) { c->hard = true; return directBail(c, "out of memory"); }
        directAtom(c, mname);
        c->context->FreeAtom(mname);
        D_TRY(directNext(c));
        if (s->token.value == ':') {
            if (!c->types || jsSkipColonType(s)) { c->hard = true; return directBail(c, "bad type"); }
        }
        if (s->token.value != '=')
            return directBail(c, "using initializer");
        t = directTemporary(c, c->base); m = directTemporary(c, c->base + 1);
        D_TRY(directNext(c));
        D_TRY(directAssign(c, c->base));
        directNameAnon(c, c->base, name);
        directImm(c, IROp::usingchk_any, m, t, async ? 1 : 0);
        directVput(c, m, mname, 1);
        directVput(c, t, name, 1);
        if (s->token.value != ',')
            break;
        D_TRY(directNext(c));
    }
    return directSemi(c);
}

static bool directBlockRest(DCtx *c)
{
    /* the current token is after '{' */
    JSParseState *s = c->s;
    if (s->token.value != '}') {
        int prev = directPushScope(c);
        int savedMicroseconds = c->usingScope;
        c->usingScope = c->currentScope;
        while (s->token.value != '}') {
            if (s->token.value == TOK_EOF)
                return directBail(c, "unterminated block");
            D_TRY(directStatement(c));
        }
        if (c->nusings > 0 && c->usings[c->nusings - 1].scope == c->currentScope)
            D_TRY(directUsingClose(c));
        c->usingScope = savedMicroseconds;
        directPopScope(c, prev);
    }
    return directNext(c);
}

/* a class statement: constructor, methods, getters and setters, static members and extends.
   Fields, private names, static blocks and decorators leave the function to the stack path. */
static bool directClassNextIsName(DCtx *c)
{
    int nt = peekToken(c->s, FALSE);
    return nt == '(' || nt == ';' || nt == '}' || nt == '=' || nt == ':' || nt == '?' || nt == '!' || nt == '<';
}

/* the next hidden variable the stack parser defined for a decorator */
static JSAtom directHid(DCtx *c)
{
    if (c->hidNext >= c->functionDefinition->hidCount) {
        directBail(c, "decorator variable");
        return JS_ATOM_NULL;
    }
    return directAtom(c, c->functionDefinition->hid[c->hidNext++]);
}

/* '@expr' lists: each expression is kept in a hidden constant, d is a free temporary */
static bool directDecorators(DCtx *c, int d, JSAtom *list, int *n)
{
    JSParseState *s = c->s;
    while (s->token.value == '@') {
        JSAtom a;
        if (!c->types || *n >= 8)
            return directBail(c, "decorator");
        D_TRY(directNext(c));
        c->decExpression = true;
        D_TRY(directPostfix(c, d));
        c->lv.kind = 0; c->lastKind = 0;
        a = directHid(c);
        if (a == JS_ATOM_NULL)
            return false;
        directVput(c, directTemporary(c, d), a, 1);
        list[(*n)++] = a;
    }
    return true;
}

static void directDecHelper(DCtx *c, uint32_t destination, JSCFunction *function, int parameterCount)
{
    JSValue f = c->context->NewCFunction2(function, CSTR(""), parameterCount, JS_CFUNC_generic, 0);
    int index = JS_IsException(f) ? -1 : constantPoolAdd(c->s, f);
    if (index < 0) {
        c->hard = true;
        directBail(c, "out of memory");
        return;
    }
    directLdkConstantPool(c, destination, index);
}

static void directDecString(DCtx *c, uint32_t destination, const char *str)
{
    JSAtom a = c->context->NewAtomLen(str, strlen(str));
    if (a == JS_ATOM_NULL) {
        c->hard = true;
        directBail(c, "out of memory");
        return;
    }
    directAtom(c, a);
    directK(c, IROp::ldk_any, destination, IR_NO_REG, directConst(c, ConstKind::value, irValue(IR_VAL_ATOM, (uint32_t)a)));
    c->context->FreeAtom(a);
}

/* the context object given to a decorator, in register dst (d + 1 .. d + 3 are scratch) */
static void directDecContext(DCtx *c, int d, uint32_t destination, const char *kind, JSAtom name, bool isStatic, int nameRegister = -1)
{
    char nbuf[8];
    bool hasName = name != JS_ATOM_NULL && JS_AtomGetStr(c->context, nbuf, sizeof(nbuf), name)[0] != '#';
    uint32_t h = directTemporary(c, d), a0 = directTemporary(c, d + 1), a1 = directTemporary(c, d + 2), a2 = directTemporary(c, d + 3);
    directDecHelper(c, h, jsDecContext, 3);
    directDecString(c, a0, kind);
    if (nameRegister >= 0)
        directOperation(c, IROp::mov_any, a1, directTemporary(c, nameRegister)); /* a computed name */
    else if (hasName)
        directK(c, IROp::ldk_any, a1, IR_NO_REG, directConst(c, ConstKind::value, irValue(IR_VAL_ATOM, (uint32_t)name)));
    else
        directOperation(c, IROp::ld_undef, a1);
    directLdkBool(c, a2, isStatic);
    directCall(c, IROp::call, destination, h, IR_NO_REG, a0, 3);
}

/* the value in register v goes through the decorators, last one first: a decorator returning undefined
   or null keeps the value. d .. d + 5 are scratch temporaries. */
static bool directDecApply(DCtx *c, int d, uint32_t v, JSAtom *list, int n, const char *kind, JSAtom name, bool isStatic,
                        int *pncx = NULL, int nameRegister = -1)
{
    bool is_class = strcmp(kind, "class") == 0;
    int ncx = 0;
    for (int i = n - 1; i >= 0; i--) {
        uint32_t t0 = directTemporary(c, d), t1 = directTemporary(c, d + 1), t2 = directTemporary(c, d + 2);
        uint32_t lkeep = directLabel(c);
        JSAtom cx = JS_ATOM_NULL;
        directVget(c, t0, list[i], 0);
        c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
        directOperation(c, IROp::mov_any, t1, v);
        directDecContext(c, d + 2, t2, kind, name, isStatic, nameRegister);
        cx = directHid(c);
        if (cx == JS_ATOM_NULL)
            return false;
        directVput(c, t2, cx, 1);
        directCall(c, IROp::call, t0, t0, IR_NO_REG, t1, 2);
        directOperation(c, IROp::isundefnull_any, D_BT, t0);
        directJump(c, IROp::jtrue_boolean, D_BT, lkeep);
        directOperation(c, IROp::mov_any, v, t0);
        directBind(c, lkeep);
        if (!is_class) {
            ncx++; /* a member: the fields function runs the initializers */
        } else if (cx != JS_ATOM_NULL) {
            directDecHelper(c, t0, jsDecRunInits, 2);
            directVget(c, t1, cx, 0);
            c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
            directOperation(c, IROp::mov_any, t2, v);
            directCall(c, IROp::call, v, t0, IR_NO_REG, t1, 2);
        }
        for (int k = d; k < d + 7; k++)
            directSetty(c, k, JSStaticType::JS_TYPE_NONE);
    }
    if (pncx)
        *pncx = ncx;
    return !c->why && !c->hard;
}

/* after the decorators of a member: the marks of the initializers they may add, and the fields function that
   the parser created for them */
static bool directDecMemberMarks(DCtx *c, int ncx, JSFunctionDef **slot)
{
    for (int k = 0; k < ncx; k++) {
        if (c->fieldNext >= c->functionDefinition->fieldMarkCount || !c->functionDefinition->fieldMarks[c->fieldNext].isDecInitialize)
            return directBail(c, "decorator initializer");
        c->fieldNext++;
    }
    if (ncx > 0 && !*slot) {
        JSFunctionDef *fch = directTakeChild(c);
        if (!fch || fch->parentConstantPoolIndex < 0 || fch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_METHOD ||
            fch->func_name != JS_ATOM_NULL)
            return directBail(c, "fields function");
        *slot = fch;
    }
    return true;
}

static bool directClassBody(DCtx *c, int d, bool isExpression)
{
    JSParseState *s = c->s;
    JSContext *context = c->context;
    int prev0, prev1, constructorInstruction = -1, defclassInstruction;
    JSAtom cname = JS_ATOM_NULL;
    uint32_t flags = 0;
    bool haveConstructor = false;
    JSFunctionDef *finit[2] = { NULL, NULL };
    bool brand[2] = { false, false };
    uint32_t dd = directTemporary(c, d), dp = directTemporary(c, d + 1);
    JSAtom cdec[8], mdec[8];
    int ncdec = c->ncdec, nmdec = 0;

    for (int i = 0; i < ncdec; i++)
        cdec[i] = c->cdec[i];
    c->ncdec = 0;
    if (d > 140 || c->nfins >= 8)
        return directBail(c, "class too deep");
    D_TRY(directNext(c));
    if (s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved) {
        cname = directAtom(c, s->token.u.identifier.atom);
        D_TRY(directNext(c));
    } else if (s->token.value == TOK_IDENT) {
        return directBail(c, "class name");
    }
    if (c->types && s->token.value == '<' && jsSkipTypeParams(s)) { c->hard = true; return directBail(c, "lexer error"); }
    prev0 = directPushScope(c);
    if (s->token.value == TOK_EXTENDS) {
        flags = JS_DEFINE_CLASS_HAS_HERITAGE;
        D_TRY(directNext(c));
        D_TRY(directPostfix(c, d));
        if (c->types && s->token.value == '<' && !s->gotLf && jsSkipTypeArguments(s, 0)) { c->hard = true; return directBail(c, "lexer error"); }
        c->lv.kind = 0; c->lastKind = 0;
    } else {
        directOperation(c, IROp::ld_undef, dd);
    }
    if (c->types && (s->token.value == TOK_IMPLEMENTS ||
                     (s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_implements))) {
        /* the interfaces are erased */
        JSStaticType it;
        D_TRY(directNext(c));
        for (;;) {
            if (jsParseTypePrimary(s, &it, 0)) { c->hard = true; return directBail(c, "lexer error"); }
            if (s->token.value != ',')
                break;
            D_TRY(directNext(c));
        }
    }
    D_TRY(directExpect(c, '{'));
    prev1 = directPushScope(c);
    directLdkConstantPool(c, dp, 0);
    constructorInstruction = c->D->ninsts - 1;
    directK(c, IROp::defclass_any, directTemporary(c, d + 2), IR_NO_REG,
        directConst(c, ConstKind::atom, (uint64_t)directAtom(c, cname != JS_ATOM_NULL ? cname : isExpression ? JS_ATOM_empty_string : JS_ATOM_default) | ((uint64_t)flags << 32)));
    defclassInstruction = c->D->ninsts - 1;
    for (int i = d; i < d + 3; i++)
        directSetty(c, i, JSStaticType::JS_TYPE_NONE);

    while (s->token.value != '}') {
        bool isStatic = false, computed = false, isStar = false, isAsync = false, isPriv = false, isAcc = false;
        int kind = 0, mflags = 0;
        JSAtom key = JS_ATOM_NULL;
        JSFunctionDef *ch = NULL;
        const uint8_t *start;
        uint32_t T = directTemporary(c, d + 2);

        if (s->token.value == TOK_EOF)
            return directBail(c, "unexpected end");
        if (s->token.value == ';') {
            D_TRY(directNext(c));
            continue;
        }
        nmdec = 0;
        if (s->token.value == '@')
            D_TRY(directDecorators(c, d + 3, mdec, &nmdec));
        if (c->types && jsSkipMemberModifiers(s, &mflags)) { c->hard = true; return directBail(c, "lexer error"); }
        if (c->types && s->token.value == '[') {
            int r = jsIsIndexSignature(s);
            if (r < 0) { c->hard = true; return directBail(c, "lexer error"); }
            if (r) {
                /* index signature: erased */
                JSStaticType ist;
                if (jsSkipTypeGroup(s, 0) || s->token.value != ':' || jsParseType(s, &ist) || jsParseExpectSemi(s)) {
                    c->hard = true;
                    return directBail(c, "lexer error");
                }
                continue;
            }
        }
        if (s->token.value == TOK_STATIC && !directClassNextIsName(c)) {
            isStatic = true;
            D_TRY(directNext(c));
            if (s->token.value == '{') {
                /* the block is a function of the static fields function: skip it */
                JSFunctionDef::JSFieldMark *fm;
                JSParsePos position;
                if (c->fieldNext >= c->functionDefinition->fieldMarkCount ||
                    c->functionDefinition->fieldMarks[c->fieldNext].start != s->token.pointer)
                    return directBail(c, "static block");
                fm = &c->functionDefinition->fieldMarks[c->fieldNext++];
                if (!finit[1]) {
                    JSFunctionDef *frame = directTakeChild(c);
                    if (!frame || frame->parentConstantPoolIndex < 0 || frame->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_METHOD ||
                        frame->func_name != JS_ATOM_NULL)
                        return directBail(c, "fields function");
                    finit[1] = frame;
                }
                position.pointer = fm->end; position.gotLf = fm->endGotLf;
                if (jsParseSeekToken(s, &position)) {
                    c->hard = true;
                    return directBail(c, "lexer error");
                }
                continue;
            }
            if (c->types && jsSkipMemberModifiers(s, &mflags)) { c->hard = true; return directBail(c, "lexer error"); }
        }
        if (c->types && !(mflags & CM_DECLARE) && s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved &&
            s->token.u.identifier.atom == JS_ATOM_accessor) {
            int nt = peekToken(s, TRUE);
            if (!(nt == ';' || nt == '}' || nt == '(' || nt == '=' || nt == ':' || nt == '?' || nt == '!' ||
                  nt == '<' || nt == '\n' || nt == '[' || nt == 0)) {
                /* auto-accessor: a getter and a setter on the class, then the private storage as a field */
                JSAtom akey;
                isAcc = true;
                D_TRY(directNext(c));
                if (!tokenIsIdentifier(s->token.value))
                    return directBail(c, "accessor member");
                akey = directAtom(c, s->token.u.identifier.atom);
                if (nmdec) {
                    /* decorated: the getter and setter go through the decorators, then get defined */
                    uint32_t g = directTemporary(c, d + 6), st = directTemporary(c, d + 7), object = directTemporary(c, d + 10);
                    for (int k = 1; k <= 2; k++) {
                        JSFunctionDef *af = directTakeChild(c);
                        if (!af || af->parentConstantPoolIndex < 0)
                            return directBail(c, "accessor function");
                        directK(c, IROp::closure, k == 1 ? g : st, IR_NO_REG,
                            directConst(c, ConstKind::func, (uint64_t)af->parentConstantPoolIndex));
                    }
                    directDecHelper(c, directTemporary(c, d + 5), jsDecAccObject, 2);
                    directCall(c, IROp::call, object, directTemporary(c, d + 5), IR_NO_REG, g, 2);
                    for (int k = nmdec - 1; k >= 0; k--) {
                        JSAtom v = directHid(c), cxv = directHid(c);
                        uint32_t r0 = directTemporary(c, d + 3), r1 = directTemporary(c, d + 4), r2 = directTemporary(c, d + 5);
                        if (v == JS_ATOM_NULL || cxv == JS_ATOM_NULL)
                            return false;
                        directVget(c, r0, mdec[k], 0);
                        c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
                        directDecHelper(c, r1, jsDecAccObject, 1);
                        directOperation(c, IROp::mov_any, r2, object);
                        directCall(c, IROp::call, r1, r1, IR_NO_REG, r2, 1); /* a fresh copy for this decorator */
                        directDecContext(c, d + 5, r2, "accessor", akey, isStatic);
                        directVput(c, r2, cxv, 1);
                        directCall(c, IROp::call, r0, r0, IR_NO_REG, r1, 2);
                        directDecHelper(c, directTemporary(c, d + 6), jsDecAccMerge, 2);
                        directOperation(c, IROp::mov_any, directTemporary(c, d + 7), object);
                        directOperation(c, IROp::mov_any, directTemporary(c, d + 8), r0);
                        directCall(c, IROp::call, r0, directTemporary(c, d + 6), IR_NO_REG, directTemporary(c, d + 7), 2);
                        directVput(c, r0, v, 1);
                    }
                    directDecHelper(c, directTemporary(c, d + 5), jsDecAccDefine, 3);
                    directOperation(c, IROp::mov_any, directTemporary(c, d + 6), isStatic ? dd : dp);
                    directK(c, IROp::ldk_any, directTemporary(c, d + 7), IR_NO_REG,
                        directConst(c, ConstKind::value, irValue(IR_VAL_ATOM, (uint32_t)akey)));
                    directOperation(c, IROp::mov_any, directTemporary(c, d + 8), object);
                    directCall(c, IROp::call, directTemporary(c, d + 5), directTemporary(c, d + 5), IR_NO_REG, directTemporary(c, d + 6), 3);
                    for (int i = d + 2; i < d + 11; i++)
                        directSetty(c, i, JSStaticType::JS_TYPE_NONE);
                }
                for (int k = 1; k <= 2 && !nmdec; k++) {
                    JSFunctionDef *af = directTakeChild(c);
                    if (!af || af->parentConstantPoolIndex < 0)
                        return directBail(c, "accessor function");
                    directOperation(c, IROp::mov_any, T, isStatic ? dd : dp);
                    directK(c, IROp::closure, directTemporary(c, d + 3), IR_NO_REG,
                        directConst(c, ConstKind::func, (uint64_t)af->parentConstantPoolIndex));
                    directK(c, IROp::defmethod_any, directTemporary(c, d + 4), IR_NO_REG,
                        directConst(c, ConstKind::atom, (uint64_t)akey | ((uint64_t)k << 32)));
                }
                for (int i = d + 2; i < d + 6; i++)
                    directSetty(c, i, JSStaticType::JS_TYPE_NONE);
            }
        }
        start = s->token.pointer;
        if (c->fieldNext < c->functionDefinition->fieldMarkCount && c->functionDefinition->fieldMarks[c->fieldNext].start == start) {
            /* a field: its initializer is compiled in the fields function of the class */
            JSFunctionDef::JSFieldMark *fm = &c->functionDefinition->fieldMarks[c->fieldNext++];
            JSParsePos position;
            if (s->token.value == '[') {
                D_TRY(directNext(c));
                D_TRY(directAssign(c, d + 3));
                if (s->token.value != ']')
                    return directBail(c, "bad computed key");
                if (fm->var_name == JS_ATOM_NULL)
                    return directBail(c, "computed field name");
                directOperation(c, IROp::topkey_any, directTemporary(c, d + 3), directTemporary(c, d + 3));
                directVput(c, directTemporary(c, d + 3), fm->var_name, 1);
                directSetty(c, d + 3, JSStaticType::JS_TYPE_NONE);
            } else if (isAcc) {
                JSAtom pn;
                if (fm->name == JS_ATOM_NULL || !fm->is_private)
                    return directBail(c, "accessor storage");
                pn = directAtom(c, fm->name);
                directK(c, IROp::privsym_any, directTemporary(c, d + 3), IR_NO_REG, directConst(c, ConstKind::atom, (uint64_t)pn));
                directVput(c, directTemporary(c, d + 3), pn, 1);
                directSetty(c, d + 3, JSStaticType::JS_TYPE_NONE);
            } else if (s->token.value == TOK_PRIVATE_NAME) {
                JSAtom pn = directAtom(c, s->token.u.identifier.atom);
                directK(c, IROp::privsym_any, directTemporary(c, d + 3), IR_NO_REG, directConst(c, ConstKind::atom, (uint64_t)pn));
                directVput(c, directTemporary(c, d + 3), pn, 1);
                directSetty(c, d + 3, JSStaticType::JS_TYPE_NONE);
            } else if (!(tokenIsIdentifier(s->token.value) || s->token.value == TOK_STRING || s->token.value == TOK_NUMBER)) {
                return directBail(c, "unsupported member");
            }
            if (nmdec && !isAcc) {
                /* the decorators run now, last first; the functions they return transform the initial value */
                if (!fm->hasDec || fm->fdecCount != nmdec)
                    return directBail(c, "field decorator");
                if (fm->name == JS_ATOM_NULL) {
                    directVget(c, directTemporary(c, d + 9), fm->var_name, 0); /* the computed name */
                    c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
                }
                for (int k = nmdec - 1; k >= 0; k--) {
                    JSAtom v = directHid(c);
                    uint32_t r0 = directTemporary(c, d + 3), r1 = directTemporary(c, d + 4), r2 = directTemporary(c, d + 5);
                    if (v == JS_ATOM_NULL)
                        return false;
                    directVget(c, r0, mdec[k], 0);
                    c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
                    directOperation(c, IROp::ld_undef, r1);
                    directDecContext(c, d + 5, r2, "field", fm->name, isStatic, fm->name == JS_ATOM_NULL ? d + 9 : -1);
                    {
                        JSAtom cxv = directHid(c);
                        if (cxv == JS_ATOM_NULL)
                            return false;
                        directVput(c, r2, cxv, 1);
                    }
                    directCall(c, IROp::call, r0, r0, IR_NO_REG, r1, 2);
                    directVput(c, r0, v, 1);
                }
                for (int k = d + 2; k < d + 9; k++)
                    directSetty(c, k, JSStaticType::JS_TYPE_NONE);
            }
            if (!finit[isStatic ? 1 : 0]) {
                ch = directTakeChild(c);
                if (!ch || ch->parentConstantPoolIndex < 0 || ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_METHOD ||
                    ch->func_name != JS_ATOM_NULL)
                    return directBail(c, "fields function");
                finit[isStatic ? 1 : 0] = ch;
            }
            for (int k = 0; k < nmdec; k++) {
                /* the initializers added by the decorators of the field */
                if (c->fieldNext >= c->functionDefinition->fieldMarkCount || !c->functionDefinition->fieldMarks[c->fieldNext].isDecInitialize)
                    return directBail(c, "decorator initializer");
                c->fieldNext++;
            }
            position.pointer = fm->end; position.gotLf = fm->endGotLf;
            if (jsParseSeekToken(s, &position)) {
                c->hard = true;
                return directBail(c, "lexer error");
            }
            continue;
        }
        if (s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved && s->token.u.identifier.atom == JS_ATOM_async &&
            !directClassNextIsName(c)) {
            isAsync = true;
            D_TRY(directNext(c));
            if (s->gotLf)
                return directBail(c, "async line break");
        }
        if (s->token.value == '*') {
            isStar = true;
            D_TRY(directNext(c));
        }
        if (!isAsync && !isStar && s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved &&
            (s->token.u.identifier.atom == JS_ATOM_get || s->token.u.identifier.atom == JS_ATOM_set) &&
            !directClassNextIsName(c)) {
            kind = s->token.u.identifier.atom == JS_ATOM_get ? 1 : 2;
            D_TRY(directNext(c));
            if (s->gotLf)
                return directBail(c, "accessor line break");
        }
        if (tokenIsIdentifier(s->token.value)) {
            key = directAtom(c, s->token.u.identifier.atom);
            D_TRY(directNext(c));
        } else if (s->token.value == TOK_STRING) {
            if (!directStringAtom(c, &key))
                return false;
            D_TRY(directNext(c));
        } else if (s->token.value == TOK_PRIVATE_NAME) {
            isPriv = true;
            key = directAtom(c, s->token.u.identifier.atom);
            D_TRY(directNext(c));
        } else if (s->token.value == '[') {
            computed = true;
            directOperation(c, IROp::mov_any, T, isStatic ? dd : dp);
            D_TRY(directNext(c));
            D_TRY(directAssign(c, d + 3));
            if (s->token.value != ']')
                return directBail(c, "bad computed key");
            D_TRY(directNext(c));
        } else if (s->token.value == TOK_NUMBER) {
            /* a numeric name is a computed key with a constant value */
            JSValue v = s->token.u.number.value;
            computed = true;
            directOperation(c, IROp::mov_any, T, isStatic ? dd : dp);
            if (v.tag() == JS_TAG_INT) {
                directLdkInt(c, directTemporary(c, d + 3), v.as_int());
            } else if (JS_TAG_IS_FLOAT64(v.tag())) {
                int index = constantPoolAdd(s, v);
                if (index < 0) {
                    c->hard = true;
                    return directBail(c, "out of memory");
                }
                directLdkConstantPool(c, directTemporary(c, d + 3), index);
            } else if (v.tag() == JS_TAG_BIG_INT || v.tag() == JS_TAG_SHORT_BIG_INT) {
                int index = constantPoolAdd(s, c->context->DupValue(v));
                if (index < 0) {
                    c->hard = true;
                    return directBail(c, "out of memory");
                }
                directLdkConstantPool(c, directTemporary(c, d + 3), index);
            } else {
                return directBail(c, "unsupported member");
            }
            D_TRY(directNext(c));
        } else {
            return directBail(c, "unsupported member");
        }
        if (c->types && s->token.value != '(' && s->token.value != '<' && (mflags & (CM_DECLARE | CM_ABSTRACT)) && key != JS_ATOM_NULL) {
            /* declared or abstract field: no code */
            JSStaticType ft;
            if (s->token.value == '?' || s->token.value == '!')
                D_TRY(directNext(c));
            if (s->token.value == ':' && jsParseType(s, &ft)) { c->hard = true; return directBail(c, "lexer error"); }
            D_TRY(directSemi(c));
            continue;
        }
        if (c->types && s->token.value == '?' && key != JS_ATOM_NULL) {
            int nt = peekToken(s, FALSE);
            if (nt == '(' || nt == '<')
                D_TRY(directNext(c)); /* an optional method */
        }
        if (s->token.value != '(' && !(c->types && s->token.value == '<'))
            return directBail(c, "field");
        if (c->types && (s->token.value == '(' || s->token.value == '<')) {
            int r = jsSignatureWithoutBody(s);
            if (r < 0) { c->hard = true; return directBail(c, "lexer error"); }
            if (r) {
                /* overload, abstract or ambient method signature: erased */
                JSStaticType st;
                if ((s->token.value == '<' && jsSkipTypeParams(s)) || jsSkipTypeGroup(s, 0) ||
                    (s->token.value == ':' && jsParseType(s, &st))) { c->hard = true; return directBail(c, "lexer error"); }
                D_TRY(directSemi(c));
                continue;
            }
        }
        ch = directTakeChild(c);
        if (!ch || ch->parentConstantPoolIndex < 0)
            return directBail(c, "missing function");
        if (ch->sourcePosition != (uint32_t)(start - s->getLineColCache.buf_start))
            return directBail(c, "member position");
        if (!computed && key == JS_ATOM_constructor && !isStatic) {
            if (isStar || isAsync || kind || haveConstructor ||
                (ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR &&
                 ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR))
                return directBail(c, "constructor");
            haveConstructor = true;
            c->D->consts[c->D->instructions[constructorInstruction].k].payload = irValue(IR_VAL_CPOOL, (uint32_t)ch->parentConstantPoolIndex);
            D_TRY(directSkipChild(c, ch));
            continue;
        }
        if (ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_METHOD &&
            ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_GETTER &&
            ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_SETTER)
            return directBail(c, "unsupported function kind");
        if (isPriv) {
            JSAtom var = key;
            uint32_t F = directTemporary(c, d + 3);
            if (kind == 2) {
                JSAtom sn = getPrivateSetterName(context, key);
                if (sn == JS_ATOM_NULL) {
                    c->hard = true;
                    return directBail(c, "out of memory");
                }
                var = directAtom(c, sn);
                context->FreeAtom(sn);
            }
            directK(c, IROp::closure, F, IR_NO_REG, directConst(c, ConstKind::func, (uint64_t)ch->parentConstantPoolIndex));
            directOperation(c, IROp::sethome_any, F, isStatic ? dd : dp);
            if (nmdec) {
                int ncx = 0;
                uint32_t Fh = directTemporary(c, d + 10), Fo = directTemporary(c, d + 11), Fa = directTemporary(c, d + 12);
                directOperation(c, IROp::mov_any, Fo, F);
                D_TRY(directDecApply(c, d + 4, F, mdec, nmdec, kind == 1 ? "getter" : kind == 2 ? "setter" : "method", key, isStatic, &ncx));
                directDecHelper(c, Fh, jsDecRehome, 2);
                directOperation(c, IROp::mov_any, Fa, F);
                directCall(c, IROp::call, F, Fh, IR_NO_REG, Fo, 2);
                for (int k = d + 10; k < d + 13; k++)
                    directSetty(c, k, JSStaticType::JS_TYPE_NONE);
                D_TRY(directDecMemberMarks(c, ncx, &finit[isStatic ? 1 : 0]));
            }
            if (kind == 0)
                directK(c, IROp::setname_any, F, IR_NO_REG, directConst(c, ConstKind::atom, (uint64_t)key));
            directVput(c, F, var, 1);
            brand[isStatic ? 1 : 0] = true;
            directSetty(c, d + 3, JSStaticType::JS_TYPE_NONE);
        } else if (computed) {
            directK(c, IROp::closure, directTemporary(c, d + 4), IR_NO_REG, directConst(c, ConstKind::func, (uint64_t)ch->parentConstantPoolIndex));
            if (nmdec) {
                int ncx = 0;
                D_TRY(directDecApply(c, d + 6, directTemporary(c, d + 4), mdec, nmdec, kind == 1 ? "getter" : kind == 2 ? "setter" : "method",
                                  JS_ATOM_NULL, isStatic, &ncx, d + 3));
                D_TRY(directDecMemberMarks(c, ncx, &finit[isStatic ? 1 : 0]));
            }
            directK(c, IROp::defmethod_any, directTemporary(c, d + 5), IR_NO_REG,
                directConst(c, ConstKind::atom, ((uint64_t)(kind | 256)) << 32));
        } else {
            directOperation(c, IROp::mov_any, T, isStatic ? dd : dp);
            directK(c, IROp::closure, directTemporary(c, d + 3), IR_NO_REG, directConst(c, ConstKind::func, (uint64_t)ch->parentConstantPoolIndex));
            if (nmdec) {
                int ncx = 0;
                D_TRY(directDecApply(c, d + 4, directTemporary(c, d + 3), mdec, nmdec, kind == 1 ? "getter" : kind == 2 ? "setter" : "method", key, isStatic, &ncx));
                D_TRY(directDecMemberMarks(c, ncx, &finit[isStatic ? 1 : 0]));
            }
            directK(c, IROp::defmethod_any, directTemporary(c, d + 4), IR_NO_REG,
                directConst(c, ConstKind::atom, (uint64_t)key | ((uint64_t)kind << 32)));
        }
        for (int i = d + 2; i < d + 6; i++)
            directSetty(c, i, JSStaticType::JS_TYPE_NONE);
        D_TRY(directSkipChild(c, ch));
    }
    if (!haveConstructor) {
        JSFunctionDef *ch = directTakeChild(c);
        if (!ch || ch->parentConstantPoolIndex < 0 ||
            (ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR &&
             ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR))
            return directBail(c, "default constructor");
        c->D->consts[c->D->instructions[constructorInstruction].k].payload = irValue(IR_VAL_CPOOL, (uint32_t)ch->parentConstantPoolIndex);
    }
    if (brand[0] && !finit[0]) {
        /* the brand is added to each instance by the fields function */
        JSFunctionDef *ch = directTakeChild(c);
        if (!ch || ch->parentConstantPoolIndex < 0 || ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_METHOD ||
            ch->func_name != JS_ATOM_NULL)
            return directBail(c, "fields function");
        finit[0] = ch;
    }
    D_TRY(directNext(c));
    if (brand[0]) {
        directOperation(c, IROp::ld_null_any, directTemporary(c, d + 2));
        directOperation(c, IROp::addbrand_any, directTemporary(c, d + 2), dp);
    }
    if (finit[0]) {
        directK(c, IROp::closure, directTemporary(c, d + 2), IR_NO_REG,
            directConst(c, ConstKind::func, (uint64_t)finit[0]->parentConstantPoolIndex));
        directOperation(c, IROp::sethome_any, directTemporary(c, d + 2), dp);
    } else {
        directOperation(c, IROp::ld_undef, directTemporary(c, d + 2));
    }
    directVput(c, directTemporary(c, d + 2), JS_ATOM_class_fields_init, 1);
    if (brand[1])
        directOperation(c, IROp::addbrand_any, dd, dd);
    if (cname != JS_ATOM_NULL)
        directVput(c, dd, cname, 1);
    if (finit[1]) {
        /* the static fields are defined by calling their function on the class */
        directOperation(c, IROp::mov_any, directTemporary(c, d + 2), dd);
        directK(c, IROp::closure, directTemporary(c, d + 3), IR_NO_REG,
            directConst(c, ConstKind::func, (uint64_t)finit[1]->parentConstantPoolIndex));
        directOperation(c, IROp::sethome_any, directTemporary(c, d + 3), dd);
        directCall(c, IROp::callm, directTemporary(c, d + 2), directTemporary(c, d + 3), directTemporary(c, d + 2), directTemporary(c, d + 4), 0);
        directSetty(c, d + 3, JSStaticType::JS_TYPE_NONE);
    }
    directPopScope(c, prev1);
    directPopScope(c, prev0);
    if (ncdec)
        D_TRY(directDecApply(c, d + 2, dd, cdec, ncdec, "class", cname, false));
    if (!isExpression)
        directVput(c, dd, cname != JS_ATOM_NULL ? cname : JS_ATOM__default_, 1); /* export default class {} */
    directSetty(c, d + 2, JSStaticType::JS_TYPE_NONE);
    c->lv.kind = 0; c->lastKind = 0;
    if (isExpression && cname == JS_ATOM_NULL) {
        c->anonAt = c->D->ninsts; c->anonDirect = d; c->anonClass = defclassInstruction;
    } else {
        c->anonAt = -1;
    }
    (void)context;
    return true;
}

/* the class body is strict code */
static bool directClass(DCtx *c, int d, bool isExpression)
{
    int saved = c->functionDefinition->jsMode;
    bool ok;
    c->functionDefinition->jsMode |= JS_MODE_STRICT;
    ok = directClassBody(c, d, isExpression);
    c->functionDefinition->jsMode = saved;
    return ok;
}

/* 'enum Name { A, B = 5, C }' in "use types" code: the same lowering as the stack parser (an object with one
   property per member, numeric members also map the value back to the name). The variable is known already. */
static bool directEnum(DCtx *c)
{
    JSParseState *s = c->s;
    JSContext *context = c->context;
    int d = c->base;
    uint32_t t = directTemporary(c, d), v = directTemporary(c, d + 1), k = directTemporary(c, d + 2), k2 = directTemporary(c, d + 3);
    bool known = true;
    int32_t nextValue = 0;
    uint32_t lhave = directLabel(c);

    if (!(c->functionDefinition->jsMode & JS_MODE_TYPES))
        return directBail(c, "unsupported statement");
    D_TRY(directNext(c));
    if (s->token.value != TOK_IDENT || s->token.u.identifier.isReserved)
        return directBail(c, "enum name");
    JSAtom name = directAtom(c, s->token.u.identifier.atom);
    D_TRY(directNext(c));
    D_TRY(directExpect(c, '{'));
    directVget(c, t, name, 0);
    directJump(c, IROp::jtrue_any, t, lhave);
    directOperation(c, IROp::new_object, t);
    directVput(c, t, name, 0);
    directBind(c, lhave);
    int previousScope = directPushScope(c);
    int eord = c->enumOrd++;
    for (int ri = 0; ri < c->functionDefinition->enumRegisterCount; ri++) {
        /* the members of earlier blocks of the same enum */
        if (c->functionDefinition->enumRegister[ri].ord < eord && c->functionDefinition->enumRegister[ri].name == name) {
            JSAtom ma = directAtom(c, c->functionDefinition->enumRegister[ri].member), mb = directAtom(c, ma);
            directVget(c, k, name, 0);
            c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
            directK(c, IROp::getf_any, v, k, directConst(c, ConstKind::atom, (uint64_t)ma));
            directVput(c, v, mb, 1);
            directSetty(c, d + 1, JSStaticType::JS_TYPE_NONE);
            directSetty(c, d + 2, JSStaticType::JS_TYPE_NONE);
        }
    }
    while (s->token.value != '}') {
        JSAtom member;
        JSValue kv;
        int rev = 1, index;
        bool isId = false;
        if (s->token.value == TOK_IDENT) {
            isId = !s->token.u.identifier.isReserved && s->token.u.identifier.atom != JS_ATOM_eval &&
                    s->token.u.identifier.atom != JS_ATOM_arguments;
            member = context->DupAtom(s->token.u.identifier.atom);
            kv = context->AtomToString(member);
        } else if (s->token.value == TOK_STRING) {
            kv = context->DupValue(s->token.u.str.str);
            member = context->ValueToAtom(kv);
        } else {
            return directBail(c, "enum member name");
        }
        if (JS_IsException(kv) || member == JS_ATOM_NULL) {
            if (member != JS_ATOM_NULL) context->FreeAtom(member);
            if (!JS_IsException(kv)) context->FreeValue(kv);
            c->hard = true;
            return directBail(c, "out of memory");
        }
        index = constantPoolAdd(s, kv);
        if (index < 0) {
            context->FreeAtom(member);
            c->hard = true;
            return directBail(c, "out of memory");
        }
        JSAtom katom = directAtom(c, member);
        context->FreeAtom(member);
        D_TRY(directNext(c));
        if (s->token.value == '=') {
            D_TRY(directNext(c));
            known = false;
            rev = 2;
            if (s->token.value == TOK_STRING) {
                int t2 = peekToken(s, FALSE);
                if (t2 == ',' || t2 == '}')
                    rev = 0;
            }
            if (s->token.value == TOK_NUMBER && s->token.u.number.value.tag() == JS_TAG_INT) {
                int t2 = peekToken(s, FALSE);
                if (t2 == ',' || t2 == '}') {
                    known = true;
                    rev = 1;
                    nextValue = s->token.u.number.value.as_int();
                }
            }
            D_TRY(directAssign(c, d + 1));
        } else {
            if (!known)
                return directBail(c, "enum initializer");
            directLdkInt(c, v, nextValue);
        }
        if (isId) {
            directAtom(c, katom);
            directVput(c, v, katom, 1);
        }
        if (known) {
            if (nextValue == INT32_MAX)
                known = false;
            else
                nextValue++;
        }
        if (rev == 1) {
            directLdkConstantPool(c, k, index);
            directOperation(c, IROp::defidx_any, t, v, k);
        } else if (rev == 2) {
            uint32_t lskip = directLabel(c);
            int nidx = constantPoolAdd(s, context->NewString(CSTR("number")));
            if (nidx < 0) { c->hard = true; return directBail(c, "out of memory"); }
            directOperation(c, IROp::typeof_any, k2, v);
            directLdkConstantPool(c, k, nidx);
            directOperation(c, IROp::seq_any, D_BT, k2, k);
            directJump(c, IROp::jfalse_boolean, D_BT, lskip);
            directLdkConstantPool(c, k, index);
            directOperation(c, IROp::defidx_any, t, v, k);
            directBind(c, lskip);
        }
        directK(c, IROp::deff_any, t, v, directConst(c, ConstKind::atom, (uint64_t)katom));
        if (s->token.value != ',')
            break;
        D_TRY(directNext(c));
    }
    directPopScope(c, previousScope);
    D_TRY(directExpect(c, '}'));
    directSetty(c, d, JSStaticType::JS_TYPE_NONE);
    return true;
}

/* the completion value of a script is kept in a hidden local */
static void directEvalretUndef(DCtx *c)
{
    if (c->functionDefinition->evalReturnValueIndex >= 0)
        directOperation(c, IROp::ld_undef, D_ARG(c->D->parameterCount + c->functionDefinition->evalReturnValueIndex));
}

static bool directExpressionStatement(DCtx *c)
{
    if (!directExpression(c, c->base))
        return false;
    if (c->functionDefinition->evalReturnValueIndex >= 0)
        directOperation(c, IROp::mov_any, D_ARG(c->D->parameterCount + c->functionDefinition->evalReturnValueIndex), directTemporary(c, c->base));
    return directSemi(c);
}

/* a function declaration statement: the closure is created where the scope is entered */
static bool directFunctionDeclaration(DCtx *c)
{
    JSFunctionDef *ch;
    bool found = false;
    ch = directTakeChild(c);
    if (!ch)
        return directBail(c, "unsupported function kind");
    for (int i = 0; i < c->functionDefinition->arg_count && !found; i++)
        found = c->functionDefinition->arguments[i].functionPoolIndex == ch->parentConstantPoolIndex;
    for (int i = 0; i < c->functionDefinition->variableCount && !found; i++)
        found = c->functionDefinition->variables[i].functionPoolIndex == ch->parentConstantPoolIndex;
    for (int i = 0; i < c->functionDefinition->globalVariableCount && !found; i++)
        found = c->functionDefinition->globalVariables[i].constantPoolIndex == ch->parentConstantPoolIndex;
    if (!found && ch->parentConstantPoolIndex >= 0 && ch->func_name != JS_ATOM_NULL &&
        ch->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_VAR) {
        /* a function statement under a label: the closure is created and stored where it stands */
        uint32_t t = directTemporary(c, c->base);
        int save = c->currentScope;
        directK(c, IROp::closure, t, IR_NO_REG, directConst(c, ConstKind::func, (uint64_t)ch->parentConstantPoolIndex));
        D_TRY(directSkipChild(c, ch));
        directAtom(c, ch->func_name);
        c->currentScope = 0;
        directVput(c, t, ch->func_name, 0);
        c->currentScope = save;
        directVput(c, t, ch->func_name, 1);
        return !c->why && !c->hard;
    }
    if (!found || ch->parentConstantPoolIndex < 0)
        return directBail(c, "function declaration site");
    if (ch->annexbVariable && !(c->functionDefinition->jsMode & JS_MODE_STRICT) && c->currentScope != c->functionDefinition->bodyScope) {
        /* annex B.3.3: evaluating the declaration copies the block binding to the function scope */
        int save = c->currentScope;
        directVget(c, directTemporary(c, c->base), ch->func_name, 0);
        c->currentScope = 0;
        directVput(c, directTemporary(c, c->base), ch->func_name, 0);
        c->currentScope = save;
    }
    return directSkipChild(c, ch);
}

/* skip the clauses of an import or export statement that define no code: the module
   entries are recorded by the stack parser */
static bool directSkipModuleClause(DCtx *c)
{
    JSParseState *s = c->s;
    int braces = 0;
    bool seenString = false, afterFrom = false, first = true;
    for (;;) {
        int token = s->token.value;
        if (token == TOK_EOF || token == '=')
            return directBail(c, "module clause");
        if (token == '{') braces++;
        if (token == '}') braces--;
        if (token == TOK_IDENT && braces == 0 && s->token.u.identifier.atom == JS_ATOM_from)
            afterFrom = true;
        if (token == TOK_STRING && braces == 0 && (afterFrom || first)) {
            D_TRY(directNext(c));
            seenString = true;
            if (s->token.value == TOK_WITH) {
                D_TRY(directNext(c));
                if (s->token.value != '{')
                    return directBail(c, "module clause");
                while (s->token.value != '}') {
                    if (s->token.value == TOK_EOF)
                        return directBail(c, "module clause");
                    D_TRY(directNext(c));
                }
                D_TRY(directNext(c));
            }
            break;
        }
        if (token == '}' && braces == 0) {
            D_TRY(directNext(c));
            if (!(s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_from))
                break;
            continue;
        }
        first = false;
        D_TRY(directNext(c));
    }
    (void)seenString;
    return directSemi(c);
}

/* copy a variable of the namespace body onto the namespace object (argument 0) */
static void directNanosecondsDefine(DCtx *c, JSAtom a, int d)
{
    JSAtom nsarg = c->functionDefinition->arguments[0].var_name;
    directAtom(c, nsarg);
    directVget(c, directTemporary(c, d), nsarg, 0);
    c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
    directVget(c, directTemporary(c, d + 1), a, 0);
    c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
    directAtom(c, a);
    directK(c, IROp::deff_any, directTemporary(c, d), directTemporary(c, d + 1), directConst(c, ConstKind::atom, a));
}

/* after the declaration of exported names: see js_namespace_export_sync */
static void directNanosecondsSync(DCtx *c, int first, int end)
{
    JSFunctionDef *functionDefinition = c->functionDefinition;
    for (int i = first; i < end; i++) {
        JSAtom a = functionDefinition->variables[i].var_name;
        bool dup = false;
        char buffer[8];
        if (a == JS_ATOM_NULL || a == JS_ATOM__default_ || a == JS_ATOM_this ||
            a == JS_ATOM_new_target || a == JS_ATOM_arguments || functionDefinition->variables[i].isEnumMember)
            continue;
        const char *nm = JS_AtomGetStr(c->context, buffer, sizeof(buffer), a);
        if (nm[0] == '<' || nm[0] == '#' || nm[0] == '*')
            continue;
        for (int j = first; j < i; j++)
            if (functionDefinition->variables[j].var_name == a)
                dup = true;
        if (!dup)
            directNanosecondsDefine(c, a, c->base);
    }
}

/* namespace N { ... }: the body is a function called with the namespace object */
static bool directNamespace(DCtx *c, bool exported, bool keyword = true)
{
    JSParseState *s = c->s;
    int d = c->base;
    uint32_t t = directTemporary(c, d), v = directTemporary(c, d + 1);
    uint32_t lhave = directLabel(c);
    JSFunctionDef *ch;
    if (keyword)
        D_TRY(directNext(c));
    if (s->token.value != TOK_IDENT || s->token.u.identifier.isReserved)
        return directBail(c, "namespace name");
    JSAtom name = directAtom(c, s->token.u.identifier.atom);
    D_TRY(directNext(c));
    if (s->token.value != '{' && s->token.value != '.')
        return directBail(c, "namespace name");
    ch = directTakeChild(c);
    if (!ch || !ch->is_namespace || ch->parentConstantPoolIndex < 0)
        return directBail(c, "namespace body");
    directK(c, IROp::closure, t, IR_NO_REG, directConst(c, ConstKind::func, (uint64_t)ch->parentConstantPoolIndex));
    D_TRY(directSkipChild(c, ch));
    directVget(c, v, name, 0);
    directJump(c, IROp::jtrue_any, v, lhave);
    directOperation(c, IROp::new_object, v);
    directVput(c, v, name, 0);
    directBind(c, lhave);
    directCall(c, IROp::call, t, t, IR_NO_REG, v, 1);
    if (exported)
        directNanosecondsDefine(c, name, d);
    return true;
}

static bool directSubtract(DCtx *c)
{
    c->nolet = true;
    return directStatement(c);
}

static bool directStatement(DCtx *c)
{
    JSParseState *s = c->s;
    bool ok = true;
    bool nolet = c->nolet;
    c->nolet = false;

    directHere(c);
    if (c->types && s->token.value == '@') {
        D_TRY(directDecorators(c, c->base, c->cdec, &c->ncdec));
        if (s->token.value != TOK_CLASS && s->token.value != TOK_EXPORT)
            return directBail(c, "decorator");
    }
    if (c->types && c->functionDefinition->is_namespace && s->token.value == TOK_EXPORT) {
        int ri;
        D_TRY(directNext(c));
        if (s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_namespace &&
            peekToken(s, TRUE) == TOK_IDENT)
            return directNamespace(c, true);
        ri = c->nanosecondsRi++;
        D_TRY(directStatement(c));
        if (ri >= c->functionDefinition->nanosecondsRangeCount)
            return directBail(c, "namespace export");
        directNanosecondsSync(c, c->functionDefinition->nanosecondsRanges[2 * ri], c->functionDefinition->nanosecondsRanges[2 * ri + 1]);
        return !c->why && !c->hard;
    }
    if (c->types && s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_namespace &&
        peekToken(s, TRUE) == TOK_IDENT && !s->token.u.identifier.isReserved)
        return directNamespace(c, false);
    if (c->functionDefinition->module && (s->token.value == TOK_IMPORT || s->token.value == TOK_EXPORT)) {
        if (s->token.value == TOK_IMPORT) {
            int nt = peekToken(s, FALSE);
            if (nt == '(' || nt == '.')
                return directExpressionStatement(c); /* import(...) and import.meta */
            D_TRY(directNext(c));
            if (c->types && s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved && peekToken(s, TRUE) == '=') {
                /* 'import A = require("m")' is a namespace import (the stack parser recorded it), and
                   'import A = N.b' is a variable */
                JSAtom alias = directAtom(c, s->token.u.identifier.atom);
                D_TRY(directNext(c));
                D_TRY(directNext(c));
                if (s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_require && peekToken(s, TRUE) == '(') {
                    while (s->token.value != ')') {
                        if (s->token.value == TOK_EOF)
                            return directBail(c, "module clause");
                        D_TRY(directNext(c));
                    }
                    D_TRY(directNext(c));
                    {
                        /* the alias is the "export=" value of the module, else its namespace */
                        char nb[96], an[48];
                        JSAtom hid;
                        uint32_t r0 = directTemporary(c, c->base), r1 = directTemporary(c, c->base + 1), r2 = directTemporary(c, c->base + 2);
                        snprintf(nb, sizeof(nb), "<require:%s>", JS_AtomGetStr(c->context, an, sizeof(an), alias));
                        hid = c->context->NewAtomLen(nb, strlen(nb));
                        if (hid == JS_ATOM_NULL) { c->hard = true; return directBail(c, "out of memory"); }
                        directDecHelper(c, r0, jsRequireValue, 1);
                        directVget(c, r1, hid, 0);
                        c->D->instructions[c->D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
                        directCall(c, IROp::call, r2, r0, IR_NO_REG, r1, 1);
                        directVput(c, r2, alias, 0);
                        for (int k = 0; k < 3; k++)
                            directSetty(c, c->base + k, JSStaticType::JS_TYPE_NONE);
                    }
                    return directSemi(c);
                }
                D_TRY(directAssign(c, c->base));
                directVput(c, directTemporary(c, c->base), alias, 0);
                return directSemi(c);
            }
            return directSkipModuleClause(c);
        }
        D_TRY(directNext(c));
        if (c->types && s->token.value == '=') {
            /* 'export = expr' is the default export */
            D_TRY(directNext(c));
            D_TRY(directAssign(c, c->base));
            directVput(c, directTemporary(c, c->base), JS_ATOM__default_, 1);
            return directSemi(c);
        }
        if (c->types && s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved) {
            JSAtom a = s->token.u.identifier.atom;
            int pk = peekToken(s, TRUE);
            if (a == JS_ATOM_declare && pk != '=') {
                if (jsParseDeclare(s)) { c->hard = true; return directBail(c, "lexer error"); }
                return !c->why && !c->hard;
            }
            if (a == JS_ATOM_as && pk == TOK_IDENT) {
                /* 'export as namespace Name;' */
                D_TRY(directNext(c));
                D_TRY(directNext(c));
                D_TRY(directNext(c));
                return directSemi(c);
            }
            if (a == JS_ATOM_type && (pk == '{' || pk == '*')) {
                D_TRY(directNext(c));
                return directSkipModuleClause(c);
            }
            if (a == JS_ATOM_namespace && pk == TOK_IDENT)
                return directNamespace(c, false);
        }
        if (c->types && s->token.value == '@') {
            D_TRY(directDecorators(c, c->base, c->cdec, &c->ncdec));
            if (s->token.value != TOK_CLASS)
                return directBail(c, "decorator");
        }
        if (s->token.value == '{' || s->token.value == '*')
            return directSkipModuleClause(c);
        if (s->token.value == TOK_DEFAULT) {
            D_TRY(directNext(c));
            if (c->types && s->token.value == '@') {
                D_TRY(directDecorators(c, c->base, c->cdec, &c->ncdec));
                if (s->token.value != TOK_CLASS)
                    return directBail(c, "export default declaration");
            }
            if (c->types && s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_abstract &&
                peekToken(s, TRUE) == TOK_IDENT)
                D_TRY(directNext(c));
            if (s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_async && peekToken(s, TRUE) == TOK_FUNCTION) {
                /* an async function declaration */
            } else if (s->token.value != TOK_CLASS && s->token.value != TOK_FUNCTION) {
                D_TRY(directAssign(c, c->base));
                directNameAnon(c, c->base, JS_ATOM_default);
                directVput(c, directTemporary(c, c->base), JS_ATOM__default_, 1);
                return directSemi(c);
            }
        } else
        if (s->token.value != TOK_VAR && s->token.value != TOK_LET && s->token.value != TOK_CONST &&
            s->token.value != TOK_FUNCTION && s->token.value != TOK_CLASS &&
            !(s->token.value == TOK_IDENT && c->types) && !(c->types && (s->token.value == TOK_ENUM || s->token.value == TOK_INTERFACE)) &&
            !(s->token.value == TOK_IDENT && s->token.u.identifier.atom == JS_ATOM_async))
            return directBail(c, "export form");
        /* an exported declaration: compiled as the declaration */
    }
    if (++c->depth > 100) {
        c->depth--;
        return directBail(c, "nesting too deep");
    }
    if (s->token.value == TOK_IDENT && tokenIsPseudoKeyword(s, JS_ATOM_using)) {
        int nt = peekToken(s, TRUE);
        if (nt == TOK_IDENT || nt == TOK_OF) {
            ok = directNext(c) && directUsingDeclaration(c, false);
            c->depth--;
            return ok && !c->hard && !c->why;
        }
    } else if (s->token.value == TOK_AWAIT && (c->functionDefinition->functionKind & JS_FUNC_ASYNC)) {
        JSParsePos position;
        jsParseGetPosition(s, &position);
        if (!directNext(c)) { c->depth--; return false; }
        if (s->token.value == TOK_IDENT && tokenIsPseudoKeyword(s, JS_ATOM_using)) {
            int nt = peekToken(s, TRUE);
            if (nt == TOK_IDENT || nt == TOK_OF) {
                ok = directNext(c) && directUsingDeclaration(c, true);
                c->depth--;
                return ok && !c->hard && !c->why;
            }
        }
        if (jsParseSeekToken(s, &position)) { c->hard = true; c->depth--; return directBail(c, "lexer error"); }
    }
    switch (s->token.value) {
    case '{':
        ok = directNext(c) && directBlockRest(c);
        break;
    case ';':
        ok = directNext(c);
        break;
    case TOK_DEBUGGER:
        ok = directNext(c) && directSemi(c);
        break;
    case TOK_VAR: case TOK_LET: case TOK_CONST: {
        int token = s->token.value;
        if (token == TOK_CONST && c->types && peekToken(s, FALSE) == TOK_ENUM) {
            ok = directNext(c) && directEnum(c);
            break;
        }
        ok = directNext(c) && directVariable(c, token) && directSemi(c);
        break;
    }
    case TOK_RETURN:
        if (!directNext(c)) { ok = false; break; }
        if (s->token.value == ';' || s->token.value == '}' || s->gotLf) {
            directReturnValueVoid(c);
            if (s->token.value == ';')
                ok = directNext(c);
        } else {
            ok = directExpression(c, c->base);
            if (ok && c->functionDefinition->functionKind != JS_FUNC_NORMAL) {
                ok = directSuspendReturn(c, directTemporary(c, c->base)) && directSemi(c);
            } else if (ok) {
                if (c->functionDefinition->returnValueType != JSStaticType::JS_TYPE_NONE) {
                    if (c->types && c->functionDefinition->returnValueType == JSStaticType::JS_TYPE_I32 &&
                        directTy(c, c->base) == JSStaticType::JS_TYPE_F64) {
                        directTypeErrorAssign(c, JS_ATOM_NULL, true);
                        ok = false;
                        break;
                    }
                    directCheck(c, directTemporary(c, c->base), c->functionDefinition->returnValueType);
                }
                directFinalReturn(c, directTemporary(c, c->base));
                ok = directSemi(c);
            }
        }
        break;
    case TOK_THROW:
        ok = directNext(c) && directExpression(c, c->base);
        if (ok) {
            directOperation(c, IROp::throw_any, directTemporary(c, c->base));
            ok = directSemi(c);
        }
        break;
    case TOK_IF: {
        uint32_t lelse = directLabel(c), lend = directLabel(c);
        int prev;
        if (!directNext(c)) { ok = false; break; }
        prev = directPushScope(c);
        directEvalretUndef(c);
        if (!directParenExpression(c, c->base)) { ok = false; break; }
        directConditionJump(c, c->base, false, lelse);
        if (!directSubtract(c)) { ok = false; break; }
        if (s->token.value == TOK_ELSE) {
            directJump(c, IROp::jmp, IR_NO_REG, lend);
            directBind(c, lelse);
            if (!directNext(c) || !directSubtract(c)) { ok = false; break; }
            directBind(c, lend);
        } else {
            directBind(c, lelse);
        }
        directPopScope(c, prev);
        break;
    }
    case TOK_WHILE: {
        uint32_t ltop = directLabel(c), lbrk = directLabel(c);
        if (c->nloops >= 16) { ok = directBail(c, "loops too deep"); break; }
        if (!directNext(c)) { ok = false; break; }
        directEvalretUndef(c);
        directBind(c, ltop);
        if (!directParenExpression(c, c->base)) { ok = false; break; }
        directConditionJump(c, c->base, false, lbrk);
        directPushLoop(c, lbrk, ltop);
        ok = directSubtract(c);
        c->nloops--;
        if (!ok) break;
        directJump(c, IROp::jmp, IR_NO_REG, ltop);
        directBind(c, lbrk);
        break;
    }
    case TOK_DO: {
        uint32_t ltop = directLabel(c), lcont = directLabel(c), lbrk = directLabel(c);
        if (c->nloops >= 16) { ok = directBail(c, "loops too deep"); break; }
        if (!directNext(c)) { ok = false; break; }
        directBind(c, ltop);
        directEvalretUndef(c);
        directPushLoop(c, lbrk, lcont);
        ok = directSubtract(c);
        c->nloops--;
        if (!ok) break;
        if (s->token.value != TOK_WHILE) { ok = directBail(c, "do without while"); break; }
        if (!directNext(c)) { ok = false; break; }
        directBind(c, lcont);
        if (!directParenExpression(c, c->base)) { ok = false; break; }
        directConditionJump(c, c->base, true, ltop);
        directBind(c, lbrk);
        if (s->token.value == ';')
            ok = directNext(c);
        break;
    }
    case TOK_FOR: {
        uint32_t ltest = directLabel(c), lcont = directLabel(c), lbrk = directLabel(c);
        int prev, i0 = 0, nblock = 0;
        DInst *block = NULL;
        bool hasIncr = false, isAwait = false;
        if (c->nloops >= 16) { ok = directBail(c, "loops too deep"); break; }
        if (!directNext(c)) { ok = false; break; }
        directEvalretUndef(c);
        if (s->token.value == TOK_AWAIT) {
            if (c->functionDefinition->functionKind != JS_FUNC_ASYNC && c->functionDefinition->functionKind != JS_FUNC_ASYNC_GENERATOR) {
                ok = directBail(c, "for await outside an async function"); break;
            }
            isAwait = true;
            if (!directNext(c)) { ok = false; break; }
        }
        if (s->token.value != '(') { ok = directBail(c, "for await"); break; }
        if (!directNext(c)) { ok = false; break; }
        prev = directPushScope(c);
        {
            /* for (var|let|const x of|in e) and for (x of|in e) */
            JSParsePos hp;
            JSAtom hname = JS_ATOM_NULL;
            int htok = 0;
            bool inof = false, husing = false, husingAsync = false;
            DInst *hblock = NULL;
            int hn = 0;
            jsParseGetPosition(s, &hp);
            if (tokenIsPseudoKeyword(s, JS_ATOM_let)) {
                /* sloppy mode: let is a declaration when a binding follows */
                int r = isLet(s, DECL_MASK_OTHER);
                if (r < 0) { c->hard = true; ok = directBail(c, "lexer error"); break; }
                if (r) s->token.value = TOK_LET;
            }
            if (s->token.value == TOK_VAR || s->token.value == TOK_LET || s->token.value == TOK_CONST) {
                htok = s->token.value;
                if (!directNext(c)) { ok = false; break; }
            }
            if (!htok && !isAwait && s->token.value == TOK_AWAIT && (c->functionDefinition->functionKind & JS_FUNC_ASYNC)) {
                /* for (await using x of e) */
                if (!directNext(c)) { ok = false; break; }
                if (directUsingHead(c, true)) {
                    husing = husingAsync = true; htok = TOK_CONST;
                    if (!directNext(c)) { ok = false; break; }
                } else if (jsParseSeekToken(s, &hp)) { c->hard = true; ok = directBail(c, "lexer error"); break; }
            } else if (!htok && directUsingHead(c, false)) {
                /* for (using x of e): the resource is disposed at the end of each iteration */
                husing = true; htok = TOK_CONST;
                if (!directNext(c)) { ok = false; break; }
            }
            int lvh = 0;
            bool brkExpression = false;
            if (!htok && (s->token.value == '[' || s->token.value == '{')) {
                int after = jsParseSkipParensToken(s, NULL, FALSE);
                brkExpression = after != TOK_IN && after != TOK_OF && after != ';' && after != -1;
            }
            if (!htok && (s->token.value == TOK_THIS || s->token.value == TOK_SUPER || s->token.value == '(' || brkExpression ||
                          (s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved &&
                           (peekToken(s, FALSE) == '.' || peekToken(s, FALSE) == '[' || peekToken(s, FALSE) == '(' ||
                            peekToken(s, FALSE) == TOK_QUESTION_MARK_DOT)))) {
                lvh = directForHeadKind(c, &hp);
                if (c->hard) { ok = directBail(c, "lexer error"); break; }
            }
            if (lvh) {
                /* an expression head 'o.p' or 'a[i]': stored after the next value is read */
                bool of_ = lvh == 2;
                int b0 = c->base, V0 = of_ ? b0 + 3 : b0 + 1, X, i0h;
                uint32_t tt;
                if (b0 > 130 || c->tdepth > 12 || c->nits >= 15) { ok = directBail(c, "for-of too deep"); break; }
                c->base = of_ ? b0 + 4 : b0 + 2;
                X = c->base;
                tt = directTemporary(c, X);
                i0h = c->D->ninsts;
                if (!directPostfix(c, X)) { ok = false; break; }
                if (!(tokenIsPseudoKeyword(s, JS_ATOM_of) || s->token.value == TOK_IN)) {
                    ok = directBail(c, "for head target"); break;
                }
                if (!directLvalueValid(c, X) && c->callEnd == (uint32_t)c->D->ninsts) {
                    /* Annex B: a call as the target throws a ReferenceError after each value is read */
                    directCallTargetThrow(c, tt);
                } else if (!directLvalueValid(c, X)) {
                    ok = directBail(c, "for head target"); break;
                } else if (c->lv.kind == 2) {
                    DInst *g = &c->D->instructions[c->D->ninsts - 1];
                    uint32_t k = g->k; bool pv = g->op == (uint16_t)IROp::getpriv_any;
                    c->D->ninsts--;
                    directSetm(c, pv, tt, directTemporary(c, V0), k);
                } else if (c->lv.kind == 3 && directLastGetidx(c, X)) {
                    c->D->ninsts--;
                    directOperation(c, IROp::setidx_any, tt, directTemporary(c, X + 1), directTemporary(c, V0));
                } else if (c->lv.kind == 1 && c->D->instructions[c->D->ninsts - 1].kind == DK_VGET &&
                           c->D->instructions[c->D->ninsts - 1].c == 0 &&
                           !hasWithScope(c->functionDefinition, (int)c->D->instructions[c->D->ninsts - 1].b)) {
                    /* a variable in parentheses */
                    JSAtom a = (JSAtom)c->D->instructions[c->D->ninsts - 1].imm;
                    c->D->ninsts--;
                    directVput(c, directTemporary(c, V0), a, 0);
                } else if (c->lv.kind == 5 && c->D->instructions[c->D->ninsts - 1].op == (uint16_t)IROp::getsuperval_any) {
                    c->D->ninsts--;
                    directTemporary(c, X + 3);
                    directOperation(c, IROp::mov_any, directTemporary(c, X + 3), directTemporary(c, V0));
                    directOperation(c, IROp::putsuperval_any, tt);
                } else {
                    ok = directBail(c, "for head target"); break;
                }
                c->lv.kind = 0; c->lastKind = 0;
                for (int k = X; k < X + 3; k++) directSetty(c, k, JSStaticType::JS_TYPE_NONE);
                hblock = directCut(c, i0h, &hn);
                c->base = b0;
                if (c->hard || c->why) { c->context->Free(hblock); ok = false; break; }
                inof = true;
            } else if (s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved) {
                hname = s->token.u.identifier.atom;
                directAtom(c, hname);  /* the function keeps it: the token drops its reference */
                if (!directNext(c)) { ok = false; break; }
                if (htok == TOK_VAR && s->token.value == '=') {
                    /* Annex B: for (var a = e in o) */
                    const uint8_t *ip = directFindIn(c);
                    if (c->hard) { ok = directBail(c, "lexer error"); break; }
                    if (ip) {
                        c->noinPointer = ip;
                        directAtom(c, hname);
                        if (!directNext(c) || !directAssign(c, c->base)) { c->noinPointer = NULL; ok = false; break; }
                        c->noinPointer = NULL;
                        directNameAnon(c, c->base, hname);
                        directVput(c, directTemporary(c, c->base), hname, 0);
                    }
                }
                inof = tokenIsPseudoKeyword(s, JS_ATOM_of) || s->token.value == TOK_IN;
                if (inof && hname == JS_ATOM_async && tokenIsPseudoKeyword(s, JS_ATOM_of) && peekToken(s, FALSE) == TOK_ARROW)
                    inof = false;  /* for (async of => {}; ...) */
            } else if (s->token.value == '[' || s->token.value == '{') {
                /* a destructuring head: the pattern is emitted now to keep the source order of
                   the functions it contains, and pasted after the next value is read */
                int after = jsParseSkipParensToken(s, NULL, FALSE);
                if (after == TOK_IN || after == TOK_OF) {
                    bool of_ = after == TOK_OF;
                    int b0 = c->base;
                    int V0 = of_ ? b0 + 3 : b0 + 1;
                    int i0h;
                    if (b0 > 130 || c->tdepth > 12 || c->nits >= 15) { ok = directBail(c, "for-of too deep"); break; }
                    c->base = of_ ? b0 + 4 : b0 + 2;
                    i0h = c->D->ninsts;
                    if (!directPat(c, V0, htok == TOK_LET || htok == TOK_CONST ? 1 : 0)) { ok = false; break; }
                    hblock = directCut(c, i0h, &hn);
                    c->base = b0;
                    if (c->hard || c->why) { c->context->Free(hblock); ok = false; break; }
                    inof = tokenIsPseudoKeyword(s, JS_ATOM_of) || s->token.value == TOK_IN;
                    if (!inof) { c->context->Free(hblock); ok = directBail(c, "for head pattern"); break; }
                }
            }
            if (!inof) {
                if (jsParseSeekToken(s, &hp)) { c->hard = true; ok = directBail(c, "lexer error"); break; }
            } else {
                bool isOf = s->token.value != TOK_IN;
                if (isAwait && !isOf) { c->context->Free(hblock); ok = directBail(c, "for await in"); break; }
                int base0 = c->base, I = base0, E, V;
                uint32_t lcont = directLabel(c), lbrk = directLabel(c), ldone = directLabel(c), lexc = IR_NO_LABEL;
                DLoop *l;
                DInst *nx;
                if (base0 > 130 || c->tdepth > 12 || c->nits >= 15) { ok = directBail(c, "for-of too deep"); break; }
                if (hname != JS_ATOM_NULL) directAtom(c, hname);
                if (!directNext(c)) { c->context->Free(hblock); ok = false; break; }
                if (isOf ? !directAssign(c, base0) : !directExpression(c, base0)) { c->context->Free(hblock); ok = false; break; }
                directLeave(c, c->currentScope);  /* close the scope after the expression: the closures see the TDZ values */
                if (isOf) {
                    directOperation(c, isAwait ? IROp::forawait_start : IROp::forof_start, directTemporary(c, I), directTemporary(c, I));
                    directTemporary(c, I + 1);
                    E = I + 2; V = I + 3;
                    if (isAwait)
                        directTemporary(c, I + 4);
                } else {
                    directOperation(c, IROp::forin_start, directTemporary(c, I), directTemporary(c, I));
                    V = I + 1; E = 0;
                }
                if (!directExpect(c, ')')) { c->context->Free(hblock); ok = false; break; }
                directPushLoop(c, lbrk, lcont);
                l = &c->loops[c->nloops - 1];
                l->scope = prev;
                if (isOf) {
                    lexc = directLabel(c);
                    directJump(c, IROp::settry, directTemporary(c, E), lexc);
                    c->tdepth++;
                    l->ctdepth = c->tdepth;
                    c->its[c->nits].level = c->tdepth;
                    c->its[c->nits].isAsync = isAwait;
                    c->its[c->nits++].reg = I;
                    c->base = base0 + (isAwait ? 5 : 4);
                } else {
                    c->base = base0 + 2;
                }
                directBind(c, lcont);
                if (isAwait) {
                    /* exceptions of next() do not close the iterator */
                    directOperation(c, IROp::endtry, IR_NO_REG);
                    directOperation(c, IROp::forawait_next, directTemporary(c, V), directTemporary(c, I));
                    directImm(c, IROp::susp, directTemporary(c, V), IR_NO_REG, 0);
                    directOperation(c, IROp::recv_any, directTemporary(c, V));
                    directOperation(c, IROp::getvaldone_any, directTemporary(c, V), directTemporary(c, I));
                    directJump(c, IROp::settry, directTemporary(c, E), lexc);
                    directJump(c, IROp::jtrue_any, directTemporary(c, V + 1), ldone);
                } else {
                nx = directNew(c, (uint16_t)(isOf ? IROp::forof_next : IROp::forin_next), DK_PLAIN);
                nx->a = directTemporary(c, V); nx->b = directTemporary(c, I); nx->label = ldone;
                }
                if (husing) {
                    JSValue nv = c->context->AtomToString(hname);
                    JSAtom mname;
                    uint32_t m = directTemporary(c, c->base);
                    if (JS_IsException(nv)) { c->hard = true; ok = directBail(c, "out of memory"); break; }
                    nv = JS_ConcatString(c->context, c->context->NewString(CSTR("<dispose>")), nv);
                    if (JS_IsException(nv)) { c->hard = true; ok = directBail(c, "out of memory"); break; }
                    mname = c->context->ValueToAtom(nv);
                    c->context->FreeValue(nv);
                    if (mname == JS_ATOM_NULL) { c->hard = true; ok = directBail(c, "out of memory"); break; }
                    directAtom(c, mname);
                    c->context->FreeAtom(mname);
                    directImm(c, IROp::usingchk_any, m, directTemporary(c, V), husingAsync ? 1 : 0);
                    directVput(c, m, mname, 1);
                    directVput(c, directTemporary(c, V), hname, 1);
                    if (!directUsingOpen(c, husingAsync)) { ok = false; break; }
                } else if (hname != JS_ATOM_NULL)
                    directVput(c, directTemporary(c, V), hname, htok == TOK_LET || htok == TOK_CONST ? 1 : 0);
                else if (!directPaste(c, hblock, hn)) { hblock = NULL; ok = false; break; }
                ok = directSubtract(c);
                c->nloops--;
                if (!ok) break;
                if (husing && !directUsingClose(c)) { ok = false; break; }
                directLeave(c, c->currentScope);  /* the closures of the iteration */
                directJump(c, IROp::jmp, IR_NO_REG, lcont);
                directBind(c, ldone);
                if (isOf) {
                    directOperation(c, IROp::endtry, IR_NO_REG);
                    c->tdepth--; c->nits--;
                    directJump(c, IROp::jmp, IR_NO_REG, lbrk);
                    directBind(c, lexc);
                    directOperation(c, IROp::iterclose_throw, directTemporary(c, I), directTemporary(c, E));
                }
                directBind(c, lbrk);
                c->base = base0;
                directPopScope(c, prev);
                break;
            }
        }
        bool cusing = false, cusingAsync = false;
        if (directUsingHead(c, false)) {
            cusing = true;
        } else if (s->token.value == TOK_AWAIT && (c->functionDefinition->functionKind & JS_FUNC_ASYNC)) {
            JSParsePos ap;
            jsParseGetPosition(s, &ap);
            if (!directNext(c)) { ok = false; break; }
            if (directUsingHead(c, true)) cusing = cusingAsync = true;
            else if (jsParseSeekToken(s, &ap)) { c->hard = true; ok = directBail(c, "lexer error"); break; }
        }
        if (cusing) {
            /* for (using x = e; ...): disposed when the loop ends */
            int savedMicroseconds = c->usingScope;
            bool as = cusingAsync;
            c->usingScope = c->currentScope;
            if (!directNext(c) || !directUsingDeclaration(c, as)) { c->usingScope = savedMicroseconds; ok = false; break; }
            c->usingScope = savedMicroseconds;
            directLeave(c, c->currentScope);
        }
        if (!cusing && s->token.value != ';') {
            int token = s->token.value;
            if (tokenIsPseudoKeyword(s, JS_ATOM_let)) {
                int r = isLet(s, DECL_MASK_OTHER);
                if (r < 0) { c->hard = true; ok = directBail(c, "lexer error"); break; }
                if (r) token = TOK_LET;
            }
            if (token == TOK_VAR || token == TOK_LET || token == TOK_CONST) {
                if (!directNext(c) || !directVariable(c, token)) { ok = false; break; }
            } else {
                if (!directExpression(c, c->base)) { ok = false; break; }
            }
        }
        if (!cusing) {
            if (s->token.value != ';') { ok = directBail(c, "for in or of"); break; }
            directLeave(c, c->currentScope);  /* the closures before the first iteration */
            if (!directNext(c)) { ok = false; break; }
        }
        directBind(c, ltest);
        if (s->token.value != ';') {
            if (!directExpression(c, c->base)) { ok = false; break; }
            directConditionJump(c, c->base, false, lbrk);
        }
        if (!directExpect(c, ';')) { ok = false; break; }
        /* the increment is parsed first and emitted after the body */
        i0 = c->D->ninsts;
        if (s->token.value != ')') {
            hasIncr = true;
            if (!directExpression(c, c->base)) { ok = false; break; }
        }
        if (!directExpect(c, ')')) { ok = false; break; }
        if (hasIncr) {
            nblock = c->D->ninsts - i0;
            if (nblock > 0) {
                block = (DInst *)c->context->Malloc((size_t)nblock * sizeof(DInst));
                if (!block) { c->hard = true; ok = directBail(c, "out of memory"); break; }
                memcpy(block, c->D->instructions + i0, (size_t)nblock * sizeof(DInst));
                c->D->ninsts = i0;
            }
        }
        directPushLoop(c, lbrk, lcont);
        ok = directSubtract(c);
        c->nloops--;
        if (ok) {
            directLeave(c, c->currentScope);  /* the closures of the iteration */
            directBind(c, lcont);
            for (int i = 0; i < nblock && ok; i++) {
                DInst *in = directNew(c, 0, DK_PLAIN);
                *in = block[i];
                ok = !c->hard && !c->why;
            }
            directJump(c, IROp::jmp, IR_NO_REG, ltest);
            directBind(c, lbrk);
            if (cusing && !directUsingClose(c)) ok = false;
            directPopScope(c, prev);
        }
        c->context->Free(block);
        break;
    }
    case TOK_BREAK: case TOK_CONTINUE: {
        bool isBreak = s->token.value == TOK_BREAK;
        if (!directNext(c)) { ok = false; break; }
        DLoop *target = NULL;
        if (s->token.value == TOK_IDENT && !s->gotLf && !s->token.u.identifier.isReserved) {
            JSAtom name = s->token.u.identifier.atom;
            for (int i = c->nloops - 1; i >= 0 && !target; i--)
                if (c->loops[i].name == name)
                    target = &c->loops[i];
            if (!target || (!isBreak && target->cont == IR_NO_LABEL)) { ok = directBail(c, "unknown jump label"); break; }
            if (!directNext(c)) { ok = false; break; }
        } else {
            for (int i = c->nloops - 1; i >= 0 && !target; i--) {
                if (c->loops[i].block)
                    continue;
                if (isBreak || c->loops[i].cont != IR_NO_LABEL)
                    target = &c->loops[i];
            }
            if (!target) { ok = directBail(c, "jump outside a loop"); break; }
        }
        ok = directEmitJump(c, (int)(target - c->loops), isBreak) && directSemi(c);
        break;
    }
    case TOK_CLASS:
        ok = directClass(c, c->base, false);
        break;
    case TOK_ENUM:
        ok = directEnum(c);
        break;
    case TOK_FUNCTION:
        ok = directFunctionDeclaration(c);
        break;
    case TOK_TRY: {
        uint32_t lend = directLabel(c), lcatch = IR_NO_LABEL, lcend, lfin = IR_NO_LABEL, lc = IR_NO_LABEL;
        bool hc = false, hf = false;
        int savebase = c->base, X = 0, F = 0;
        DFin fe;
        memset(&fe, 0, sizeof(fe));
        if (c->tdepth > 12 || c->base > 140 || c->nfins >= 8) { ok = directBail(c, "try too deep"); break; }
        if (!directTryScan(c, &hc, &hf)) { ok = directBail(c, "try shape"); break; }
        if (!directNext(c)) { ok = false; break; }
        if (hf) {
            X = c->base; F = c->base + 1; c->base += 2;
            lfin = directLabel(c); lc = directLabel(c);
            directJump(c, IROp::settry, directTemporary(c, X), lfin);
            {
                DFin *f = &c->fins[c->nfins++];
                memset(f, 0, sizeof(*f));
                f->X = X; f->F = F; f->lc = lc;
                f->tdepth0 = c->tdepth; f->scope = c->currentScope;
            }
            c->tdepth++; c->fin++;
        }
        lcend = hf ? directLabel(c) : lend;
        uint32_t E = directTemporary(c, c->base);
        if (hc) {
            lcatch = directLabel(c);
            directJump(c, IROp::settry, E, lcatch);
            c->tdepth++;
        }
        directEvalretUndef(c);
        if (!directExpect(c, '{') || !directBlockRest(c)) { ok = false; break; }
        if (hc) {
            int prev, prev2;
            JSAtom name = JS_ATOM_NULL;
            directOperation(c, IROp::endtry, IR_NO_REG);
            c->tdepth--;
            directJump(c, IROp::jmp, IR_NO_REG, lcend);
            if (!directNext(c)) { ok = false; break; }  /* catch */
            prev = directPushScope(c);
            directBind(c, lcatch);
            if (s->token.value != '{') {
                if (!directExpect(c, '(')) { ok = false; break; }
                if (s->token.value == '[' || s->token.value == '{') {
                    /* the pattern takes its value from the exception in E */
                    if (!directPat(c, (int)c->base, 1) || !directExpect(c, ')')) { ok = false; break; }
                    goto catchBody;
                }
                if (s->token.value != TOK_IDENT || s->token.u.identifier.isReserved) {
                    ok = directBail(c, "catch destructuring"); break;
                }
                name = s->token.u.identifier.atom;
                directAtom(c, name);
                if (!directNext(c)) { ok = false; break; }
                if (s->token.value == ':') {
                    if (!c->types || jsSkipColonType(s)) { ok = directBail(c, "catch annotation"); break; }
                }
                if (!directExpect(c, ')')) { ok = false; break; }
                directVput(c, E, name, 1);
            }
        catchBody:
            prev2 = directPushScope(c);
            directEvalretUndef(c);
            if (!directExpect(c, '{') || !directBlockRest(c)) { ok = false; break; }
            directPopScope(c, prev2);
            directPopScope(c, prev);
        }
        if (hf) {
            directBind(c, lcend);
            directOperation(c, IROp::endtry, IR_NO_REG);
            c->tdepth--; c->fin--;
            fe = c->fins[--c->nfins];
            directSetCode(c, F, 0);
            directJump(c, IROp::jmp, IR_NO_REG, lc);
            directBind(c, lfin);
            directSetCode(c, F, 1);
            directBind(c, lc);
            if (!directNext(c)) { ok = false; break; }  /* finally */
            int savedReturnValue = -1;
            if (c->functionDefinition->evalReturnValueIndex >= 0) {
                /* the nth finally uses the (n+1)th hidden variable */
                int n = c->nfinally++ + 1;
                for (int vi = 0; vi < c->functionDefinition->variableCount; vi++)
                    if (c->functionDefinition->variables[vi].var_name == JS_ATOM__ret_ && n-- == 0) { savedReturnValue = vi; break; }
                if (savedReturnValue < 0) { ok = directBail(c, "completion variable"); break; }
                directOperation(c, IROp::mov_any, D_ARG(c->D->parameterCount + savedReturnValue), D_ARG(c->D->parameterCount + c->functionDefinition->evalReturnValueIndex));
                directEvalretUndef(c);
            }
            if (!directExpect(c, '{') || !directBlockRest(c)) { ok = false; break; }
            if (savedReturnValue >= 0)
                directOperation(c, IROp::mov_any, D_ARG(c->D->parameterCount + c->functionDefinition->evalReturnValueIndex), D_ARG(c->D->parameterCount + savedReturnValue));
            if (!directFinEpilogue(c, &fe, X, F, lend)) { ok = false; break; }
        }
        directBind(c, lend);
        c->base = savebase;
        break;
    }
    case TOK_SWITCH: {
        uint32_t lbrk = directLabel(c), lcase = IR_NO_LABEL, ldef = IR_NO_LABEL, lbody = IR_NO_LABEL;
        int prev;
        bool seenDefault = false;
        if (c->nloops >= 16 || c->base > 150) { ok = directBail(c, "switch too deep"); break; }
        if (!directNext(c)) { ok = false; break; }
        directEvalretUndef(c);
        if (!directParenExpression(c, c->base)) { ok = false; break; }
        prev = directPushScope(c);
        if (!directExpect(c, '{')) { ok = false; break; }
        c->base++;
        directPushLoop(c, lbrk, IR_NO_LABEL);
        c->loops[c->nloops - 1].block = false;
        while (ok && s->token.value != '}') {
            if (s->token.value == TOK_CASE) {
                lbody = IR_NO_LABEL;
                if (lcase != IR_NO_LABEL) {
                    lbody = directLabel(c);
                    directJump(c, IROp::jmp, IR_NO_REG, lbody); /* the previous body falls into this one */
                    directBind(c, lcase);
                    lcase = IR_NO_LABEL;
                }
                for (;;) {
                    if (!directNext(c)) { ok = false; break; }
                    if (!directExpression(c, c->base)) { ok = false; break; }
                    if (!directExpect(c, ':')) { ok = false; break; }
                    directOperation(c, IROp::seq_any, D_BT, directTemporary(c, c->base - 1), directTemporary(c, c->base));
                    if (s->token.value == TOK_CASE) {
                        if (lbody == IR_NO_LABEL)
                            lbody = directLabel(c);
                        directJump(c, IROp::jtrue_boolean, D_BT, lbody);
                    } else {
                        lcase = directLabel(c);
                        directJump(c, IROp::jfalse_boolean, D_BT, lcase);
                        if (lbody != IR_NO_LABEL)
                            directBind(c, lbody);
                        break;
                    }
                }
            } else if (s->token.value == TOK_DEFAULT) {
                if (seenDefault) { ok = directBail(c, "duplicate default"); break; }
                if (!directNext(c) || !directExpect(c, ':')) { ok = false; break; }
                seenDefault = true;
                if (lcase == IR_NO_LABEL) {
                    lcase = directLabel(c);
                    directJump(c, IROp::jmp, IR_NO_REG, lcase);
                }
                ldef = directLabel(c);
                directBind(c, ldef);
            } else {
                if (lcase == IR_NO_LABEL && !seenDefault) { ok = directBail(c, "statement before case"); break; }
                if (!directStatement(c)) { ok = false; break; }
            }
            if (c->why || c->hard) ok = false;
        }
        c->nloops--;
        c->base--;
        if (!ok) break;
        if (seenDefault) {
            directJump(c, IROp::jmp, IR_NO_REG, lbrk);
            if (lcase != IR_NO_LABEL) {
                directBind(c, lcase);
                directJump(c, IROp::jmp, IR_NO_REG, ldef);
            }
        } else if (lcase != IR_NO_LABEL) {
            directBind(c, lcase);
        }
        directBind(c, lbrk);
        directPopScope(c, prev);
        ok = directNext(c); /* '}' */
        break;
    }
    case TOK_WITH: {
        int prev;
        if (c->functionDefinition->jsMode & JS_MODE_STRICT) { ok = directBail(c, "unsupported statement"); break; }
        if (!directNext(c)) { ok = false; break; }
        if (!directParenExpression(c, c->base)) { ok = false; break; }
        prev = directPushScope(c);
        directOperation(c, IROp::toobj_any, directTemporary(c, c->base), directTemporary(c, c->base));
        directVput(c, directTemporary(c, c->base), JS_ATOM__with_, 1);
        directEvalretUndef(c);
        if (!directSubtract(c)) { ok = false; break; }
        directPopScope(c, prev);
        break;
    }
    case TOK_INTERFACE:
        if (!(c->functionDefinition->jsMode & JS_MODE_TYPES) || peekToken(s, TRUE) != TOK_IDENT) {
            ok = directBail(c, "unsupported statement");
            break;
        }
        if (jsParseInterfaceDeclaration(s)) { c->hard = true; ok = directBail(c, "lexer error"); }
        break;
    case TOK_IDENT:
        if (tokenIsPseudoKeyword(s, JS_ATOM_async) && peekToken(s, TRUE) == TOK_FUNCTION) {
            ok = directFunctionDeclaration(c);
            break;
        }
        if (tokenIsPseudoKeyword(s, JS_ATOM_let)) {
            /* sloppy mode: 'let' may be a declaration or an identifier */
            int r = isLet(s, nolet ? 0 : DECL_MASK_OTHER);
            if (r < 0) { c->hard = true; ok = directBail(c, "lexer error"); break; }
            if (r) {
                ok = directNext(c) && directVariable(c, TOK_LET) && directSemi(c);
                break;
            }
        }
        if ((c->functionDefinition->jsMode & JS_MODE_TYPES) && !s->token.u.identifier.isReserved) {
            /* declarations that only exist for the type system are erased */
            JSAtom a = s->token.u.identifier.atom;
            int pk = peekToken(s, TRUE);
            if (a == JS_ATOM_declare && (pk == TOK_IDENT || pk == TOK_FUNCTION || pk == TOK_CONST ||
                pk == TOK_VAR || pk == TOK_CLASS || pk == TOK_ENUM || pk == TOK_INTERFACE)) {
                if (jsParseDeclare(s)) { c->hard = true; ok = directBail(c, "lexer error"); }
                break;
            }
            if (a == JS_ATOM_abstract && pk == TOK_IDENT) {
                JSParsePos position;
                jsParseGetPosition(s, &position);
                if (!directNext(c)) { ok = false; break; }
                if (s->token.value == TOK_CLASS) {
                    ok = directStatement(c);
                    break;
                }
                if (jsParseSeekToken(s, &position)) { c->hard = true; ok = directBail(c, "lexer error"); break; }
            }
            if (pk == TOK_IDENT && (a == JS_ATOM_type || a == JS_ATOM_interface)) {
                if ((a == JS_ATOM_type ? jsParseTypeAliasDeclaration(s) : jsParseInterfaceDeclaration(s))) {
                    c->hard = true; ok = directBail(c, "lexer error");
                }
                break;
            }
        }
        if (!s->token.u.identifier.isReserved && peekToken(s, FALSE) == ':') {
            JSAtom name = directAtom(c, s->token.u.identifier.atom);
            uint32_t lbrk;
            if (c->nloops >= 16 || c->pendingLabel != JS_ATOM_NULL) { ok = directBail(c, "labels too deep"); break; }
            if (!directNext(c) || !directNext(c)) { ok = false; break; }
            if (s->token.value == TOK_FOR || s->token.value == TOK_WHILE || s->token.value == TOK_DO) {
                c->pendingLabel = name;
                ok = directStatement(c);
                c->pendingLabel = JS_ATOM_NULL;
            } else {
                DLoop *l;
                lbrk = directLabel(c);
                l = &c->loops[c->nloops++];
                l->brk = lbrk; l->cont = IR_NO_LABEL; l->name = name; l->block = true; l->tdepth = l->ctdepth = c->tdepth; l->fin = c->fin; l->scope = c->currentScope;
                ok = directSubtract(c);
                c->nloops--;
                if (ok)
                    directBind(c, lbrk);
            }
            break;
        }
        ok = directExpressionStatement(c);
        break;
    case TOK_AWAIT: case TOK_YIELD:
    case TOK_NUMBER: case TOK_STRING: case TOK_TEMPLATE: case '(': case '[': case TOK_NEW: case '-': case '+': case '!':
    case '~': case TOK_INC: case TOK_DEC: case TOK_TYPEOF: case TOK_VOID: case TOK_NULL: case TOK_DELETE: case '/':
    case TOK_TRUE: case TOK_FALSE: case TOK_THIS: case TOK_SUPER: case TOK_DIV_ASSIGN: case TOK_PRIVATE_NAME:
        ok = directExpressionStatement(c);
        break;
    case TOK_IMPORT:
        /* import(...) and import.meta; an import declaration is handled with the module code */
        if (peekToken(s, FALSE) == '(' || peekToken(s, FALSE) == '.')
            ok = directExpressionStatement(c);
        else
            ok = directBail(c, "unsupported statement");
        break;
    default:
        ok = directBail(c, "unsupported statement");
        break;
    }
    c->depth--;
    return ok && !c->hard && !c->why;
}

/* ---- phase 1 driver ---- */

/* the parameter list of a function with default values, patterns or a rest parameter: the code
   that the stack parser emitted before the body. The arguments are the first registers. */
static bool directParamsIn(DCtx *c, const JSParsePos *pstart, int argumentScope)
{
    JSParseState *s = c->s;
    JSFunctionDef *functionDefinition = c->functionDefinition;
    bool pe = functionDefinition->hasParameterExpressions;
    int argi = 0, mode = pe ? 1 : 0;
    uint32_t t = directTemporary(c, 0);

    if (jsParseSeekToken(s, pstart)) { c->hard = true; return directBail(c, "lexer error"); }
    if (pe) {
        c->currentScope = argumentScope;
        directScopeEnter(c, argumentScope);
    }
    while (s->token.value != ')') {
        bool rest = false;
        if (s->token.value == TOK_EOF) return directBail(c, "unexpected end");
        if (c->types) {
            const uint8_t *p0 = s->token.pointer;
            int mflags = 0;
            if (s->token.value == TOK_THIS) {
                /* the erased 'this' parameter */
                JSStaticType tt;
                D_TRY(directNext(c));
                if (s->token.value == ':' && jsParseType(s, &tt)) { c->hard = true; return directBail(c, "lexer error"); }
                if (s->token.value == ')')
                    break;
                if (s->token.value != ',') return directBail(c, "this parameter");
                D_TRY(directNext(c));
                continue;
            }
            if (jsSkipMemberModifiers(s, &mflags)) { c->hard = true; return directBail(c, "lexer error"); }
            if (s->token.pointer != p0 && !functionDefinition->hasParamProperties) return directBail(c, "parameter property");
        }
        if (s->token.value == TOK_ELLIPSIS) {
            rest = true;
            D_TRY(directNext(c));
        }
        if (s->token.value == '[' || s->token.value == '{') {
            int i0, n;
            DInst *block;
            if (rest) {
                directImm(c, IROp::rest_any, t, IR_NO_REG, argi);
            } else {
                directOperation(c, IROp::mov_any, t, D_ARG(argi));
                argi++;
            }
            i0 = c->D->ninsts;
            D_TRY(directPat(c, 0, mode));
            block = directCut(c, i0, &n);
            if (c->hard || c->why) { c->context->Free(block); return false; }
            if (s->token.value == ':' && c->types) {
                JSStaticType ty;
                if (jsParseType(s, &ty)) { c->context->Free(block); c->hard = true; return directBail(c, "lexer error"); }
            }
            if (!rest && s->token.value == '=') {
                uint32_t lskip = directLabel(c);
                directOperation(c, IROp::isundef_any, D_BT, t);
                directJump(c, IROp::jfalse_boolean, D_BT, lskip);
                if (!directNext(c) || !directAssign(c, 0)) { c->context->Free(block); return false; }
                directBind(c, lskip);
            }
            D_TRY(directPaste(c, block, n));
        } else if (s->token.value == TOK_IDENT && !s->token.u.identifier.isReserved) {
            JSAtom name = s->token.u.identifier.atom;
            int index = argi++;
            bool optional = false;
            directAtom(c, name);
            D_TRY(directNext(c));
            if (s->token.value == '?' && !rest && c->types) {
                optional = true;
                D_TRY(directNext(c));
            }
            (void)optional;
            if (s->token.value == ':' && c->types) {
                JSStaticType ty;
                if (jsParseType(s, &ty)) { c->hard = true; return directBail(c, "lexer error"); }
            }
            if (rest) {
                directImm(c, IROp::rest_any, t, IR_NO_REG, index);
                directOperation(c, IROp::mov_any, D_ARG(index), t);
                if (pe)
                    directVput(c, t, name, 1);
            } else if (s->token.value == '=') {
                uint32_t lhas = directLabel(c);
                directOperation(c, IROp::mov_any, t, D_ARG(index));
                directOperation(c, IROp::isundef_any, D_BT, t);
                directJump(c, IROp::jfalse_boolean, D_BT, lhas);
                D_TRY(directNext(c));
                D_TRY(directAssign(c, 0));
                directNameAnon(c, 0, name);
                directOperation(c, IROp::mov_any, D_ARG(index), t);
                directBind(c, lhas);
                directVput(c, t, name, 1);
            } else if (pe) {
                directOperation(c, IROp::mov_any, t, D_ARG(index));
                directVput(c, t, name, 1);
            }
        } else {
            return directBail(c, "parameter form");
        }
        if (rest && s->token.value != ')') return directBail(c, "rest parameter");
        if (s->token.value == ')') break;
        if (s->token.value != ',') return directBail(c, "parameter list");
        D_TRY(directNext(c));
    }
    if (pe) {
        /* the variables of the argument scope that are not arguments are copied to the variable scope */
        for (int vi = functionDefinition->scopes[argumentScope].first; vi >= 0;) {
            JSVarDef *variableDefinition = &functionDefinition->variables[vi];
            if (variableDefinition->scopeLevel != argumentScope)
                break;
            if (findArgument(c->context, functionDefinition, variableDefinition->var_name) < 0) {
                directAtom(c, variableDefinition->var_name);
                directVget(c, t, variableDefinition->var_name, 0);
                c->currentScope = 0;
                directVput(c, t, variableDefinition->var_name, 0);
                c->currentScope = argumentScope;
            }
            vi = variableDefinition->scopeNext;
        }
        directLeave(c, argumentScope);
        c->currentScope = functionDefinition->bodyScope;
    }
    return true;
}

/* the scopes made while the parameters were parsed come right after the parameter scope */
static bool directParams(DCtx *c, const JSParsePos *pstart, int argumentScope)
{
    int saved = c->nextScope;
    bool ok;
    if (c->functionDefinition->hasParameterExpressions)
        c->nextScope = argumentScope + 1;
    ok = directParamsIn(c, pstart, argumentScope);
    c->nextScope = saved;
    return ok;
}

/* which functions go through the direct pass (QJS_DIRECT: 1 = "use types"
   functions, 2 = every strict function) */
static bool jsCodegenEligible(JSContext *context, JSFunctionDef *functionDefinition)
{
    const char *why = NULL;
    if (functionDefinition->isEval && ((functionDefinition->functionKind != JS_FUNC_NORMAL && functionDefinition->functionKind != JS_FUNC_ASYNC) || (functionDefinition->evalReturnValueIndex < 0 && !functionDefinition->module)))
        why = "ineligible: eval code";
    else if (functionDefinition->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT &&
        functionDefinition->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_VAR &&
        functionDefinition->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_EXPR &&
        functionDefinition->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW &&
        functionDefinition->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR &&
        functionDefinition->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR &&
        functionDefinition->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_METHOD &&
        functionDefinition->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_GETTER &&
        functionDefinition->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_SETTER &&
        functionDefinition->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT)
    {
        static const char *kn[] = { "stmt", "var", "expr", "arrow", "getter", "setter", "method", "static init", "constructor", "derived constructor" };
        static char kb[10][48];
        int k = (int)functionDefinition->func_type;
        if (!kb[k][0]) snprintf(kb[k], sizeof(kb[k]), "ineligible kind: %s", kn[k]);
        why = kb[k];
    }
    else if ((uint8_t)functionDefinition->returnValueType > (uint8_t)JSStaticType::JS_TYPE_OBJECT)
        why = "ineligible: return type";
    if (why) {
        jsVmNoteCodegen(NULL, why);
        return false;
    }
    return true;
}

/* Runs at the end of the function body, before the closing '}' is consumed.
   `start` is the position of the first token of the body. Returns -1 only on
   a hard error (the exception is set). */
static int jsCodegenFunction(JSParseState *s, JSFunctionDef *functionDefinition,
                              const JSParsePos *start, int scopeCount0,
                              const JSParsePos *pstart, int argumentScope, bool expressionBody)
{
    JSContext *context = s->context;
    DCtx c;
    JSParsePos endpos;
    const uint8_t *lastPointer = s->lastPointer;
    JSCodegen *D;
    int returnValue = 0;
    bool top = functionDefinition->isEval && (functionDefinition->evalReturnValueIndex >= 0 || functionDefinition->module);

    if (!jsCodegenEligible(context, functionDefinition))
        return 0;
    D = (JSCodegen *)context->Mallocz(sizeof(*D));
    if (!D)
        return -1;
    memset(&c, 0, sizeof(c)); c.usingScope = -1;
    c.s = s; c.context = context; c.functionDefinition = functionDefinition; c.D = D;
    c.types = (functionDefinition->jsMode & JS_MODE_TYPES) != 0;
    c.currentScope = functionDefinition->bodyScope;
    c.nextScope = scopeCount0;
    c.boundAt = -1;
    c.child_it = functionDefinition->childList.next;
    c.anonAt = -1;
    D->parameterCount = functionDefinition->arg_count;
    D->nlocals = functionDefinition->variableCount;
    if (top)
        D->maxtemp = 2; /* the hoisting of the global declarations */

    jsParseGetPosition(s, &endpos);
    if (jsParseSeekToken(s, start)) {
        jsCodegenFree(context, D, false);
        return -1;
    }
    if (functionDefinition->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR ||
        functionDefinition->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR) {
        directOperation(&c, IROp::chkctor, IR_NO_REG);
        if (functionDefinition->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR) {
            directOperation(&c, IROp::ldthis, directTemporary(&c, 0));
            D->usesThis = true;
            directFieldInitialize(&c, directTemporary(&c, 0), 1);
        }
    }
    if (!top && (!functionDefinition->hasSimpleParameterList || functionDefinition->hasParameterExpressions)) {
        if (!pstart) {
            directBail(&c, "parameter list");
        } else if (!directParams(&c, pstart, argumentScope) && !c.why && !c.hard) {
            directBail(&c, "parameter list");
        }
        if (!c.why && !c.hard && jsParseSeekToken(s, start))
            c.hard = true;
        c.base = 0;
    }
    if (!c.why && !c.hard && (functionDefinition->functionKind == JS_FUNC_GENERATOR || functionDefinition->functionKind == JS_FUNC_ASYNC_GENERATOR))
        directOperation(&c, IROp::ginit, IR_NO_REG);
    if (!c.why && !c.hard)
        directScopeEnter(&c, functionDefinition->bodyScope);
    if (!c.why && !c.hard && functionDefinition->is_namespace && !functionDefinition->nanosecondsDotted && functionDefinition->nanosecondsName != JS_ATOM_NULL && functionDefinition->arg_count >= 1) {
        for (int ni = 0; ni < functionDefinition->nanosecondsPre; ni++) {
            if (s->nanosecondsOwner[ni] != functionDefinition->nanosecondsName) continue;
            JSAtom a = s->nanosecondsMember[ni];
            bool dup = false;
            for (int nj = 0; nj < ni; nj++)
                if (s->nanosecondsOwner[nj] == functionDefinition->nanosecondsName && s->nanosecondsMember[nj] == a) dup = true;
            if (dup) continue;
            JSAtom nsarg = functionDefinition->arguments[0].var_name;
            int t = c.base;
            directAtom(&c, nsarg);
            directVget(&c, directTemporary(&c, t), nsarg, 0);
            c.D->instructions[c.D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
            directK(&c, IROp::getf_any, directTemporary(&c, t), directTemporary(&c, t), directConst(&c, ConstKind::atom, directAtom(&c, a)));
            directVput(&c, directTemporary(&c, t), a, 0);
        }
    }
    if (!c.why && !c.hard && functionDefinition->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR)
        directParamProperties(&c, 0);
    c.usingScope = functionDefinition->bodyScope;
    if (expressionBody && !c.why && !c.hard) {
        /* arrow function with an expression body */
        if (directAssign(&c, c.base)) {
            if (functionDefinition->functionKind != JS_FUNC_NORMAL) {
                directSuspendReturn(&c, directTemporary(&c, c.base));
            } else {
                if (functionDefinition->returnValueType != JSStaticType::JS_TYPE_NONE) {
                    if (c.types && functionDefinition->returnValueType == JSStaticType::JS_TYPE_I32 &&
                        directTy(&c, c.base) == JSStaticType::JS_TYPE_F64)
                        directTypeErrorAssign(&c, JS_ATOM_NULL, true);
                    else
                        directCheck(&c, directTemporary(&c, c.base), functionDefinition->returnValueType);
                }
                directFinalReturn(&c, directTemporary(&c, c.base));
            }
        }
    }
    if (functionDefinition->nanosecondsDotted && !c.why && !c.hard)
        directNamespace(&c, true, false);
    while (!functionDefinition->nanosecondsDotted && !expressionBody && !c.why && !c.hard && s->token.value != (top ? TOK_EOF : '}')) {
        if (s->token.value == TOK_EOF) {
            directBail(&c, "unexpected end");
            break;
        }
        directStatement(&c);
    }
    if (!c.why && !c.hard && c.nusings > 0)
        directUsingClose(&c);
    if (!c.why && !c.hard && c.child_it != &functionDefinition->childList)
        directBail(&c, "unconsumed function");
    if (!c.why && !c.hard) {
        if (top && functionDefinition->evalReturnValueIndex >= 0 && functionDefinition->functionKind == JS_FUNC_ASYNC) {
            /* async eval code (top-level await): the value is wrapped so that a promise is not adopted */
            uint32_t wt = directTemporary(&c, c.base);
            directOperation(&c, IROp::new_object, wt);
            directK(&c, IROp::deff_any, wt, D_ARG(D->parameterCount + functionDefinition->evalReturnValueIndex), directConst(&c, ConstKind::atom, directAtom(&c, JS_ATOM_value)));
            directFinalReturn(&c, wt);
        } else if (top && functionDefinition->evalReturnValueIndex >= 0)
            directFinalReturn(&c, D_ARG(D->parameterCount + functionDefinition->evalReturnValueIndex));
        else
            directReturnValueVoid(&c);
    }
    if (jsParseSeekToken(s, &endpos))
        c.hard = true;
    s->lastPointer = lastPointer;
    if (c.hard) {
        jsCodegenFree(context, D, false);
        return -1;
    }
    if (c.why) {
        jsVmNoteCodegen(NULL, c.why);
        jsCodegenFree(context, D, false);
        return 0;
    }
    functionDefinition->codegen = D;
    return returnValue;
}

/* a function without source: the implicit constructor of a class (kind 0 base, 1 derived)
   or the getter (2) or setter (3) of an auto-accessor reading the private storage 'priv' */
static int jsCodegenSynth(JSParseState *s, JSFunctionDef *functionDefinition, int kind, JSAtom priv)
{
    JSContext *context = s->context;
    DCtx c;
    JSCodegen *D;
    bool derived = kind == 1;

    if (!jsCodegenEligible(context, functionDefinition))
        return 0;
    D = (JSCodegen *)context->Mallocz(sizeof(*D));
    if (!D)
        return -1;
    memset(&c, 0, sizeof(c)); c.usingScope = -1;
    c.s = s; c.context = context; c.functionDefinition = functionDefinition; c.D = D;
    c.types = (functionDefinition->jsMode & JS_MODE_TYPES) != 0;
    c.currentScope = functionDefinition->bodyScope;
    c.nextScope = functionDefinition->scopeCount;
    c.boundAt = -1;
    c.child_it = functionDefinition->childList.next;
    c.anonAt = -1;
    D->parameterCount = functionDefinition->arg_count;
    D->nlocals = functionDefinition->variableCount;
    directScopeEnter(&c, functionDefinition->bodyScope);
    if (kind >= 2) {
        uint32_t t = directTemporary(&c, 0);
        uint32_t k = directConst(&c, ConstKind::atom, directAtom(&c, priv));
        directOperation(&c, IROp::ldthis, t);
        D->usesThis = true;
        if (kind == 2) {
            directPriv(&c, IROp::getpriv_any, t, t, k);
            if (!c.why && !c.hard)
                directFinalReturn(&c, t);
        } else {
            directPriv(&c, IROp::putpriv_any, t, D_ARG(0), k);
        }
        if (kind == 2)
            goto done;
    } else if (derived) {
        uint32_t t = directTemporary(&c, 0);
        directOperation(&c, IROp::initctor_any, t);
        directVput(&c, t, JS_ATOM_this, 1);
        directFieldInitialize(&c, t, 1);
    } else {
        directOperation(&c, IROp::chkctor, IR_NO_REG);
        directOperation(&c, IROp::ldthis, directTemporary(&c, 0));
        D->usesThis = true;
        directFieldInitialize(&c, directTemporary(&c, 0), 1);
    }
    if (!c.why && !c.hard)
        directReturnValueVoid(&c);
done:
    if (c.hard) {
        jsCodegenFree(context, D, false);
        return -1;
    }
    if (c.why) {
        jsVmNoteCodegen(NULL, c.why);
        jsCodegenFree(context, D, false);
        return 0;
    }
    functionDefinition->codegen = D;
    return 0;
}

/* the function that defines the fields of a class: no source of its own, each initializer is read
   from where it appears in the class body (the marks that the parser recorded) */
static int jsCodegenFields(JSParseState *s, JSFunctionDef *functionDefinition, bool brand)
{
    JSContext *context = s->context;
    JSFunctionDef *pf = functionDefinition->parent;
    DCtx c;
    JSCodegen *D;
    JSParsePos endpos;
    const uint8_t *lastPointer = s->lastPointer;

    if (!jsCodegenEligible(context, functionDefinition))
        return 0;
    for (int i = 0; i < pf->fieldMarkCount; i++) {
    }
    D = (JSCodegen *)context->Mallocz(sizeof(*D));
    if (!D)
        return -1;
    memset(&c, 0, sizeof(c)); c.usingScope = -1;
    c.s = s; c.context = context; c.functionDefinition = functionDefinition; c.D = D;
    c.types = (functionDefinition->jsMode & JS_MODE_TYPES) != 0;
    c.currentScope = functionDefinition->scopeLevel;
    c.nextScope = functionDefinition->scopeCount0;
    c.boundAt = -1;
    c.child_it = functionDefinition->childList.next;
    c.anonAt = -1;
    D->parameterCount = functionDefinition->arg_count;
    D->nlocals = functionDefinition->variableCount;
    jsParseGetPosition(s, &endpos);
    s->currentFunction = functionDefinition; /* constants go to the pool of the function */
    D->usesHome = true; /* the stack code of the class keeps a home object variable even without a brand */
    if (brand) {
        directOperation(&c, IROp::ldthis, directTemporary(&c, 0));
        D->usesThis = true;
        directVget(&c, directTemporary(&c, 1), JS_ATOM_home_object, 0);
        c.D->instructions[c.D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
        D->usesHome = true;
        directOperation(&c, IROp::addbrand_any, directTemporary(&c, 0), directTemporary(&c, 1));
    }
    for (int i = 0; i < pf->fieldMarkCount && !c.why && !c.hard; i++) {
        JSFunctionDef::JSFieldMark *m = &pf->fieldMarks[i];
        uint32_t t0 = directTemporary(&c, 0), t1 = directTemporary(&c, 1), t2 = directTemporary(&c, 2);
        if (m->finit != functionDefinition)
            continue;
        directOperation(&c, IROp::ldthis, t0);
        D->usesThis = true;
        if (m->isDecInitialize) {
            uint32_t t3 = directTemporary(&c, 3), t4 = directTemporary(&c, 4), t5 = directTemporary(&c, 5);
            directDecHelper(&c, t3, jsDecRunInits, 2);
            directVget(&c, t4, m->decContext, 0);
            c.D->instructions[c.D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
            directOperation(&c, IROp::mov_any, t5, t0);
            directCall(&c, IROp::call, t3, t3, IR_NO_REG, t4, 2);
            for (int k = 0; k < 6; k++)
                directSetty(&c, k, JSStaticType::JS_TYPE_NONE);
            continue;
        }
        if (m->isBlock) {
            /* a static block: call its function with the class as this */
            JSFunctionDef *ch = directTakeChild(&c);
            int prev;
            if (!ch || ch->parentConstantPoolIndex < 0 || ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT) {
                directBail(&c, "static block function");
                break;
            }
            prev = directPushScope(&c);
            directK(&c, IROp::closure, t1, IR_NO_REG, directConst(&c, ConstKind::func, (uint64_t)ch->parentConstantPoolIndex));
            directSkipChild(&c, ch);
            directOperation(&c, IROp::sethome_any, t1, t0); /* super.x in the block */
            directCall(&c, IROp::callm, t1, t1, t0, t2, 0);
            directPopScope(&c, prev);
            continue;
        }
        if (m->name == JS_ATOM_NULL)
            directVget(&c, t1, m->var_name, 0);
        else if (m->is_private)
            directVget(&c, t1, m->name, 0);
        c.anonAt = -1;
        if (m->initializePointer) {
            JSParsePos position;
            position.pointer = m->initializePointer; position.gotLf = m->initializeGotLf;
            if (jsParseSeekToken(s, &position)) { c.hard = true; break; }
            if (!directAssign(&c, 2))
                break;
        } else {
            directOperation(&c, IROp::ld_undef, t2);
        }
        for (int fi = 0; fi < m->fdecCount; fi++) {
            uint32_t t3 = directTemporary(&c, 3), t4 = directTemporary(&c, 4);
            uint32_t lskip = directLabel(&c);
            directVget(&c, t3, m->fdec[fi], 0);
            c.D->instructions[c.D->ninsts - 1].argumentCount = (uint32_t)JSStaticType::JS_TYPE_NONE;
            directOperation(&c, IROp::isundefnull_any, D_BT, t3);
            directJump(&c, IROp::jtrue_boolean, D_BT, lskip);
            directOperation(&c, IROp::mov_any, t4, t2);
            directCall(&c, IROp::callm, t2, t3, t0, t4, 1);
            directBind(&c, lskip);
        }
        if (m->name != JS_ATOM_NULL && !m->is_private) {
            directNameAnon(&c, 2, m->name);
            directK(&c, IROp::deff_any, t0, t2, directConst(&c, ConstKind::atom, directAtom(&c, m->name)));
        } else {
            if (c.anonAt == c.D->ninsts && c.anonDirect == 2)
                directOperation(&c, IROp::setnamec_any, t2, t1);
            directOperation(&c, m->is_private ? IROp::defpriv_any : IROp::defidx_any, t0, t1, t2);
        }
        c.anonAt = -1;
    }
    if (!c.why && !c.hard && c.child_it != &functionDefinition->childList)
        directBail(&c, "unconsumed function");
    if (!c.why && !c.hard)
        directReturnValueVoid(&c);
    s->currentFunction = pf;
    if (jsParseSeekToken(s, &endpos))
        c.hard = true;
    s->lastPointer = lastPointer;
    if (c.hard) {
        jsCodegenFree(context, D, false);
        return -1;
    }
    if (c.why) {
        jsVmNoteCodegen(NULL, c.why);
        jsCodegenFree(context, D, false);
        return 0;
    }
    functionDefinition->codegen = D;
    return 0;
}

/* ---- phase 2 ---- */

static uint32_t directMap(uint32_t v, uint32_t ntemp0, uint32_t bt, uint32_t ti0, uint32_t tf0)
{
    if (v == IR_NO_REG)
        return v;
    if (v == D_BT)
        return bt;
    if (v >= D_ARG(0) && v < D_ARG(0) + 0x1000)
        return v - D_ARG(0);
    if (v >= D_TI(0) && v < D_TI(0) + 8)
        return ti0 + (v - D_TI(0));
    if (v >= D_TF(0) && v < D_TF(0) + 8)
        return tf0 + (v - D_TF(0));
    return ntemp0 + v;
}

/* decode what the resolver produced for one name. Returns 0 if it is a
   form the direct code cannot express. */

static int directDecode(const ResIns *t, int n, int *index, int *op, int *chk)
{
    *chk = 0;
    /* a store into a typed variable starts with a check of the value */
    if (n == 2 && t[0].op == OP_check_i32) {
        *chk = (int)JSStaticType::JS_TYPE_I32; t++; n--;
    } else if (n == 2 && t[0].op == OP_check_f64) {
        *chk = (int)JSStaticType::JS_TYPE_F64; t++; n--;
    } else if (n == 2 && t[0].op == OP_check_type) {
        *chk = t[0].flag; t++; n--;
    }
    if (n != 1)
        return DR_NONE;
    *op = t[0].op;
    *index = t[0].index;
    switch (t[0].op) {
    case OP_get_loc: case OP_put_loc: return DR_LOC;
    case OP_get_loc_check: case OP_put_loc_check: case OP_put_loc_check_init: return DR_LOC_CHECK;
    case OP_get_arg: case OP_put_arg: return DR_ARG;
    case OP_get_var_ref: case OP_put_var_ref: return DR_CV;
    case OP_get_var_ref_check: case OP_put_var_ref_check: case OP_put_var_ref_check_init: return DR_CV_CHECK;
    case OP_get_var: case OP_get_var_undef: case OP_put_var: case OP_put_var_init: return DR_GLOBAL;
    default: return DR_NONE;
    }
}

static void directEmitCheck(IRFunc *f, uint32_t r, JSStaticType t, uint32_t ti0, uint32_t tf0)
{
    switch (t) {
    case JSStaticType::JS_TYPE_I32:
        f->emit(IROp::unbox_i32, ti0, r);
        f->emit(IROp::box_i32, r, ti0);
        break;
    case JSStaticType::JS_TYPE_F64:
        f->emit(IROp::unbox_f64, tf0, r);
        f->emit(IROp::box_f64, r, tf0);
        break;
    case JSStaticType::JS_TYPE_F64ARR: f->emit(IROp::chk_f64arr, r); break;
    case JSStaticType::JS_TYPE_I32ARR: f->emit(IROp::chk_i32arr, r); break;
    case JSStaticType::JS_TYPE_BOOL: f->emit(IROp::chk_bool, r); break;
    case JSStaticType::JS_TYPE_STRING: f->emit(IROp::chk_str, r); break;
    default: f->emit(IROp::chk_obj, r); break;
    }
}

/* Builds the IR of the function. Returns -1 on a hard error, else 0; the IR
   is left in fd->codegen->ir or the direct form is dropped. */
static int jsCodegenBuild(JSContext *context, JSFunctionDef *functionDefinition)
{
    JSCodegen *D = functionDefinition->codegen;
    JSRuntime *runtime = context->runtime;
    RegAllocator al = { runtime, jsVmAllocateCallback };
    IRFunc *f = NULL;
    uint32_t *labels = NULL;
    uint32_t nfixed, ntemp0, bt, ti0 = 0, tf0 = 0, privk = 0, privt = 0, thisreg = IR_NO_REG;
    const char *why = NULL;
    int returnValue = 0, failN = -1;

    if (!D)
        return 0;
    /* the variables that a direct eval can see live in closure cells */
    for (int i = 0; i < D->ninsts; i++) {
        DInst *in = &D->instructions[i];
        if (in->kind == DK_PLAIN && (in->op == (uint16_t)IROp::evalcall_any || in->op == (uint16_t)IROp::evalapply_any)) {
            int sc = in->op == (uint16_t)IROp::evalcall_any ? (int)((uint32_t)in->imm >> 16) : in->imm;
            if (markEvalCapturedVariables(context, functionDefinition, sc) < 0)
                return -1;
        }
    }
    if (D->usesThis && functionDefinition->thisVariableIndex < 0) {
        /* the stack path creates the variable of 'this' when it resolves the names:
           make it now so the frame layout does not change afterwards */
        functionDefinition->thisVariableIndex = addVariableThis(context, functionDefinition);
        if (functionDefinition->thisVariableIndex < 0)
            return -1;
    }
    if (functionDefinition->isDerivedClassConstructor) {
        if (functionDefinition->thisVariableIndex < 0) {
            functionDefinition->thisVariableIndex = addVariableThis(context, functionDefinition);
            if (functionDefinition->thisVariableIndex < 0)
                return -1;
        }
        if (D->usesSuperctor) {
            if (functionDefinition->thisActiveFunctionVariableIndex < 0) {
                functionDefinition->thisActiveFunctionVariableIndex = addVariable(context, functionDefinition, JS_ATOM_this_active_func);
                if (functionDefinition->thisActiveFunctionVariableIndex < 0)
                    return -1;
            }
            if (functionDefinition->newTargetVariableIndex < 0) {
                functionDefinition->newTargetVariableIndex = addVariable(context, functionDefinition, JS_ATOM_new_target);
                if (functionDefinition->newTargetVariableIndex < 0)
                    return -1;
            }
        }
    }
    if (D->usesHome && functionDefinition->homeObjectVariableIndex < 0) {
        functionDefinition->homeObjectVariableIndex = addVariable(context, functionDefinition, JS_ATOM_home_object);
        if (functionDefinition->homeObjectVariableIndex < 0)
            return -1;
    }
    if (functionDefinition->hasThisBinding && D->usesNewtarget && functionDefinition->newTargetVariableIndex < 0) {
        functionDefinition->newTargetVariableIndex = addVariable(context, functionDefinition, JS_ATOM_new_target);
        if (functionDefinition->newTargetVariableIndex < 0)
            return -1;
    }
    bool mappedArguments = (D->usesArguments || functionDefinition->argumentsVariableIndex >= 0) && !(functionDefinition->jsMode & JS_MODE_STRICT) && functionDefinition->hasSimpleParameterList;
    if (D->usesArguments && functionDefinition->hasArgumentsBinding && functionDefinition->argumentsVariableIndex < 0 &&
        addArgumentsVariable(context, functionDefinition) < 0)
        return -1;
    if (mappedArguments && functionDefinition->argumentsVariableIndex >= 0) {
        /* the arguments are implicitly captured: the object holds references to them */
        for (int i = 0; i < functionDefinition->arg_count; i++)
            if (captureVariable(functionDefinition, &functionDefinition->arguments[i]))
                return -1;
    }
    if (D->usesFuncname && functionDefinition->isFunctionExpression && functionDefinition->functionVariableIndex < 0 &&
        addFunctionVariable(context, functionDefinition, functionDefinition->func_name) < 0)
        return -1;
    /* the child functions may have added variables (this) at the end */
    if (functionDefinition->variableCount < D->nlocals || functionDefinition->arg_count != D->parameterCount) {
        why = "variables changed";
        goto drop;
    }
    D->nlocals = functionDefinition->variableCount;
    if (functionDefinition->argumentsArgumentIndex >= 0 && functionDefinition->argumentsVariableIndex < 0) {
        why = "implicit variable";
        goto drop;
    }
    f = (IRFunc *)context->Mallocz(sizeof(*f));
    if (!f)
        return -1;
    f->initialize(al);
    D->ir = f;
    nfixed = (uint32_t)(D->parameterCount + D->nlocals);
    for (uint32_t i = 0; i < nfixed; i++)
        f->newRegister(IRType::any);
    ntemp0 = nfixed;
    for (int i = 0; i < D->maxtemp; i++)
        f->newRegister(IRType::any);
    bt = f->newRegister(IRType::boolean);
    if (functionDefinition->jsMode & JS_MODE_TYPES) {
        ti0 = f->newRegister(IRType::i32);
        f->newRegister(IRType::i32);
        f->newRegister(IRType::i32);
        tf0 = f->newRegister(IRType::f64);
    }
    if (D->usesPriv) {
        privk = f->newRegister(IRType::any);
        privt = f->newRegister(IRType::any);
    }
    if (!(functionDefinition->jsMode & JS_MODE_STRICT)) {
        /* a primitive this is converted to an object once, not at each use */
        int nthis = 0;
        for (int i = 0; i < D->ninsts; i++)
            if (D->instructions[i].kind == DK_PLAIN && D->instructions[i].op == (uint16_t)IROp::ldthis)
                nthis++;
        bool shared = functionDefinition->thisVariableIndex >= 0 && !functionDefinition->isDerivedClassConstructor &&
                      (functionDefinition->variables[functionDefinition->thisVariableIndex].isCaptured || functionDefinition->hasEvalCall);
        if (nthis > 1 || (nthis > 0 && shared))
            thisreg = f->newRegister(IRType::any);
    }
    for (int i = 0; i < D->nconsts; i++)
        f->add_const(D->consts[i].kind, D->consts[i].payload);
    labels = (uint32_t *)context->Malloc(((size_t)D->nlabels + 1) * sizeof(uint32_t));
    if (!labels) {
        returnValue = -1;
        goto dropSilent;
    }
    for (int i = 0; i < D->nlabels; i++)
        labels[i] = IR_NO_LABEL;

#define LBL(id) ((id) == IR_NO_LABEL ? IR_NO_LABEL : \
                 (labels[id] != IR_NO_LABEL ? labels[id] : (labels[id] = f->newLabel())))

    /* the entry check of the typed arguments */
    f->currentSourceProgramCounter = 0;
    for (int i = 0; i < functionDefinition->arg_count && f->ok(); i++) {
        JSStaticType at = functionDefinition->arguments[i].var_type;
        if (at != JSStaticType::JS_TYPE_NONE)
            directEmitCheck(f, (uint32_t)i, at, ti0, tf0);
    }

    if (functionDefinition->newTargetVariableIndex >= 0)
        f->emitImm(IROp::special_any, (uint32_t)(D->parameterCount + functionDefinition->newTargetVariableIndex), IR_NO_REG,
                    (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_NEW_TARGET);
    if (functionDefinition->argumentsVariableIndex >= 0)
        f->emitImm(IROp::special_any, (uint32_t)(D->parameterCount + functionDefinition->argumentsVariableIndex), IR_NO_REG,
                    (int32_t)(mappedArguments ? OPSpecialObjectEnum::OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS
                                          : OPSpecialObjectEnum::OP_SPECIAL_OBJECT_ARGUMENTS));
    if (functionDefinition->argumentsVariableIndex >= 0 && functionDefinition->argumentsArgumentIndex >= 0)
        f->emit(IROp::mov_any, (uint32_t)(D->parameterCount + functionDefinition->argumentsArgumentIndex), (uint32_t)(D->parameterCount + functionDefinition->argumentsVariableIndex));
    if (functionDefinition->homeObjectVariableIndex >= 0)
        f->emitImm(IROp::special_any, (uint32_t)(D->parameterCount + functionDefinition->homeObjectVariableIndex), IR_NO_REG,
                    (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_HOME_OBJECT);
    if (functionDefinition->thisActiveFunctionVariableIndex >= 0)
        f->emitImm(IROp::special_any, (uint32_t)(D->parameterCount + functionDefinition->thisActiveFunctionVariableIndex), IR_NO_REG,
                    (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_THIS_FUNC);
    if (functionDefinition->functionVariableIndex >= 0)
        f->emitImm(IROp::special_any, (uint32_t)(D->parameterCount + functionDefinition->functionVariableIndex), IR_NO_REG,
                    (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_THIS_FUNC);
    if (functionDefinition->variableObjectIndex >= 0)
        f->emitImm(IROp::special_any, (uint32_t)(D->parameterCount + functionDefinition->variableObjectIndex), IR_NO_REG,
                    (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_VAR_OBJECT);
    if (functionDefinition->argumentVariableObjectIndex >= 0)
        f->emitImm(IROp::special_any, (uint32_t)(D->parameterCount + functionDefinition->argumentVariableObjectIndex), IR_NO_REG,
                    (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_VAR_OBJECT);
    if (functionDefinition->thisVariableIndex >= 0 && functionDefinition->isDerivedClassConstructor)
        f->emit(IROp::ld_uninit, (uint32_t)(D->parameterCount + functionDefinition->thisVariableIndex));
    else if (functionDefinition->thisVariableIndex >= 0 && (functionDefinition->variables[functionDefinition->thisVariableIndex].isCaptured || functionDefinition->hasEvalCall))
        f->emit(IROp::ldthis, (uint32_t)(D->parameterCount + functionDefinition->thisVariableIndex)); /* the closures read it */
    if (thisreg != IR_NO_REG) {
        if (functionDefinition->thisVariableIndex >= 0 && !functionDefinition->isDerivedClassConstructor &&
            (functionDefinition->variables[functionDefinition->thisVariableIndex].isCaptured || functionDefinition->hasEvalCall))
            f->emit(IROp::mov_any, thisreg, (uint32_t)(D->parameterCount + functionDefinition->thisVariableIndex)); /* the same wrapper */
        else
            f->emit(IROp::ldthis, thisreg);
    }

    for (int n = 0; n < D->ninsts && f->ok(); n++) {
        DInst *in = &D->instructions[n];
        failN = n;
        f->currentSourceProgramCounter = in->position;
        switch (in->kind) {
        case DK_BIND:
            f->bind(LBL(in->label));
            break;
        case DK_USING: {
            uint32_t var = (uint32_t)D->parameterCount + (uint32_t)in->imm;
            if (in->imm < 0 || in->imm + 1 >= D->nlocals) { why = "variable index"; goto drop; }
            f->emit(in->c ? IROp::usingdispa_any : IROp::usingdisp_any, directMap(in->a, ntemp0, bt, ti0, tf0), var);
            break;
        }
        case DK_LEAVE: {
            int scope = in->imm;
            for (int vi = functionDefinition->scopes[scope].first; vi >= 0;) {
                JSVarDef *variableDefinition = &functionDefinition->variables[vi];
                if (variableDefinition->scopeLevel != scope)
                    break;
                if (variableDefinition->isCaptured)
                    f->emitImm(IROp::closeloc, (uint32_t)(D->parameterCount + vi), IR_NO_REG, vi);
                vi = variableDefinition->scopeNext;
            }
            break;
        }
        case DK_SCOPE: {
            int scope = in->imm;
            if (scope == functionDefinition->bodyScope) {
                /* the hoisted function declarations */
                for (int i = 0; i < functionDefinition->arg_count; i++)
                    if (functionDefinition->arguments[i].functionPoolIndex >= 0)
                        f->emitK(IROp::closure, (uint32_t)i, IR_NO_REG,
                                  f->add_const(ConstKind::func, (uint64_t)functionDefinition->arguments[i].functionPoolIndex));
                for (int i = 0; i < functionDefinition->variableCount; i++)
                    if (functionDefinition->variables[i].scopeLevel == 0 && functionDefinition->variables[i].functionPoolIndex >= 0)
                        f->emitK(IROp::closure, (uint32_t)(D->parameterCount + i), IR_NO_REG,
                                  f->add_const(ConstKind::func, (uint64_t)functionDefinition->variables[i].functionPoolIndex));
            }
            uint32_t lmodnext = 0;
            if (scope == functionDefinition->bodyScope && functionDefinition->isEval) {
                if (functionDefinition->module) {
                    /* called with this true, a module only initialises its global declarations */
                    f->emit(IROp::ldthis, ntemp0);
                    f->emit_jump(IROp::jfalse_any, ntemp0, IR_NO_REG, lmodnext = f->newLabel());
                }
                /* a lexical variable of the caller cannot be redeclared by a var of a direct eval */
                for (int gi = 0; gi < functionDefinition->globalVariableCount && functionDefinition->evalType == JS_EVAL_TYPE_DIRECT; gi++) {
                    JSGlobalVar *hf = &functionDefinition->globalVariables[gi];
                    for (int k = 0; k < functionDefinition->closureVariableCount; k++) {
                        JSClosureVar *closureVariableEntry = &functionDefinition->closureVariable[k];
                        if (closureVariableEntry->closureType == JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF ||
                            closureVariableEntry->closureType == JSClosureTypeEnum::JS_CLOSURE_GLOBAL_DECL ||
                            closureVariableEntry->closureType == JSClosureTypeEnum::JS_CLOSURE_GLOBAL ||
                            closureVariableEntry->closureType == JSClosureTypeEnum::JS_CLOSURE_MODULE_DECL ||
                            closureVariableEntry->closureType == JSClosureTypeEnum::JS_CLOSURE_MODULE_IMPORT)
                            continue;
                        if (closureVariableEntry->var_name == hf->var_name) {
                            if (closureVariableEntry->isLexical)
                                f->emitK(IROp::throwerr, ntemp0, IR_NO_REG,
                                          f->add_const(ConstKind::atom, (uint64_t)hf->var_name | ((uint64_t)JS_THROW_VAR_REDECL << 32)));
                            break;
                        }
                        if (closureVariableEntry->var_name == JS_ATOM__var_ || closureVariableEntry->var_name == JS_ATOM__arg_var_)
                            continue;
                    }
                }
                /* the hoisted global variables and functions */
                for (int gi = 0; gi < functionDefinition->globalVariableCount; gi++) {
                    JSGlobalVar *hf = &functionDefinition->globalVariables[gi];
                    int cvi = -1;
                    bool hasVariableObject = false, forceInitialize = hf->forceInitialize;
                    for (int k = 0; k < functionDefinition->closureVariableCount && cvi < 0; k++) {
                        JSAtom vn = functionDefinition->closureVariable[k].var_name;
                        if (vn == hf->var_name) {
                            forceInitialize = false;
                            cvi = k;
                        } else if (vn == JS_ATOM__var_ || vn == JS_ATOM__arg_var_) {
                            hasVariableObject = true; forceInitialize = true;
                            cvi = k;
                        }
                    }
                    if (cvi < 0) { why = "global variable closure"; break; }
                    if (hf->constantPoolIndex >= 0) {
                        f->emitK(IROp::closure, ntemp0 + 1, IR_NO_REG,
                                  f->add_const(ConstKind::func, (uint64_t)hf->constantPoolIndex));
                        if (hf->var_name == JS_ATOM__default_) /* the name of a default export function */
                            f->emitK(IROp::setname_any, ntemp0 + 1, IR_NO_REG, f->add_const(ConstKind::atom, (uint64_t)JS_ATOM_default));
                    } else if (forceInitialize) {
                        f->emit(IROp::ld_undef, ntemp0 + 1);
                    } else {
                        continue;
                    }
                    if (!hasVariableObject) {
                        f->emitImm(IROp::setcv_any, ntemp0 + 1, IR_NO_REG, cvi);
                    } else {
                        f->emitImm(IROp::getcv_any, ntemp0, IR_NO_REG, cvi);
                        f->emitK(IROp::deff_any, ntemp0, ntemp0 + 1,
                                  f->add_const(ConstKind::atom, (uint64_t)hf->var_name));
                    }
                }
                if (functionDefinition->module) {
                    f->emit(IROp::ld_undef, ntemp0);
                    f->emit(IROp::retasync, ntemp0);
                    f->bind(lmodnext);
                }
            }
            for (int vi = functionDefinition->scopes[scope].first; vi >= 0;) {
                JSVarDef *variableDefinition = &functionDefinition->variables[vi];
                if (variableDefinition->scopeLevel != scope)
                    break;
                if (vi != functionDefinition->argumentsArgumentIndex) {
                    if (variableDefinition->variableKind == JSVarKindEnum::JS_VAR_FUNCTION_DECL ||
                        variableDefinition->variableKind == JSVarKindEnum::JS_VAR_NEW_FUNCTION_DECL) {
                        f->emitK(IROp::closure, nfixed - (uint32_t)D->nlocals + (uint32_t)vi, IR_NO_REG,
                                  f->add_const(ConstKind::func, (uint64_t)variableDefinition->functionPoolIndex));
                    } else {
                        f->emit(IROp::ld_uninit, nfixed - (uint32_t)D->nlocals + (uint32_t)vi);
                    }
                }
                vi = variableDefinition->scopeNext;
            }
            break;
        }
        case DK_VGET: case DK_VPUT: {
            DynBuf byteCode;
            LabelSlot ls;
            int index = 0, op = 0, kind, scopeOperation, chk = 0;
            bool isPut = in->kind == DK_VPUT;
            JSAtom atom = (JSAtom)in->imm;
            uint32_t reg = directMap(in->a, ntemp0, bt, ti0, tf0);
            int nvarsBefore = functionDefinition->variableCount;
            int r;

            bool get_ref = !isPut && in->thisreg == 2;
            bool del = !isPut && in->c == 2;
            bool mkref = !isPut && in->c == 3; /* a reference: the object in reg, the key in reg + 1 */
            if (mkref)
                scopeOperation = OP_scope_make_ref;
            else if (del)
                scopeOperation = OP_scope_delete_var;
            else if (isPut)
                scopeOperation = in->c == 1 ? OP_scope_put_var_init : OP_scope_put_var;
            else
                scopeOperation = get_ref ? OP_scope_get_ref : in->c == 1 ? OP_scope_get_var_undef : OP_scope_get_var;
            memset(&ls, 0, sizeof(ls));
            jsDynamicBufferInitialize(context, &byteCode);
            r = resolveScopeVariable(context, functionDefinition, atom, (int)in->b, scopeOperation, &byteCode, Span<uint8_t>(), &ls, 0);
            const ResIns *tb = (const ResIns *)(const void *)byteCode.buffer;
            int tl = r < 0 ? 0 : (int)(byteCode.size / sizeof(ResIns)), wpos = 0;
            uint32_t lend = IR_NO_LABEL;
            if (r >= 0) {
                /* tests of with objects: [get_loc|get_var_ref idx; with_xxx_var atom label flag]* then the access */
                uint32_t sc = reg + 1;
                while (wpos + 2 <= tl && (tb[wpos].op == OP_get_loc || tb[wpos].op == OP_get_var_ref) &&
                       (tb[wpos + 1].op == OP_with_get_var || tb[wpos + 1].op == OP_with_put_var ||
                        tb[wpos + 1].op == OP_with_get_ref || tb[wpos + 1].op == OP_with_delete_var ||
                        tb[wpos + 1].op == OP_with_make_ref)) {
                    int widx = tb[wpos].index, wop = tb[wpos + 1].op;
                    uint32_t object = (isPut || get_ref || del) ? sc : reg;
                    uint32_t lnot;
                    if (mkref != (wop == OP_with_make_ref) || in->a >= 0x100) {
                        why = "with access";
                        goto drop;
                    }
                    if (mkref) {
                        /* the binding is resolved now; its key is kept for the store */
                        if (tb[wpos].op == OP_get_loc) {
                            if (widx >= D->nlocals) { why = "variable index"; goto drop; }
                            f->emit(IROp::mov_any, object, (uint32_t)D->parameterCount + (uint32_t)widx);
                        } else {
                            if (widx >= functionDefinition->closureVariableCount) { why = "closure index"; goto drop; }
                            f->emitImm(IROp::getcv_any, object, IR_NO_REG, widx);
                        }
                        if (lend == IR_NO_LABEL)
                            lend = f->newLabel();
                        lnot = f->newLabel();
                        f->emitK(IROp::withhas_any, bt, object, f->add_const(ConstKind::atom, (uint64_t)atom | ((uint64_t)tb[wpos + 1].flag << 32)));
                        f->emit_jump(IROp::jfalse_boolean, bt, IR_NO_REG, lnot);
                        f->emitK(IROp::ldk_any, reg + 1, IR_NO_REG, f->add_const(ConstKind::value, irValue(IR_VAL_ATOM, (uint64_t)atom)));
                        f->emit_jump(IROp::jmp, IR_NO_REG, IR_NO_REG, lend);
                        f->bind(lnot);
                        wpos += 2;
                        continue;
                    }
                    if (in->a >= 0x100 || (isPut ? wop != OP_with_put_var : get_ref ? wop != OP_with_get_ref : del ? wop != OP_with_delete_var : wop != OP_with_get_var)) {
                        why = "with access";
                        goto drop;
                    }
                    if (tb[wpos].op == OP_get_loc) {
                        if (widx >= D->nlocals) { why = "variable index"; goto drop; }
                        f->emit(IROp::mov_any, object, (uint32_t)D->parameterCount + (uint32_t)widx);
                    } else {
                        if (widx >= functionDefinition->closureVariableCount) { why = "closure index"; goto drop; }
                        f->emitImm(IROp::getcv_any, object, IR_NO_REG, widx);
                    }
                    if (lend == IR_NO_LABEL)
                        lend = f->newLabel();
                    lnot = f->newLabel();
                    f->emitK(IROp::withhas_any, bt, object, f->add_const(ConstKind::atom, (uint64_t)atom | ((uint64_t)tb[wpos + 1].flag << 32)));
                    f->emit_jump(IROp::jfalse_boolean, bt, IR_NO_REG, lnot);
                    {
                        uint32_t kc = f->add_const(ConstKind::atom, (uint64_t)atom);
                        if (isPut)
                            f->emitK(IROp::withput_any, object, reg, kc);
                        else if (get_ref)
                            f->emitK(IROp::withref_any, reg, object, kc);
                        else if (del) {
                            f->emitK(IROp::ldk_any, reg, IR_NO_REG, f->add_const(ConstKind::value, irValue(IR_VAL_ATOM, (uint64_t)atom)));
                            f->emit(IROp::delete_any, bt, object, reg);
                            f->emit(IROp::box_boolean, reg, bt);
                        }
                        else
                            f->emitK(IROp::withget_any, reg, reg, kc);
                    }
                    f->emit_jump(IROp::jmp, IR_NO_REG, IR_NO_REG, lend);
                    f->bind(lnot);
                    wpos += 2;
                }
                if (lend != IR_NO_LABEL) {
                    if (tl - wpos < 1 || tb[tl - 1].op != OP_label) { why = "with access"; goto drop; }
                    tl -= 1;
                }
                if (get_ref) {
                    if (wpos >= tl || tb[wpos].op != OP_undefined) { why = "with access"; goto drop; }
                    wpos++;
                    f->emit(IROp::ld_undef, reg + 1);
                }
            }
            if (del && r >= 0 && functionDefinition->variableCount == nvarsBefore) {
                if (tl - wpos == 1 && tb[wpos].op == OP_push_false) {
                    f->emitK(IROp::ldk_any, reg, IR_NO_REG, f->add_const(ConstKind::value, irValue(IR_VAL_BOOL, 0)));
                    dynamicBufferFree(&byteCode);
                    if (lend != IR_NO_LABEL)
                        f->bind(lend);
                    break;
                }
                if (tl - wpos == 1 && tb[wpos].op == OP_delete_var) {
                    f->emitK(IROp::delglobal, reg, IR_NO_REG, f->add_const(ConstKind::atom, (uint64_t)tb[wpos].atom));
                    dynamicBufferFree(&byteCode);
                    if (lend != IR_NO_LABEL)
                        f->bind(lend);
                    break;
                }
            }
            if (mkref && r >= 0 && functionDefinition->variableCount == nvarsBefore) {
                /* the reference of a variable that is not in a with object */
                int rk = -1;
                uint32_t kc = 0;
                if (tl - wpos == 1 && (tb[wpos].op == OP_make_loc_ref || tb[wpos].op == OP_make_arg_ref || tb[wpos].op == OP_make_var_ref_ref)) {
                    uint32_t mode = tb[wpos].op == OP_make_loc_ref ? 0 : tb[wpos].op == OP_make_arg_ref ? 1 : 2;
                    kc = f->add_const(ConstKind::atom, (uint64_t)tb[wpos].atom | ((uint64_t)((mode << 16) | tb[wpos].index) << 32));
                    rk = 0;
                } else if (tl - wpos == 1 && tb[wpos].op == OP_make_var_ref) {
                    kc = f->add_const(ConstKind::atom, (uint64_t)tb[wpos].atom);
                    rk = 1;
                }
                if (rk >= 0) {
                    f->emitK(rk == 0 ? IROp::makeref_any : IROp::makegref_any, reg, IR_NO_REG, kc);
                    dynamicBufferFree(&byteCode);
                    if (lend != IR_NO_LABEL)
                        f->bind(lend);
                    break;
                }
            }
            kind = r < 0 ? DR_NONE : directDecode(tb + wpos, tl - wpos, &index, &op, &chk);
            int dbgOperation = tl > wpos ? (int)tb[wpos].op : -1, dbgLength = tl - wpos;
            uint32_t terrAtom = 0; int terrType = 0;
            if (dbgLength == 1 && dbgOperation == OP_throw_error) { terrAtom = tb[wpos].atom; terrType = tb[wpos].flag; }
            dynamicBufferFree(&byteCode);
            if (r < 0) {
                returnValue = -1;
                goto dropSilent;
            }
            if (functionDefinition->variableCount == nvarsBefore && kind == DR_NONE && isPut && dbgLength == 1 && dbgOperation == OP_drop) {
                if (lend != IR_NO_LABEL)
                    f->bind(lend);
                break;  /* a store which is silently ignored */
            }
            if (functionDefinition->variableCount == nvarsBefore && kind == DR_NONE && dbgLength == 1 && dbgOperation == OP_throw_error &&
                terrAtom == (uint32_t)atom) {
                uint32_t kc = f->add_const(ConstKind::atom, (uint64_t)atom | ((uint64_t)terrType << 32));
                f->emitK(IROp::throwerr, reg, IR_NO_REG, kc);
                if (lend != IR_NO_LABEL)
                    f->bind(lend);
                break;
            }
            if (kind == DR_NONE || functionDefinition->variableCount != nvarsBefore) {
                if (runtime->dumpIr) { char ab[64]; jspal_printf(runtime->pal, "DVAR op=%d len=%d nv=%d/%d atom=%s ft=%d\n", dbgOperation, dbgLength, functionDefinition->variableCount, nvarsBefore, JS_AtomGetStr(context, ab, (int)sizeof(ab), atom), (int)functionDefinition->func_type); }
                why = "unsupported variable form";
                goto drop;
            }
            if (chk && (!isPut || (kind != DR_LOC && kind != DR_LOC_CHECK && kind != DR_ARG))) {
                why = "check of a store";
                goto drop;
            }
            if (!isPut && (kind == DR_LOC || kind == DR_LOC_CHECK || kind == DR_ARG)) {
                /* the resolver must find the variable the types were computed for */
                JSStaticType vt = kind == DR_ARG ? (index < functionDefinition->arg_count ? functionDefinition->arguments[index].var_type : JSStaticType::JS_TYPE_NONE)
                                                 : (index < functionDefinition->variableCount ? functionDefinition->variables[index].var_type : JSStaticType::JS_TYPE_NONE);
                if ((uint32_t)vt != in->argumentCount) {
                    why = "variable type";
                    goto drop;
                }
            } else if (!isPut && (uint32_t)in->argumentCount != (uint32_t)JSStaticType::JS_TYPE_NONE) {
                why = "variable type";
                goto drop;
            }
            if (in->kind == DK_VGET && in->thisreg == 1 && (functionDefinition->jsMode & JS_MODE_TYPES)) {
                /* a call target: the signature assumed when the call was emitted
                   (its result type) must be the one of the variable found here */
                /* a call emitted untyped (signature not known yet: recursion, a function
                   declared later) is sound, the callee checks its own arguments */
                if (in->sig && directActualSignature(functionDefinition, kind, index) != in->sig) {
                    why = "typed callee";
                    goto drop;
                }
            }
            if (chk)
                directEmitCheck(f, reg, (JSStaticType)chk, ti0, tf0);
            if (kind == DR_LOC || kind == DR_LOC_CHECK) {
                if (index >= D->nlocals) { why = "variable index"; goto drop; }
                uint32_t var = (uint32_t)D->parameterCount + (uint32_t)index;
                if (kind == DR_LOC_CHECK)
                    f->emitImm(op == OP_put_loc_check_init ? IROp::chkuninit_any : IROp::chkinit_any, var, IR_NO_REG, index);
                if (isPut)
                    f->emit(IROp::mov_any, var, reg);
                else
                    f->emit(IROp::mov_any, reg, var);
            } else if (kind == DR_ARG) {
                if (index >= D->parameterCount) { why = "argument index"; goto drop; }
                if (isPut)
                    f->emit(IROp::mov_any, (uint32_t)index, reg);
                else
                    f->emit(IROp::mov_any, reg, (uint32_t)index);
            } else if (kind == DR_CV) {
                if (index >= functionDefinition->closureVariableCount) { why = "closure index"; goto drop; }
                f->emitImm(isPut ? IROp::setcv_any : IROp::getcv_any, reg, IR_NO_REG, index);
            } else if (kind == DR_CV_CHECK) {
                if (index >= functionDefinition->closureVariableCount) { why = "closure index"; goto drop; }
                f->emitImm(!isPut ? IROp::getcvchk_any : op == OP_put_var_ref_check ? IROp::setcvchk_any : IROp::setcvinit_any,
                            reg, IR_NO_REG, index);
            } else {
                if (index >= functionDefinition->closureVariableCount) { why = "closure index"; goto drop; }
                uint32_t kc = f->add_const(ConstKind::atom,
                                           (uint64_t)functionDefinition->closureVariable[index].var_name | ((uint64_t)index << 32));
                IROp gop = isPut ? (op == OP_put_var_init ? IROp::stglobinit : IROp::stglobal) :
                            op == OP_get_var_undef ? IROp::ldglobal_undef : IROp::ldglobal;
                f->emitK(gop, reg, IR_NO_REG, kc);
            }
            if (lend != IR_NO_LABEL)
                f->bind(lend);
            break;
        }
        default: {
            IROp rop = (IROp)in->op;
            uint32_t a = directMap(in->a, ntemp0, bt, ti0, tf0), b = directMap(in->b, ntemp0, bt, ti0, tf0),
                     cc = directMap(in->c, ntemp0, bt, ti0, tf0);
            if (in->kind == DK_PLAIN && rop == IROp::ldthis && thisreg != IR_NO_REG) {
                f->emit(IROp::mov_any, a, thisreg);
                break;
            }
            if (in->kind == DK_PLAIN && (rop == IROp::evalcall_any || rop == IROp::evalapply_any)) {
                /* the scope becomes the index of its first variable */
                bool call = rop == IROp::evalcall_any;
                int sc = call ? (int)((uint32_t)in->imm >> 16) : in->imm;
                uint32_t first = (uint16_t)(functionDefinition->scopes[sc].first - ARG_SCOPE_END);
                f->emitImm(rop, a, IR_NO_REG, call ? (int32_t)(((uint32_t)in->imm & 0xffff) | (first << 16)) : (int32_t)first);
                break;
            }
            if (in->kind == DK_PLAIN && in->k != IR_NO_REG &&
                (rop == IROp::getpriv_any || rop == IROp::putpriv_any || rop == IROp::privin_any)) {
                BOOL isReference;
                JSVarKindEnum vk;
                JSAtom atom = (JSAtom)D->consts[in->k].payload;
                int pidx = resolveScopePrivateField1(context, &isReference, &vk, functionDefinition, atom, in->imm);
                if (pidx < 0) { returnValue = -1; goto dropSilent; }
                if (isReference ? pidx >= functionDefinition->closureVariableCount : pidx >= D->nlocals) { why = "private name index"; goto drop; }
                if (isReference)
                    f->emitImm(IROp::getcv_any, privk, IR_NO_REG, pidx);
                else
                    f->emit(IROp::mov_any, privk, (uint32_t)D->parameterCount + (uint32_t)pidx);
                if (rop == IROp::privin_any) {
                    f->emit(rop, a, b, privk);
                } else if (rop == IROp::getpriv_any) {
                    uint32_t terr = f->add_const(ConstKind::atom, (uint64_t)atom | ((uint64_t)JS_THROW_VAR_RO << 32));
                    switch (vk) {
                    case JSVarKindEnum::JS_VAR_PRIVATE_FIELD:
                        f->emit(IROp::getpriv_any, a, b, privk);
                        break;
                    case JSVarKindEnum::JS_VAR_PRIVATE_METHOD:
                        f->emit(IROp::chkbrand_any, b, privk);
                        f->emit(IROp::mov_any, a, privk);
                        break;
                    case JSVarKindEnum::JS_VAR_PRIVATE_GETTER:
                    case JSVarKindEnum::JS_VAR_PRIVATE_GETTER_SETTER:
                        f->emit(IROp::chkbrand_any, b, privk);
                        f->emitCall(IROp::callm, a, privk, b, NULL, 0);
                        break;
                    case JSVarKindEnum::JS_VAR_PRIVATE_SETTER:
                        f->emitK(IROp::throwerr, a, IR_NO_REG, terr);
                        break;
                    default:
                        why = "private kind"; goto drop;
                    }
                } else {
                    uint32_t terr = f->add_const(ConstKind::atom, (uint64_t)atom | ((uint64_t)JS_THROW_VAR_RO << 32));
                    switch (vk) {
                    case JSVarKindEnum::JS_VAR_PRIVATE_FIELD:
                        f->emit(IROp::putpriv_any, a, b, privk);
                        break;
                    case JSVarKindEnum::JS_VAR_PRIVATE_METHOD:
                    case JSVarKindEnum::JS_VAR_PRIVATE_GETTER:
                        f->emitK(IROp::throwerr, a, IR_NO_REG, terr);
                        break;
                    case JSVarKindEnum::JS_VAR_PRIVATE_SETTER:
                    case JSVarKindEnum::JS_VAR_PRIVATE_GETTER_SETTER: {
                        JSAtom sn = getPrivateSetterName(context, atom);
                        BOOL ref2;
                        JSVarKindEnum vk2;
                        int sidx;
                        if (sn == JS_ATOM_NULL) { returnValue = -1; goto dropSilent; }
                        sidx = resolveScopePrivateField1(context, &ref2, &vk2, functionDefinition, sn, in->imm);
                        context->FreeAtom(sn);
                        if (sidx < 0) { returnValue = -1; goto dropSilent; }
                        if (ref2 ? sidx >= functionDefinition->closureVariableCount : sidx >= D->nlocals) { why = "private name index"; goto drop; }
                        if (ref2)
                            f->emitImm(IROp::getcv_any, privk, IR_NO_REG, sidx);
                        else
                            f->emit(IROp::mov_any, privk, (uint32_t)D->parameterCount + (uint32_t)sidx);
                        f->emit(IROp::chkbrand_any, a, privk);
                        {
                            uint32_t av[1] = { b };
                            f->emitCall(IROp::callm, privt, privk, a, av, 1);
                        }
                        break;
                    }
                    default:
                        why = "private kind"; goto drop;
                    }
                }
                break;
            }
            switch (op_info(in->op).cls) {
            case InstClass::RI: case InstClass::RRI:
                f->emitImm(rop, a, b, in->imm);
                break;
            case InstClass::RK: case InstClass::RRK:
                f->emitK(rop, a, b, in->k);
                break;
            case InstClass::J: case InstClass::RJ: case InstClass::RRJ:
                f->emit_jump(rop, a, b, LBL(in->label));
                break;
            case InstClass::CALL: {
                uint32_t argumentValues[1024];
                if (in->argumentCount > 1024) { why = "too many arguments"; goto drop; }
                for (uint32_t i = 0; i < in->argumentCount; i++)
                    argumentValues[i] = ntemp0 + D->arguments[in->argumentsOff + i];
                f->emitCall(rop, a, directMap(in->callee, ntemp0, bt, ti0, tf0), directMap(in->thisreg, ntemp0, bt, ti0, tf0),
                             argumentValues, in->argumentCount);
                break;
            }
            default:
                f->emit(rop, a, b, cc);
                break;
            }
            break;
        }
        }
    }
#undef LBL
    context->Free(labels);
    if (!f->ok()) {
        if (runtime->dumpIr) jspal_printf(runtime->pal, "DIRERR %s kind=%d op=%s\n", f->error ? f->error : "?", failN >= 0 ? (int)D->instructions[failN].kind : -1, failN >= 0 ? op_info(D->instructions[failN].op).name : "-");
        jsVmNoteCodegen(NULL, "ir error");
        D->ir->destroy();
        context->Free(D->ir);
        D->ir = NULL;
        goto dropped;
    }
    return 0;

 drop:
    jsVmNoteCodegen(NULL, why ? why : "dropped");
 dropSilent:
    context->Free(labels);
    if (D->ir) {
        D->ir->destroy();
        context->Free(D->ir);
        D->ir = NULL;
    }
 dropped:
    jsCodegenFree(context, D, false);
    functionDefinition->codegen = NULL;
    return returnValue;
}

/* Called while the line table slots of the stack bytecode are alive: the
   source offsets recorded in the IR become stack bytecode offsets so the
   backtrace and the line lookups work like they do for converted code. */
