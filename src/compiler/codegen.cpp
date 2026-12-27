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
    uint32_t callee, thisreg, args_off, argc;
    uint32_t pos; /* source offset + 1, 0 if unknown */
    uint64_t sig; /* VGET of a call target: the typed signature the emitter assumed, 0 if none */
};

struct DConst {
    ConstKind kind;
    uint64_t payload;
};

struct JSCodegen {
    DInst *insts; int ninsts, insts_size;
    DConst *consts; int nconsts, consts_size;
    uint32_t *args; int nargs_used, args_size;
    JSAtom *atoms; int natoms, atoms_size;
    int nlabels, maxtemp;
    int nargs, nlocals;
    bool uses_this, uses_priv, uses_home, uses_superctor;
    bool uses_arguments, uses_newtarget, uses_funcname;
    IRFunc *ir;
};

static void js_codegen_free(JSContext *ctx, JSCodegen *D, bool keep_atoms)
{
    if (!D)
        return;
    if (!keep_atoms) {
        for (int i = 0; i < D->natoms; i++)
            ctx->FreeAtom(D->atoms[i]);
        ctx->Free(D->atoms);
    }
    if (D->ir) {
        D->ir->destroy();
        ctx->Free(D->ir);
    }
    ctx->Free(D->insts);
    ctx->Free(D->consts);
    ctx->Free(D->args);
    ctx->Free(D);
}

struct DLoop { uint32_t brk, cont; JSAtom name; bool block; int tdepth, ctdepth, fin, scope; }; /* cont == IR_NO_LABEL: a switch or a labeled block */
struct DFin { /* a try with a finally block being compiled */
    int X, F;                 /* temps: the exception or return value, the completion code */
    uint32_t lc;              /* entry of the finally block with F set */
    int tdepth0, scope;       /* handler depth outside the try, scope of the statement */
    int npend;
    struct { int kind, li; } pend[6]; /* jumps (kind 1 break, 2 continue) left through the block, code 3 + index */
    bool has_ret;             /* a return goes through the block, code 2 */
};
struct DUsing { /* the try-finally of a block that holds using declarations */
    int scope, X, F, S, savebase;
    uint32_t lfin, lc, lend;
    bool async;
};
struct DIter { int level, reg; bool is_async; }; /* a for-of loop: the handler depth inside it and its iterator temp */
struct DLv { int kind; int end; int d; uint32_t pos; }; /* 1 identifier, 2 member, 3 index */

struct DCtx {
    JSParseState *s;
    JSContext *ctx;
    JSFunctionDef *fd;
    JSCodegen *D;
    const char *why;
    bool hard;
    int chain_kind; /* last_kind when the last optional chain ended: a property access */
    bool expr_comma; /* the last expression was a comma list */
    bool dec_expr; /* a decorator expression: no index access */
    bool delete_next, delete_done; /* 'delete a?.b': the operand chain performs the deletion */
    const uint8_t *noin_ptr;  /* the 'in' token that ends a for-in head initializer */
    uint32_t call_end;     /* instruction count where the last call expression ended */
    uint32_t chain_end_at; /* instruction count where the last optional chain ended, 0 if none */
    int cur_scope, next_scope;
    DLoop loops[16];
    int nloops;
    bool nolet;               /* the statement is a sub-statement: 'let' then a line break is an identifier */
    int nfinally; /* finally blocks seen (script completion value) */
    struct list_head *child_it; /* next child function in source order */
    int anon_class = -1;      /* the defclass instruction of an anonymous class expression, or -1 */
    int anon_at, anon_d;      /* an anonymous function was just created in temp anon_d, ninsts == anon_at */
    int anon_k;               /* index of the instruction to name it */
    int ns_ri;                /* next exported statement of a namespace body */
    int enum_ord;             /* the enum blocks walked so far */
    int tdepth;               /* active exception handlers */
    int fin;                  /* of which belong to a try with a finally block */
    DFin fins[8];             /* the try-finally statements being compiled, innermost last */
    int nfins;
    DUsing usings[4];
    int nusings;
    int using_scope;          /* scope of the statement list that may hold using declarations, -1 if none */
    int field_next;           /* next class field mark of the function */
    int hid_next;             /* next hidden decorator variable of the function (JSFunctionDef::hid) */
    JSAtom cdec[8];           /* class decorators read before the class */
    int ncdec;
    DIter its[16];            /* the for-of loops being compiled, innermost last */
    int nits;
    int base;                 /* first free temporary of the statements (a switch keeps its value below) */
    JSAtom pending_label;     /* label of the loop that is about to start */
    int bound_at;
    DLv lv;
    int last_kind; /* 1 member, 2 index: the call below becomes a method call */
    int last_end;
    int pt_kind;              /* a member target of a pattern, made before its value: 2 named, 3 indexed */
    uint32_t pt_k;
    bool pt_pv;
    int pt_ro;                /* the registers (temps) of the object and the key of that target */
    bool preref;              /* the reference of the next pattern target was made before its value was read */
    uint32_t paren_lv_end;    /* ninsts after a parenthesized name: (x) = function () {} does not name the function */
    int paren_n0;
    int paren_end; /* instruction count after the last parenthesized expression */
    int depth;
    uint32_t pos;
    DInst dummy;
    bool types;               /* "use types" function: expression types are tracked */
    uint32_t lit_k;           /* constant index of the last integer literal */
    uint32_t store_pos;       /* position of the member store of the assignment being compiled */
    JSStaticType lv_obj, lv_idx; /* types of the object and the index of the last element read */
    JSStaticType ety[256];    /* static type of the value in each temporary */
};

static void d_here(DCtx *c)
{
    c->pos = (uint32_t)(c->s->token.ptr - c->s->buf_start) + 1;
}

static bool d_bail(DCtx *c, const char *why)
{
    if (!c->why) {
        c->why = why;
        if (c->ctx->rt->dump_ir) { char b[48]; int n = 0; const uint8_t *q = c->s->token.ptr; while (n < 40 && q[n] && q[n] != 10) { b[n] = (char)q[n]; n++; } b[n] = 0; jspal_printf(c->ctx->rt->pal, "DWHY %s @ %s \x01%s\n", why, b, c->s->filename ? c->s->filename : "?"); }
    }
    return false;
}

static bool d_next(DCtx *c)
{
    if (next_token(c->s)) {
        c->hard = true;
        if (!c->why)
            c->why = "lexer error";
        return false;
    }
    return true;
}

static uint32_t d_temp(DCtx *c, int d)
{
    if (d < 0 || d > 200) {
        d_bail(c, "expression too deep");
        return 0;
    }
    if (d + 2 > c->D->maxtemp)
        c->D->maxtemp = d + 2;
    return (uint32_t)d;
}

static inline JSStaticType d_ty(DCtx *c, int d)
{
    return (d >= 0 && d < 256) ? c->ety[d] : JSStaticType::JS_TYPE_NONE;
}

static inline void d_setty(DCtx *c, int d, JSStaticType t)
{
    if (d >= 0 && d < 256)
        c->ety[d] = c->types ? t : JSStaticType::JS_TYPE_NONE;
}

static DInst *d_new(DCtx *c, uint16_t op, uint8_t kind)
{
    JSCodegen *D = c->D;
    DInst *in;
    if (D->ninsts >= (1 << 20)) {
        d_bail(c, "function too large");
        return &c->dummy;
    }
    if (js_expand_array(c->ctx, &D->insts, &D->insts_size, D->ninsts + 1)) {
        c->hard = true;
        d_bail(c, "out of memory");
        return &c->dummy;
    }
    in = &D->insts[D->ninsts++];
    memset(in, 0, sizeof(*in));
    in->a = in->b = in->c = in->callee = in->thisreg = IR_NO_REG;
    in->k = IR_NO_REG;
    in->label = IR_NO_LABEL;
    in->pos = c->pos;
    if (c->store_pos && (kind == DK_VPUT || op == (uint16_t)IROp::setf_any || op == (uint16_t)IROp::setidx_any ||
                         op == (uint16_t)IROp::putpriv_any || op == (uint16_t)IROp::putsuperval_any))
        in->pos = c->store_pos;
    in->op = op;
    in->kind = kind;
    return in;
}

static void d_op(DCtx *c, IROp op, uint32_t a, uint32_t b = IR_NO_REG, uint32_t cc = IR_NO_REG)
{
    DInst *in = d_new(c, (uint16_t)op, DK_PLAIN);
    in->a = a; in->b = b; in->c = cc;
}

static void d_imm(DCtx *c, IROp op, uint32_t a, uint32_t b, int32_t imm)
{
    DInst *in = d_new(c, (uint16_t)op, DK_PLAIN);
    in->a = a; in->b = b; in->imm = imm;
}

static void d_k(DCtx *c, IROp op, uint32_t a, uint32_t b, uint32_t k)
{
    DInst *in = d_new(c, (uint16_t)op, DK_PLAIN);
    in->a = a; in->b = b; in->k = k;
}

/* private name access: a, b and k as for getf_any/setf_any; phase 2 resolves the name (scope in imm) */
static void d_priv(DCtx *c, IROp op, uint32_t a, uint32_t b, uint32_t k)
{
    DInst *in = d_new(c, (uint16_t)op, DK_PLAIN);
    in->a = a; in->b = b; in->k = k;
    in->imm = c->cur_scope;
    c->D->uses_priv = true;
}

static void d_setm(DCtx *c, bool pv, uint32_t obj, uint32_t val, uint32_t k)
{
    if (pv)
        d_priv(c, IROp::putpriv_any, obj, val, k);
    else
        d_k(c, IROp::setf_any, obj, val, k);
}

static void d_jump(DCtx *c, IROp op, uint32_t a, uint32_t label)
{
    DInst *in = d_new(c, (uint16_t)op, DK_PLAIN);
    in->a = a; in->label = label;
}

static uint32_t d_label(DCtx *c)
{
    return (uint32_t)c->D->nlabels++;
}

static void d_bind(DCtx *c, uint32_t label)
{
    DInst *in = d_new(c, 0, DK_BIND);
    in->label = label;
    c->bound_at = c->D->ninsts;
}

/* args are the consecutive temporaries first .. first + argc - 1 */
static void d_call(DCtx *c, IROp op, uint32_t dst, uint32_t callee, uint32_t thisreg,
                   uint32_t first, uint32_t argc)
{
    JSCodegen *D = c->D;
    uint32_t off = (uint32_t)D->nargs_used;
    if (argc > 1024) {
        d_bail(c, "too many arguments");
        return;
    }
    if (js_expand_array(c->ctx, &D->args, &D->args_size, D->nargs_used + (int)argc + 1)) {
        c->hard = true;
        d_bail(c, "out of memory");
        return;
    }
    for (uint32_t i = 0; i < argc; i++)
        D->args[D->nargs_used++] = first + i;
    DInst *in = d_new(c, (uint16_t)op, DK_PLAIN);
    in->a = dst; in->callee = callee; in->thisreg = thisreg;
    in->args_off = off; in->argc = argc;
}

static uint32_t d_const(DCtx *c, ConstKind kind, uint64_t payload)
{
    JSCodegen *D = c->D;
    if (js_expand_array(c->ctx, &D->consts, &D->consts_size, D->nconsts + 1)) {
        c->hard = true;
        d_bail(c, "out of memory");
        return 0;
    }
    D->consts[D->nconsts].kind = kind;
    D->consts[D->nconsts].payload = payload;
    return (uint32_t)D->nconsts++;
}

/* the function keeps a reference on every atom it names */
static JSAtom d_atom(DCtx *c, JSAtom atom)
{
    JSCodegen *D = c->D;
    if (js_expand_array(c->ctx, &D->atoms, &D->atoms_size, D->natoms + 1)) {
        c->hard = true;
        d_bail(c, "out of memory");
        return atom;
    }
    D->atoms[D->natoms++] = c->ctx->DupAtom(atom);
    return atom;
}

static void d_ldk_int(DCtx *c, uint32_t dst, int32_t v)
{
    d_k(c, IROp::ldk_any, dst, IR_NO_REG, d_const(c, ConstKind::value, ir_val(IR_VAL_INT, (uint32_t)v)));
}

static void d_ldk_bool(DCtx *c, uint32_t dst, bool v)
{
    d_k(c, IROp::ldk_any, dst, IR_NO_REG, d_const(c, ConstKind::value, ir_val(IR_VAL_BOOL, v)));
}

static void d_ldk_cpool(DCtx *c, uint32_t dst, int idx)
{
    d_k(c, IROp::ldk_any, dst, IR_NO_REG, d_const(c, ConstKind::value, ir_val(IR_VAL_CPOOL, (uint32_t)idx)));
}

/* the run-time check of a value stored into a typed variable or returned
   from a typed function (same operations as the converter emits) */
static void d_check(DCtx *c, uint32_t r, JSStaticType t)
{
    switch (t) {
    case JSStaticType::JS_TYPE_I32:
        d_op(c, IROp::unbox_i32, D_TI(0), r);
        d_op(c, IROp::box_i32, r, D_TI(0));
        break;
    case JSStaticType::JS_TYPE_F64:
        d_op(c, IROp::unbox_f64, D_TF(0), r);
        d_op(c, IROp::box_f64, r, D_TF(0));
        break;
    case JSStaticType::JS_TYPE_F64ARR: d_op(c, IROp::chk_f64arr, r); break;
    case JSStaticType::JS_TYPE_I32ARR: d_op(c, IROp::chk_i32arr, r); break;
    case JSStaticType::JS_TYPE_BOOL: d_op(c, IROp::chk_bool, r); break;
    case JSStaticType::JS_TYPE_STRING: d_op(c, IROp::chk_str, r); break;
    default: d_op(c, IROp::chk_obj, r); break;
    }
}

/* result type of a binary operator on typed operands (the rules of the
   stack path analysis in types.cpp) */
static JSStaticType d_binres(IROp op, JSStaticType a, JSStaticType b)
{
    switch (op) {
    case IROp::add_any: case IROp::sub_any: case IROp::mul_any:
        if (a == JSStaticType::JS_TYPE_I32 && b == JSStaticType::JS_TYPE_I32) return JSStaticType::JS_TYPE_I32;
        /* fall through */
    case IROp::mod_any:
        if (tp_is_int(a) && tp_is_int(b)) return JSStaticType::JS_TYPE_INT;
        return (tp_is_num(a) && tp_is_num(b)) ? JSStaticType::JS_TYPE_F64 : JSStaticType::JS_TYPE_NONE;
    case IROp::div_any: case IROp::pow_any: case IROp::shr_any:
        return (tp_is_num(a) && tp_is_num(b)) ? JSStaticType::JS_TYPE_F64 : JSStaticType::JS_TYPE_NONE;
    case IROp::band_any: case IROp::bor_any: case IROp::bxor_any:
    case IROp::shl_any: case IROp::sar_any:
        return (tp_is_num(a) && tp_is_num(b)) ? JSStaticType::JS_TYPE_I32 : JSStaticType::JS_TYPE_NONE;
    default:
        return JSStaticType::JS_TYPE_NONE;
    }
}

/* l = l op r. i32 + i32, i32 - i32 and i32 * i32 wrap around */
static JSStaticType d_binval(DCtx *c, IROp op, uint32_t l, uint32_t r, JSStaticType tl, JSStaticType tr)
{
    JSStaticType res = c->types ? d_binres(op, tl, tr) : JSStaticType::JS_TYPE_NONE;
    if (res == JSStaticType::JS_TYPE_I32 && (op == IROp::add_any || op == IROp::sub_any || op == IROp::mul_any)) {
        d_op(c, IROp::unbox_i32, D_TI(0), l);
        d_op(c, IROp::unbox_i32, D_TI(1), r);
        d_op(c, op == IROp::add_any ? IROp::add_i32 : op == IROp::sub_any ? IROp::sub_i32 : IROp::mul_i32,
             D_TI(2), D_TI(0), D_TI(1));
        d_op(c, IROp::box_i32, l, D_TI(2));
    } else {
        d_op(c, op, l, l, r);
    }
    return res;
}

/* declared type of a name as the resolver will find it, from the variables
   known at the end of the function body */
static JSStaticType d_var_type(DCtx *c, JSAtom atom, int scope, const JSVarDef **pvd)
{
    JSFunctionDef *fd = c->fd;
    int idx;
    *pvd = NULL;
    if (!c->types || scope < 0 || scope >= fd->scope_count)
        return JSStaticType::JS_TYPE_NONE;
    for (idx = fd->scopes[scope].first; idx >= 0;) {
        const JSVarDef *vd = &fd->vars[idx];
        if (vd->var_name == atom) {
            *pvd = vd;
            return vd->var_type;
        }
        idx = vd->scope_next;
    }
    if (idx != ARG_SCOPE_END) {
        int v = find_var(c->ctx, fd, atom);
        if (v >= 0) {
            const JSVarDef *vd = (v & ARGUMENT_VAR_OFFSET) ? &fd->args[v - ARGUMENT_VAR_OFFSET] : &fd->vars[v];
            *pvd = vd;
            return vd->var_type;
        }
    }
    return JSStaticType::JS_TYPE_NONE;
}

enum { DR_NONE, DR_LOC, DR_LOC_CHECK, DR_ARG, DR_CV, DR_GLOBAL, DR_CV_CHECK };

/* the typed signature of the function declaration a call target names, as the resolver will find it */
static uint64_t d_callee_sig(DCtx *c, JSAtom atom)
{
    JSFunctionDef *fd = c->fd, *pf, *root;
    const JSVarDef *vd;
    if (!c->types)
        return 0;
    d_var_type(c, atom, c->cur_scope, &vd);
    if (vd)
        return vd->sig && vd->is_const ? vd->sig : 0;
    for (pf = fd->parent; pf; pf = pf->parent) {
        int v = find_var(c->ctx, pf, atom);
        if (v >= 0) {
            if (v & ARGUMENT_VAR_OFFSET)
                return 0;
            return pf->vars[v].sig && pf->vars[v].is_const ? pf->vars[v].sig : 0;
        }
    }
    root = fd;
    while (root->parent)
        root = root->parent;
    for (int i = 0; i < root->gsig_count; i++)
        if (root->gsig_name[i] == atom)
            return root->gsig[i];
    return 0;
}

/* the same signature from the variable the resolver chose: kind and idx as decoded */
static uint64_t d_actual_sig(JSFunctionDef *fd, int kind, int idx)
{
    if (!(fd->js_mode & JS_MODE_TYPES))
        return 0;
    if (kind == DR_LOC || kind == DR_LOC_CHECK)
        return idx < fd->var_count && fd->vars[idx].sig && fd->vars[idx].is_const ? fd->vars[idx].sig : 0;
    if (kind == DR_CV || kind == DR_CV_CHECK) {
        for (int depth = 0; depth < 64; depth++) {
            const JSClosureVar *cv;
            if (idx < 0 || idx >= fd->closure_var_count || !fd->parent)
                return 0;
            cv = &fd->closure_var[idx];
            if (cv->closure_type == JSClosureTypeEnum::JS_CLOSURE_REF) {
                idx = cv->var_idx;
                fd = fd->parent;
                continue;
            }
            if (cv->closure_type != JSClosureTypeEnum::JS_CLOSURE_LOCAL)
                return 0;
            fd = fd->parent;
            if (cv->var_idx >= fd->var_count || !(fd->js_mode & JS_MODE_TYPES))
                return 0;
            return fd->vars[cv->var_idx].sig && fd->vars[cv->var_idx].is_const ? fd->vars[cv->var_idx].sig : 0;
        }
        return 0;
    }
    if (kind == DR_GLOBAL) {
        JSAtom name;
        if (idx < 0 || idx >= fd->closure_var_count)
            return 0;
        name = fd->closure_var[idx].var_name;
        for (int depth = 0; depth < 64; depth++) {
            const JSClosureVar *cv;
            if (idx < 0 || idx >= fd->closure_var_count)
                return 0;
            cv = &fd->closure_var[idx];
            if (cv->closure_type == JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF && fd->parent) {
                idx = cv->var_idx;
                fd = fd->parent;
                continue;
            }
            if (cv->closure_type != JSClosureTypeEnum::JS_CLOSURE_GLOBAL &&
                cv->closure_type != JSClosureTypeEnum::JS_CLOSURE_GLOBAL_DECL)
                return 0;
            break;
        }
        if (fd->parent || !(fd->js_mode & JS_MODE_TYPES))
            return 0;
        for (int i = 0; i < fd->gsig_count; i++)
            if (fd->gsig_name[i] == name)
                return fd->gsig[i];
    }
    return 0;
}

static void d_vget(DCtx *c, uint32_t dst, JSAtom atom, int mode)
{
    DInst *in = d_new(c, 0, DK_VGET);
    in->a = dst; in->imm = (int32_t)atom; in->b = (uint32_t)c->cur_scope; in->c = (uint32_t)mode;
}

/* a static type error: the same SyntaxError the stack checker reports */
static bool d_type_error_assign(DCtx *c, JSAtom var, bool is_ret)
{
    JSFunctionDef *fd = c->fd;
    char fbuf[ATOM_GET_STR_BUF_SIZE], vbuf[ATOM_GET_STR_BUF_SIZE];
    const char *fname = fd->func_name == JS_ATOM_NULL ? "<anonymous>" : JS_AtomGetStr(c->ctx, fbuf, sizeof(fbuf), fd->func_name);
    const char *vname = is_ret || var == JS_ATOM_NULL ? "" : JS_AtomGetStr(c->ctx, vbuf, sizeof(vbuf), var);
    const uint8_t *p = c->pos > 0 ? c->s->buf_start + (c->pos - 1) : c->s->token.ptr;
    c->hard = true;
    return js_parse_error_pos(c->s, p, "type error in '%s': cannot assign an f64 to the i32 %s%s%s (use | 0 to convert)",
                              fname, is_ret ? "return value" : "variable", vname[0] ? " " : "", vname) != 0 && false;
}

static void d_vput(DCtx *c, uint32_t src, JSAtom atom, int mode)
{
    if (c->types && !c->hard && src < 256 && c->ety[src] == JSStaticType::JS_TYPE_F64) {
        const JSVarDef *vd;
        if (d_var_type(c, atom, c->cur_scope, &vd) == JSStaticType::JS_TYPE_I32) {
            d_type_error_assign(c, atom, false);
            return;
        }
    }
    DInst *in = d_new(c, 0, DK_VPUT);
    in->a = src; in->imm = (int32_t)atom; in->b = (uint32_t)c->cur_scope; in->c = (uint32_t)mode;
}

/* does a store to name have to be mirrored onto the namespace object (see js_namespace_mirror)? */
static JSAtom d_ns_mirror_arg(DCtx *c, JSAtom name)
{
    if (!(c->fd->js_mode & JS_MODE_TYPES))
        return JS_ATOM_NULL;
    JSFunctionDef *f, *ns = NULL;
    int i, n = 0;
    for (f = c->fd; f; f = f->parent) {
        if (f->is_namespace) { ns = f; break; }
        for (i = 0; i < f->var_count; i++)
            if (f->vars[i].var_name == name) return JS_ATOM_NULL;
        for (i = 0; i < f->arg_count; i++)
            if (f->args[i].var_name == name) return JS_ATOM_NULL;
    }
    if (!ns || ns->arg_count < 1)
        return JS_ATOM_NULL;
    for (i = 0; i < ns->var_count; i++)
        if (ns->vars[i].var_name == name) {
            n++;
            if (!ns->vars[i].is_ns_export) return JS_ATOM_NULL;
        }
    return n == 1 ? ns->args[0].var_name : JS_ATOM_NULL;
}

static void d_ns_mirror(DCtx *c, JSAtom name, int d)
{
    JSAtom nsarg = d_ns_mirror_arg(c, name);
    if (nsarg == JS_ATOM_NULL)
        return;
    d_atom(c, nsarg);
    d_vget(c, d_temp(c, d), nsarg, 0);
    c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
    d_vget(c, d_temp(c, d + 1), name, 0);
    c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
    d_atom(c, name);
    d_k(c, IROp::setf_any, d_temp(c, d), d_temp(c, d + 1), d_const(c, ConstKind::atom, name));
}

static void d_scope_enter(DCtx *c, int scope)
{
    DInst *in = d_new(c, 0, DK_SCOPE);
    in->imm = scope;
}

static bool d_expr(DCtx *c, int d);
static bool d_spread_rest(DCtx *c, int d0, int first, uint32_t n, int close);
static bool d_spread_loop(DCtx *c, int d0, int close);
static bool d_assign(DCtx *c, int d);
static bool d_suspend_return(DCtx *c, uint32_t t);
static bool d_pat(DCtx *c, int d, int mode);
static DInst *d_cut(DCtx *c, int i0, int *pn);
static bool d_paste(DCtx *c, DInst *block, int n);
static DInst *d_last_getidx(DCtx *c, int d);
static DInst *d_getidx_rmw(DCtx *c, int d);

static void d_push_loop(DCtx *c, uint32_t brk, uint32_t cont)
{
    DLoop *l = &c->loops[c->nloops++];
    l->brk = brk; l->cont = cont;
    l->name = c->pending_label;
    l->block = false;
    l->tdepth = l->ctdepth = c->tdepth; l->fin = c->fin; l->scope = c->cur_scope;
    c->pending_label = JS_ATOM_NULL;
}

/* close the async iterator in temp I: call return() unless the iterator is finished or has none, and
   await the result. The temps I + 1 and I + 2 are free by then. */
static void d_async_close(DCtx *c, int I)
{
    uint32_t it = d_temp(c, I), r = d_temp(c, I + 1), m = d_temp(c, I + 2);
    uint32_t lskip = d_label(c);
    d_op(c, IROp::ld_undef, r);
    d_op(c, IROp::seq_any, D_BT, it, r);
    d_jump(c, IROp::jtrue_boolean, D_BT, lskip);
    d_imm(c, IROp::itercall_any, r, it, 2);
    d_jump(c, IROp::jtrue_any, m, lskip);
    d_imm(c, IROp::susp, r, IR_NO_REG, 0);
    d_op(c, IROp::recv_any, r);
    d_bind(c, lskip);
}

/* leave the exception handlers down to the given depth, closing the iterators of the for-of loops left */
static void d_unwind(DCtx *c, int depth)
{
    for (int lvl = c->tdepth; lvl > depth; lvl--) {
        d_op(c, IROp::endtry, IR_NO_REG);
        for (int i = c->nits - 1; i >= 0; i--)
            if (c->its[i].level == lvl) {
                if (c->its[i].is_async)
                    d_async_close(c, c->its[i].reg);
                else
                    d_op(c, IROp::iterclose, d_temp(c, c->its[i].reg));
            }
    }
}
/* in a for head that starts with an expression: 1 if it is followed by 'in' and 2 by 'of' (at the top level),
   0 otherwise. The position is restored to hp. */
static int d_for_head_kind(DCtx *c, const JSParsePos *hp)
{
    JSParseState *s = c->s;
    int depth = 0, res = 0;
    for (int n = 0; n < 400; n++) {
        int t = s->token.val;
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
            if (t == TOK_IN) { res = 1; break; }
            if (token_is_pseudo_keyword(s, JS_ATOM_of)) { res = 2; break; }
        }
        if (next_token(s))
            break;
    }
    if (js_parse_seek_token(s, hp))
        c->hard = true;
    return res;
}
/* the first 'in' outside brackets, from the current token; the position is restored */
static const uint8_t *d_find_in(DCtx *c)
{
    JSParseState *s = c->s;
    JSParsePos pos;
    int depth = 0;
    const uint8_t *r = NULL;
    js_parse_get_pos(s, &pos);
    for (int n = 0; n < 2000; n++) {
        int t = s->token.val;
        if (t == TOK_EOF) break;
        if (t == '(' || t == '[' || t == '{') depth++;
        else if (t == ')' || t == ']' || t == '}') { if (--depth < 0) break; }
        else if (depth == 0 && (t == ';' || t == ',')) break;
        else if (depth == 0 && t == TOK_IN) { r = s->token.ptr; break; }
        if (next_token(s)) break;
    }
    if (js_parse_seek_token(s, &pos)) c->hard = true;
    return r;
}
/* 'using' starts a declaration in a for head: 'using x', or 'using of =' (but 'using of of' is an identifier) */
static bool d_using_head(DCtx *c, bool await_)
{
    JSParseState *s = c->s;
    JSParsePos pos;
    int nt;
    bool t2;
    if (!token_is_pseudo_keyword(s, JS_ATOM_using))
        return false;
    nt = peek_token(s, FALSE);
    if (nt == TOK_IDENT)
        return true;
    if (nt != TOK_OF)
        return false;
    if (await_)
        return true;
    js_parse_get_pos(s, &pos);
    if (next_token(s) || next_token(s)) { js_parse_seek_token(s, &pos); c->hard = true; return false; }
    t2 = s->token.val == '=';
    if (js_parse_seek_token(s, &pos)) c->hard = true;
    return t2;
}
/* after the current token: a call '(' or an optional call '?.(' */
static bool d_call_follows(JSParseState *s)
{
    const uint8_t *p = s->buf_ptr;
    while (p < s->buf_end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
        p++;
    if (p >= s->buf_end)
        return false;
    return *p == '(' || (p + 2 < s->buf_end && p[0] == '?' && p[1] == '.' && !(p[2] >= '0' && p[2] <= '9'));
}
static bool d_stmt(DCtx *c);
static bool d_sub(DCtx *c);
static bool d_yield_star(DCtx *c, int d);
static bool d_class(DCtx *c, int d, bool is_expr);
static bool d_decorators(DCtx *c, int d, JSAtom *list, int *n);

/* the next function defined in the source, in the order the stack parser created them */
static JSFunctionDef *d_take_child(DCtx *c)
{
    JSFunctionDef *ch;
    if (c->child_it == &c->fd->child_list)
        return NULL;
    ch = list_entry(c->child_it, JSFunctionDef, link);
    c->child_it = c->child_it->next;
    return ch;
}

/* the child function has been parsed by the stack path: continue after it */
static bool d_skip_child(DCtx *c, JSFunctionDef *ch)
{
    JSParsePos pos;
    if (!ch->end_ptr)
        return d_bail(c, "function end unknown");
    pos.ptr = ch->end_ptr; pos.got_lf = ch->end_got_lf;
    if (js_parse_seek_token(c->s, &pos)) {
        c->hard = true;
        return false;
    }
    return true;
}

/* a name read or written in the function: 'arguments' needs the arguments object, unless a parameter has that name */
static void d_note_name(DCtx *c, JSAtom atom)
{
    if (atom == JS_ATOM_arguments && c->fd->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW) {
        for (int i = 0; i < c->fd->arg_count; i++)
            if (c->fd->args[i].var_name == JS_ATOM_arguments)
                return;
        c->D->uses_arguments = true;
    }
}

/* function expression or arrow function at the current token */
static bool d_closure(DCtx *c, int d)
{
    JSFunctionDef *ch = d_take_child(c);
    if (!ch || ch->parent_cpool_idx < 0)
        return d_bail(c, "missing function");
    if ((ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_EXPR &&
         ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW))
        return d_bail(c, "unsupported function kind");
    d_k(c, IROp::closure, d_temp(c, d), IR_NO_REG, d_const(c, ConstKind::func, (uint64_t)ch->parent_cpool_idx));
    if (!d_skip_child(c, ch))
        return false;
    d_setty(c, d, JSStaticType::JS_TYPE_NONE);
    c->lv.kind = 0;
    c->last_kind = 0;
    c->anon_class = -1;
    c->anon_at = ch->func_name == JS_ATOM_NULL ? c->D->ninsts : -1;
    c->anon_d = d;
    return true;
}

/* an anonymous function that is the whole value of a named binding takes its name */
static void d_name_anon(DCtx *c, int d, JSAtom name)
{
    if (c->anon_at == c->D->ninsts && c->anon_d == d && c->anon_class >= 0) {
        /* the name is known to the class definition, before the static initializers run */
        uint32_t k = c->D->insts[c->anon_class].k;
        c->D->consts[k].payload = (c->D->consts[k].payload & ~(uint64_t)0xffffffffu) | (uint64_t)d_atom(c, name);
    } else if (c->anon_at == c->D->ninsts && c->anon_d == d)
        d_k(c, IROp::setname_any, d_temp(c, d), IR_NO_REG, d_const(c, ConstKind::atom, d_atom(c, name)));
}

#define D_TRY(x) do { if (!(x) || c->hard || c->why) return false; } while (0)

static void d_set_lv(DCtx *c, int kind, int d)
{
    c->lv.kind = kind;
    c->lv.end = c->D->ninsts;
    c->lv.d = d;
    c->lv.pos = c->pos;
}

static void d_call_target_throw(DCtx *c, uint32_t t)
{
    d_k(c, IROp::throwerr, t, IR_NO_REG,
        d_const(c, ConstKind::atom, (uint64_t)JS_ATOM_NULL | ((uint64_t)JS_THROW_ERROR_INVALID_LVALUE_CALL << 32)));
}

static bool d_lv_valid(DCtx *c, int d)
{
    return c->lv.kind != 0 && c->lv.end == c->D->ninsts && c->lv.d == d;
}

static bool d_expect(DCtx *c, int tok)
{
    if (c->s->token.val != tok)
        return d_bail(c, "unexpected token");
    return d_next(c);
}

static bool d_semi(DCtx *c)
{
    JSParseState *s = c->s;
    if (s->token.val == ';')
        return d_next(c);
    if (s->token.val == '}' || s->got_lf || s->token.val == TOK_EOF)
        return true;
    return d_bail(c, "missing semicolon");
}

/* jump to label when the value in T(d) is falsy (or truthy). A comparison
   that has just been boxed jumps on its boolean directly. */
static void d_cond_jump(DCtx *c, int d, bool if_true, uint32_t label, bool fuse = true)
{
    JSCodegen *D = c->D;
    uint32_t t = d_temp(c, d);
    if (fuse && D->ninsts > 0 && D->ninsts != c->bound_at) {
        DInst *last = &D->insts[D->ninsts - 1];
        if (last->kind == DK_PLAIN && last->op == (uint16_t)IROp::box_boolean &&
            last->a == t && last->b == D_BT) {
            D->ninsts--;
            d_jump(c, if_true ? IROp::jtrue_boolean : IROp::jfalse_boolean, D_BT, label);
            return;
        }
    }
    d_jump(c, if_true ? IROp::jtrue_any : IROp::jfalse_any, t, label);
}

static bool d_args(DCtx *c, int d0, uint32_t *pargc, bool *spread = NULL);
static bool d_template_args(DCtx *c, int base, uint32_t *argc);

/* a property name taken from a string token */
static bool d_string_atom(DCtx *c, JSAtom *patom)
{
    JSAtom a = c->ctx->ValueToAtom(c->s->token.u.str.str);
    if (a == JS_ATOM_NULL) {
        c->hard = true;
        return d_bail(c, "out of memory");
    }
    d_atom(c, a);
    c->ctx->FreeAtom(a);
    *patom = a;
    return true;
}

/* the function reads 'this' through a variable (arrow functions, derived constructors) */
static bool d_this_var(DCtx *c)
{
    return (c->fd->is_eval && c->fd->eval_type == JS_EVAL_TYPE_DIRECT) || c->fd->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW ||
           c->fd->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR;
}

/* TypeScript parameter properties: this.x = x for each one (after the fields are defined) */
static void d_param_props(DCtx *c, int d)
{
    JSFunctionDef *ctor = c->fd;
    while (ctor->parent && ctor->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_ARROW)
        ctor = ctor->parent;
    if (!ctor->has_param_props)
        return;
    for (int i = 0; i < ctor->arg_count; i++) {
        if (!ctor->args[i].is_param_prop)
            continue;
        JSAtom name = ctor->args[i].var_name;
        if (d_this_var(c)) {
            d_vget(c, d_temp(c, d), JS_ATOM_this, 0);
            c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
        } else {
            d_op(c, IROp::ldthis, d_temp(c, d));
            c->D->uses_this = true;
        }
        {
            const JSVarDef *vd;
            JSStaticType vt = d_var_type(c, name, c->cur_scope, &vd);
            d_vget(c, d_temp(c, d + 1), name, 0);
            c->D->insts[c->D->ninsts - 1].argc = (uint32_t)vt;
        }
        d_atom(c, name);
        d_k(c, IROp::setf_any, d_temp(c, d), d_temp(c, d + 1), d_const(c, ConstKind::atom, name));
    }
}

/* call the class field initializer (if any) with the object in register obj */
static void d_field_init(DCtx *c, uint32_t obj, int d)
{
    uint32_t lskip = d_label(c);
    d_vget(c, d_temp(c, d), JS_ATOM_class_fields_init, 0);
    c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
    d_jump(c, IROp::jfalse_any, d_temp(c, d), lskip);
    d_call(c, IROp::callm, d_temp(c, d), d_temp(c, d), obj, d_temp(c, d + 1), 0);
    d_bind(c, lskip);
}

static bool d_primary(DCtx *c, int d)
{
    JSParseState *s = c->s;
    uint32_t t = d_temp(c, d);

    c->lv.kind = 0;
    c->last_kind = 0;
    d_here(c);
    d_setty(c, d, JSStaticType::JS_TYPE_NONE);
    switch (s->token.val) {
    case TOK_NUMBER: {
        JSValue v = s->token.u.num.val;
        if (v.tag() == JS_TAG_INT) {
            d_ldk_int(c, t, v.as_int());
            c->lit_k = c->D->insts[c->D->ninsts - 1].k;
            d_setty(c, d, JSStaticType::JS_TYPE_I32);
        } else if (JS_TAG_IS_FLOAT64(v.tag())) {
            d_setty(c, d, JSStaticType::JS_TYPE_F64);
            int idx = cpool_add(s, v);
            if (idx < 0) {
                c->hard = true;
                return d_bail(c, "out of memory");
            }
            d_ldk_cpool(c, t, idx);
        } else if (v.tag() == JS_TAG_BIG_INT || v.tag() == JS_TAG_SHORT_BIG_INT) {
            int idx = cpool_add(s, c->ctx->DupValue(v));
            if (idx < 0) {
                c->hard = true;
                return d_bail(c, "out of memory");
            }
            d_ldk_cpool(c, t, idx);
        } else {
            return d_bail(c, "unsupported number literal");
        }
        return d_next(c);
    }
    case TOK_STRING: {
        int idx = cpool_add(s, c->ctx->DupValue(s->token.u.str.str));
        if (idx < 0) {
            c->hard = true;
            return d_bail(c, "out of memory");
        }
        d_ldk_cpool(c, t, idx);
        return d_next(c);
    }
    case TOK_TEMPLATE: {
        /* an untagged template literal: the parts are added up as strings */
        int n = 0;
        while (s->token.val == TOK_TEMPLATE) {
            const uint8_t *p = s->token.ptr + 1;
            JSToken cooked = s->token;
            bool last;
            c->ctx->FreeValue(s->token.u.str.str);
            s->token.u.str.str = JS_UNDEFINED;
            if (js_parse_string(s, '`', TRUE, p, &cooked, &p)) {
                c->hard = true;
                return d_bail(c, "template string");
            }
            last = s->token.u.str.sep == '`';
            if (JS_VALUE_GET_STRING(cooked.u.str.str)->len != 0 || n == 0) {
                int idx = cpool_add(s, c->ctx->DupValue(cooked.u.str.str));
                if (idx < 0) {
                    c->ctx->FreeValue(cooked.u.str.str);
                    c->hard = true;
                    return d_bail(c, "out of memory");
                }
                if (n == 0) {
                    d_ldk_cpool(c, t, idx);
                } else {
                    d_ldk_cpool(c, d_temp(c, d + 1), idx);
                    d_op(c, IROp::add_any, t, t, d_temp(c, d + 1));
                }
                n++;
            }
            c->ctx->FreeValue(cooked.u.str.str);
            if (last)
                break;
            if (!d_next(c) || !d_expr(c, d + 1))
                return false;
            d_op(c, IROp::tostr_any, d_temp(c, d + 1), d_temp(c, d + 1));
            d_op(c, IROp::add_any, t, t, d_temp(c, d + 1));
            n++;
            if (s->token.val != '}')
                return d_bail(c, "template expression");
            free_token(s, &s->token);
            s->got_lf = FALSE;
            if (js_parse_template_part(s, s->buf_ptr)) {
                c->hard = true;
                return d_bail(c, "template part");
            }
        }
        if (s->token.val != TOK_TEMPLATE)
            return d_bail(c, "template end");
        return d_next(c);
    }
    case TOK_DIV_ASSIGN: case '/': {
        int ib, ic;
        JSValue re;
        if (!c->ctx->compile_regexp)
            return d_bail(c, "regexp unsupported");
        if (s->token.val == TOK_DIV_ASSIGN)
            s->buf_ptr -= 2;
        else
            s->buf_ptr--;
        if (js_parse_regexp(s)) {
            c->hard = true;
            return d_bail(c, "regexp token");
        }
        re = c->ctx->compile_regexp(c->ctx, s->token.u.regexp.body, s->token.u.regexp.flags);
        if (JS_IsException(re)) {
            c->hard = true;
            return d_bail(c, "regexp compile");
        }
        ib = cpool_add(s, c->ctx->DupValue(s->token.u.regexp.body));
        ic = cpool_add(s, re);
        if (ib < 0 || ic < 0) {
            c->hard = true;
            return d_bail(c, "out of memory");
        }
        d_ldk_cpool(c, t, ib);
        d_ldk_cpool(c, d_temp(c, d + 1), ic);
        d_op(c, IROp::regexp_any, t, t, d_temp(c, d + 1));
        return d_next(c);
    }
    case TOK_FUNCTION:
        return d_closure(c, d) && !c->why && !c->hard;
    case TOK_TRUE: case TOK_FALSE:
        d_k(c, IROp::ldk_any, t, IR_NO_REG,
            d_const(c, ConstKind::value, ir_val(IR_VAL_BOOL, s->token.val == TOK_TRUE)));
        return d_next(c);
    case TOK_NULL:
        d_op(c, IROp::ld_null_any, t);
        return d_next(c);
    case TOK_IDENT: {
        JSAtom atom = s->token.u.ident.atom;
        if (s->token.u.ident.is_reserved)
            return d_bail(c, "reserved identifier");
        if (atom == JS_ATOM_async && token_is_pseudo_keyword(s, JS_ATOM_async) && peek_token(s, TRUE) == TOK_FUNCTION) {
            /* async function expression */
            D_TRY(d_next(c));
            return d_closure(c, d) && !c->why && !c->hard;
        }
        if (atom == JS_ATOM_arguments && c->fd->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW)
            d_note_name(c, atom);
        else if (c->fd->is_func_expr && atom == c->fd->func_name)
            c->D->uses_funcname = true;
        d_atom(c, atom);
        if (!d_next(c))
            return false;
        if (s->token.val == TOK_ARROW)
            return d_bail(c, "arrow function");
        {
            const JSVarDef *vd;
            JSStaticType vt = d_var_type(c, atom, c->cur_scope, &vd);
            d_vget(c, t, atom, 0);
            c->D->insts[c->D->ninsts - 1].argc = (uint32_t)vt; /* the type the resolver must confirm */
            d_setty(c, d, vt);
        }
        d_set_lv(c, 1, d);
        return true;
    }
    case '(':
        if (!d_next(c))
            return false;
        c->paren_n0 = c->D->ninsts;
        D_TRY(d_expr(c, d));
        {
            int lk = c->last_kind;
            int lvk = c->lv.kind;
            int n1 = c->D->ninsts;
            D_TRY(d_expect(c, ')'));
            c->last_kind = 0;
            if (c->expr_comma)
                c->anon_at = -1; /* (0, function () {}) is not an anonymous function definition */
            if (lk && !c->expr_comma && (s->token.val == '(' || s->token.val == ')' || s->token.val == TOK_QUESTION_MARK_DOT) &&
                c->D->ninsts == c->last_end)
                c->last_kind = lk; /* (a.b)(x) keeps the this value */
            if (lvk == 1 && n1 - c->paren_n0 == 1)
                c->paren_lv_end = (uint32_t)c->D->ninsts;
            if (lvk != 1 || n1 - c->paren_n0 != 1)
                c->paren_end = c->D->ninsts; /* a value, not a reference: (0, eval)(x) is an indirect eval */
            if (c->chain_end_at == (uint32_t)n1 && c->chain_kind == 4 && (s->token.val == '(' || s->token.val == TOK_QUESTION_MARK_DOT)) {
                c->last_kind = 4;
                c->last_end = c->D->ninsts;
            }
            if (c->last_kind == 0 && ((lk && !c->expr_comma) || (c->chain_end_at == (uint32_t)n1 && c->chain_kind)) && (s->token.val == '(' || s->token.val == TOK_QUESTION_MARK_DOT))
                return d_bail(c, "parenthesized callee");
        }
        return true;
    case TOK_SUPER: {
        if (!d_next(c))
            return false;
        if (s->token.val == '(') {
            uint32_t argc = 0;
            bool spread = false;
            if (!c->fd->super_call_allowed)
                return d_bail(c, "super call outside a derived constructor");
            D_TRY(d_next(c));
            d_vget(c, t, JS_ATOM_this_active_func, 0);
            c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
            d_op(c, IROp::getsuper_any, t, t);
            d_vget(c, d_temp(c, d + 1), JS_ATOM_new_target, 0);
            c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
            D_TRY(d_args(c, d + 2, &argc, &spread));
            if (spread)
                d_imm(c, IROp::applyfn, t, t, 1);
            else
                d_call(c, IROp::callnewt, t, t, d_temp(c, d + 1), d_temp(c, d + 2), argc);
            d_vput(c, t, JS_ATOM_this, 1);
            d_field_init(c, t, d + 1);
            d_param_props(c, d + 1);
            d_setty(c, d, JSStaticType::JS_TYPE_NONE);
            c->lv.kind = 0; c->last_kind = 0;
            c->D->uses_superctor = true;
            return true;
        }
        if (s->token.val != '.' && s->token.val != '[')
            return d_bail(c, "invalid super");
        if (!c->fd->super_allowed)
            return d_bail(c, "super outside a method");
        if (d_this_var(c)) {
            d_vget(c, t, JS_ATOM_this, 0);
            c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
        } else {
            d_op(c, IROp::ldthis, t);
            c->D->uses_this = true;
        }
        if (c->fd->has_this_binding && c->fd->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW && !c->fd->is_eval)
            c->D->uses_home = true; /* an arrow function finds the home object through its closure */
        d_vget(c, d_temp(c, d + 1), JS_ATOM_home_object, 0);
        c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
        d_op(c, IROp::getsuper_any, d_temp(c, d + 1), d_temp(c, d + 1));
        if (s->token.val == '.') {
            JSValue kv;
            int idx;
            D_TRY(d_next(c));
            if (!token_is_ident(s->token.val))
                return d_bail(c, "unsupported member name");
            kv = c->ctx->AtomToString(s->token.u.ident.atom);
            if (JS_IsException(kv)) { c->hard = true; return d_bail(c, "out of memory"); }
            idx = cpool_add(s, kv);
            if (idx < 0) { c->hard = true; return d_bail(c, "out of memory"); }
            d_ldk_cpool(c, d_temp(c, d + 2), idx);
            D_TRY(d_next(c));
        } else {
            D_TRY(d_next(c));
            D_TRY(d_expr(c, d + 2));
            D_TRY(d_expect(c, ']'));
        }
        d_op(c, IROp::getsuperval_any, t, t);
        d_setty(c, d, JSStaticType::JS_TYPE_NONE);
        d_set_lv(c, 5, d);
        c->last_kind = 1;
        c->last_end = c->D->ninsts;
        return true;
    }
    case TOK_IMPORT:
        D_TRY(d_next(c));
        if (s->token.val == '.') {
            D_TRY(d_next(c));
            if (!token_is_pseudo_keyword(s, JS_ATOM_meta) || !s->is_module)
                return d_bail(c, "import.meta");
            D_TRY(d_next(c));
            d_imm(c, IROp::special_any, t, IR_NO_REG, (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_IMPORT_META);
        } else {
            D_TRY(d_expect(c, '('));
            D_TRY(d_assign(c, d));
            if (s->token.val == ',') {
                D_TRY(d_next(c));
                if (s->token.val != ')') {
                    D_TRY(d_assign(c, d + 1));
                    if (s->token.val == ',')
                        D_TRY(d_next(c));
                } else {
                    d_op(c, IROp::ld_undef, d_temp(c, d + 1));
                }
            } else {
                d_op(c, IROp::ld_undef, d_temp(c, d + 1));
            }
            D_TRY(d_expect(c, ')'));
            d_op(c, IROp::import_any, t, t, d_temp(c, d + 1));
        }
        d_setty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->last_kind = 0;
        return true;
    case TOK_THIS:
        if (!d_next(c))
            return false;
        if (d_this_var(c)) {
            d_vget(c, t, JS_ATOM_this, 0);
            c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
            return true;
        }
        d_op(c, IROp::ldthis, t);
        c->D->uses_this = true;
        return true;
    case TOK_NEW: {
        uint32_t argc = 0;
        bool spread = false;
        if (!d_next(c))
            return false;
        if (s->token.val == '.') {
            D_TRY(d_next(c));
            if (s->token.val != TOK_IDENT || s->token.u.ident.atom != JS_ATOM_target)
                return d_bail(c, "unsupported new");
            D_TRY(d_next(c));
            c->D->uses_newtarget = true;
            d_vget(c, t, JS_ATOM_new_target, 0);
            c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
            d_set_lv(c, 1, d);
            return true;
        }
        D_TRY(d_primary(c, d)); /* any primary expression, including function, class and new */
        bool nprop = false;
        for (;;) {
            if (s->token.val == TOK_TEMPLATE) {
                /* new tag`x`(...): the tagged template is the constructor expression */
                uint32_t targc = 0;
                DInst *lastn = c->D->ninsts > 0 ? &c->D->insts[c->D->ninsts - 1] : NULL;
                if (nprop && lastn && lastn->kind == DK_PLAIN && lastn->a == t) {
                    lastn->a = d_temp(c, d + 1);
                    D_TRY(d_template_args(c, d + 2, &targc));
                    d_call(c, IROp::callm, t, d_temp(c, d + 1), t, d_temp(c, d + 2), targc);
                } else {
                    D_TRY(d_template_args(c, d + 1, &targc));
                    d_call(c, IROp::call, t, t, IR_NO_REG, d_temp(c, d + 1), targc);
                }
                nprop = false;
                continue;
            }
            if (s->token.val == '.') {
                JSAtom atom;
                nprop = true;
                D_TRY(d_next(c));
                if (!token_is_ident(s->token.val))
                    return d_bail(c, "unsupported member name");
                atom = d_atom(c, s->token.u.ident.atom);
                D_TRY(d_next(c));
                d_k(c, IROp::getf_any, t, t, d_const(c, ConstKind::atom, atom));
            } else if (s->token.val == '[') {
                nprop = true;
                D_TRY(d_next(c));
                D_TRY(d_expr(c, d + 1));
                D_TRY(d_expect(c, ']'));
                d_op(c, IROp::getidx_any, t, t, d_temp(c, d + 1));
            } else {
                break;
            }
        }
        if (s->token.val == '<' && c->types && !s->got_lf) {
            /* explicit type arguments of new: erased */
            int r = js_is_type_call(s);
            if (r < 0 || (r && js_skip_type_args(s, 0))) { c->hard = true; return d_bail(c, "lexer error"); }
        }
        if (s->token.val == '(') {
            D_TRY(d_next(c));
            D_TRY(d_args(c, d + 2, &argc, &spread));
        }
        d_op(c, IROp::mov_any, d_temp(c, d + 1), t); /* new.target */
        if (spread)
            d_imm(c, IROp::applyfn, t, t, 1);
        else
            d_call(c, IROp::callnewt, t, t, d_temp(c, d + 1), d_temp(c, d + 2), argc);
        c->lv.kind = 0;
        c->last_kind = 0;
        d_setty(c, d, JSStaticType::JS_TYPE_NONE);
        return !c->why && !c->hard;
    }
    case '[': {
        uint32_t n = 0, hidx = 0;
        bool tail = false, last_hole = false;
        D_TRY(d_next(c));
        while (s->token.val != ']') {
            if (s->token.val == TOK_ELLIPSIS) {
                if (tail) {
                    /* the next element goes after the holes */
                    d_ldk_int(c, d_temp(c, d + 1), (int32_t)hidx);
                    D_TRY(d_spread_loop(c, d, ']'));
                } else {
                    D_TRY(d_spread_rest(c, d, d + 1, n, ']'));
                }
                D_TRY(d_next(c));
                c->lv.kind = 0;
                c->last_kind = 0;
                return !c->why && !c->hard;
            }
            if (s->token.val == ',') {
                if (!tail) {
                    /* the elements before the first hole */
                    d_call(c, IROp::arrayfrom, t, t, IR_NO_REG, d_temp(c, d + 1), n);
                    tail = true;
                    hidx = n;
                }
                hidx++;
                last_hole = true;
                D_TRY(d_next(c));
                continue;
            }
            if (!tail && n >= 32) {
                /* a long list: the next elements are defined one at a time */
                d_call(c, IROp::arrayfrom, t, t, IR_NO_REG, d_temp(c, d + 1), n);
                tail = true;
                hidx = n;
            }
            if (tail) {
                D_TRY(d_assign(c, d + 1));
                d_ldk_int(c, d_temp(c, d + 2), (int32_t)hidx);
                d_op(c, IROp::defidx_any, t, d_temp(c, d + 2), d_temp(c, d + 1));
                hidx++;
                last_hole = false;
            } else {
                D_TRY(d_assign(c, d + 1 + (int)n));
                n++;
            }
            if (s->token.val == ',') {
                D_TRY(d_next(c));
            } else if (s->token.val != ']') {
                return d_bail(c, "bad array literal");
            }
        }
        D_TRY(d_next(c));
        if (!tail) {
            d_call(c, IROp::arrayfrom, t, t, IR_NO_REG, d_temp(c, d + 1), n);
        } else if (last_hole) {
            d_ldk_int(c, d_temp(c, d + 1), (int32_t)hidx);
            d_k(c, IROp::setf_any, t, d_temp(c, d + 1), d_const(c, ConstKind::atom, d_atom(c, JS_ATOM_length)));
        }
        c->lv.kind = 0;
        c->last_kind = 0;
        d_setty(c, d, JSStaticType::JS_TYPE_NONE);
        return !c->why && !c->hard;
    }
    case '{': {
        D_TRY(d_next(c));
        d_op(c, IROp::new_object, t);
        while (s->token.val != '}') {
            JSAtom key = JS_ATOM_NULL;
            bool shorthand_ok = false, computed = false, keyed = false;
            int mkind = 0; /* 1 method, 2 getter, 3 setter */
            if (s->token.val == TOK_ELLIPSIS) {
                D_TRY(d_next(c));
                D_TRY(d_assign(c, d + 1));
                d_op(c, IROp::copydata_any, t, d_temp(c, d + 1));
                goto next_member;
            }
            if (s->token.val == '*') {
                D_TRY(d_next(c));
                mkind = 1;
            } else if (s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved &&
                (s->token.u.ident.atom == JS_ATOM_get || s->token.u.ident.atom == JS_ATOM_set ||
                 s->token.u.ident.atom == JS_ATOM_async)) {
                int nt = peek_token(s, FALSE);
                if (!(nt == '(' || nt == ',' || nt == ':' || nt == '}' || nt == '=')) {
                    if (s->token.u.ident.atom == JS_ATOM_async) {
                        D_TRY(d_next(c));
                        if (s->got_lf)
                            return d_bail(c, "async line break");
                        mkind = 1;
                        if (s->token.val == '*')
                            D_TRY(d_next(c));
                    } else {
                        mkind = s->token.u.ident.atom == JS_ATOM_get ? 2 : 3;
                        D_TRY(d_next(c));
                    }
                }
            }
            if (s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved) {
                key = d_atom(c, s->token.u.ident.atom);
                shorthand_ok = mkind == 0;
            } else if (token_is_ident(s->token.val)) {
                key = d_atom(c, s->token.u.ident.atom); /* a keyword or reserved word */
            } else if (s->token.val == TOK_STRING) {
                if (!d_string_atom(c, &key))
                    return false;
            } else if (s->token.val == TOK_NUMBER) {
                JSValue v = s->token.u.num.val;
                keyed = true;
                if (v.tag() == JS_TAG_INT) {
                    d_ldk_int(c, d_temp(c, d + 1), v.as_int());
                } else if (JS_TAG_IS_FLOAT64(v.tag())) {
                    int idx = cpool_add(s, v);
                    if (idx < 0) {
                        c->hard = true;
                        return d_bail(c, "out of memory");
                    }
                    d_ldk_cpool(c, d_temp(c, d + 1), idx);
                } else if (v.tag() == JS_TAG_BIG_INT || v.tag() == JS_TAG_SHORT_BIG_INT) {
                    int idx = cpool_add(s, c->ctx->DupValue(v));
                    if (idx < 0) {
                        c->hard = true;
                        return d_bail(c, "out of memory");
                    }
                    d_ldk_cpool(c, d_temp(c, d + 1), idx);
                } else {
                    return d_bail(c, "unsupported property name");
                }
            } else if (s->token.val == '[') {
                D_TRY(d_next(c));
                D_TRY(d_assign(c, d + 1));
                if (s->token.val != ']')
                    return d_bail(c, "bad computed key");
                computed = true;
                keyed = true;
                d_op(c, IROp::tokey_any, d_temp(c, d + 1), d_temp(c, d + 1), t); /* before the value is evaluated */
            } else {
                return d_bail(c, "unsupported property name");
            }
            D_TRY(d_next(c));
            if (c->types && s->token.val == '<') {
                /* type parameters of a method: erased */
                if (js_skip_type_params(s)) { c->hard = true; return d_bail(c, "lexer error"); }
            }
            if (mkind != 0 || s->token.val == '(') {
                JSFunctionDef *ch;
                if (s->token.val != '(')
                    return d_bail(c, "unsupported property");
                if (!keyed && key != JS_ATOM_NULL) {
                    /* the key as a string value, for the operations taking a key register */
                    JSValue kv = c->ctx->AtomToString(key);
                    int idx;
                    if (JS_IsException(kv)) {
                        c->hard = true;
                        return d_bail(c, "out of memory");
                    }
                    idx = cpool_add(s, kv);
                    if (idx < 0) {
                        c->hard = true;
                        return d_bail(c, "out of memory");
                    }
                    d_ldk_cpool(c, d_temp(c, d + 1), idx);
                }

                if (mkind == 0)
                    mkind = 1;
                ch = d_take_child(c);
                if (!ch || ch->parent_cpool_idx < 0)
                    return d_bail(c, "missing function");
                if ((ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_METHOD &&
                     ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_GETTER &&
                     ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_SETTER))
                    return d_bail(c, "unsupported function kind");
                d_k(c, IROp::closure, d_temp(c, d + 2), IR_NO_REG,
                    d_const(c, ConstKind::func, (uint64_t)ch->parent_cpool_idx));
                if (!d_skip_child(c, ch))
                    return false;
                d_op(c, mkind == 1 ? IROp::defmeth_any : mkind == 2 ? IROp::defget_any : IROp::defset_any,
                     t, d_temp(c, d + 1), d_temp(c, d + 2));
                c->anon_at = -1;
                goto next_member;
            }
            if (s->token.val == ':') {
                D_TRY(d_next(c));
                if (keyed) {
                    D_TRY(d_assign(c, d + 2));
                    if (c->anon_at == c->D->ninsts && c->anon_d == d + 2)
                        d_op(c, IROp::setnamec_any, d_temp(c, d + 2), d_temp(c, d + 1)); /* named by the key */
                    d_op(c, IROp::defidx_any, t, d_temp(c, d + 1), d_temp(c, d + 2));
                    goto next_member;
                }
                D_TRY(d_assign(c, d + 1));
                if (key == JS_ATOM___proto__) {
                    d_op(c, IROp::setproto_any, t, d_temp(c, d + 1));
                    goto next_member;
                }
                d_name_anon(c, d + 1, key);
            } else if (shorthand_ok && (s->token.val == ',' || s->token.val == '}')) {
                d_note_name(c, key);
                d_vget(c, d_temp(c, d + 1), key, 0);
                d_setty(c, d + 1, JSStaticType::JS_TYPE_NONE);
            } else {
                return d_bail(c, "unsupported property");
            }
            d_k(c, IROp::deff_any, t, d_temp(c, d + 1), d_const(c, ConstKind::atom, key));
        next_member:
            if (s->token.val == ',') {
                D_TRY(d_next(c));
            } else if (s->token.val != '}') {
                return d_bail(c, "bad object literal");
            }
        }
        D_TRY(d_next(c));
        c->lv.kind = 0;
        c->last_kind = 0;
        d_setty(c, d, JSStaticType::JS_TYPE_NONE);
        return !c->why && !c->hard;
    }
    case '@':
        if (!c->types)
            return d_bail(c, "decorator");
        D_TRY(d_decorators(c, d, c->cdec, &c->ncdec));
        if (s->token.val != TOK_CLASS)
            return d_bail(c, "decorator");
        return d_class(c, d, true);
    case TOK_CLASS:
        return d_class(c, d, true);
    default:
        return d_bail(c, "unsupported expression");
    }
}

/* the elements of a list that has spread: the first n are in temporaries from d0. The
   array is built in d0 with the next index in d0+1; the elements go through d0+2. */
static bool d_spread_rest(DCtx *c, int d0, int first, uint32_t n, int close)
{
    JSParseState *s = c->s;
    d_call(c, IROp::arrayfrom, d_temp(c, d0), d_temp(c, d0), IR_NO_REG, d_temp(c, first), n);
    d_ldk_int(c, d_temp(c, d0 + 1), (int32_t)n);
    return d_spread_loop(c, d0, close);
}

/* the elements from a spread on are appended to the array in d0 */
static bool d_spread_loop(DCtx *c, int d0, int close)
{
    JSParseState *s = c->s;
    bool last_hole = false;
    d_temp(c, d0 + 2);
    while (s->token.val != close) {
        if (s->token.val == TOK_ELLIPSIS) {
            D_TRY(d_next(c));
            D_TRY(d_assign(c, d0 + 2));
            d_op(c, IROp::arrappend, d_temp(c, d0), d_temp(c, d0 + 2));
        } else if (s->token.val == ',') {
            if (close != ']')
                return d_bail(c, "array hole");
            /* a hole: the next index moves on */
            d_op(c, IROp::inc_any, d_temp(c, d0 + 1), d_temp(c, d0 + 1));
            last_hole = true;
        } else {
            last_hole = false;
            D_TRY(d_assign(c, d0 + 2));
            d_op(c, IROp::arrpush, d_temp(c, d0), d_temp(c, d0 + 2));
        }
        if (s->token.val == ',') {
            D_TRY(d_next(c));
        } else if (s->token.val != close) {
            return d_bail(c, "bad list");
        }
    }
    if (last_hole)
        d_k(c, IROp::setf_any, d_temp(c, d0), d_temp(c, d0 + 1), d_const(c, ConstKind::atom, d_atom(c, JS_ATOM_length)));
    return true;
}

static bool d_args(DCtx *c, int d0, uint32_t *pargc, bool *spread)
{
    /* the current token is after '(' */
    JSParseState *s = c->s;
    uint32_t n = 0;
    while (s->token.val != ')') {
        if (s->token.val == TOK_ELLIPSIS) {
            if (!spread)
                return d_bail(c, "spread argument");
            *spread = true;
            D_TRY(d_spread_rest(c, d0, d0, n, ')'));
            break;
        }
        D_TRY(d_assign(c, d0 + (int)n));
        n++;
        if (s->token.val == ',') {
            if (!d_next(c))
                return false;
        } else if (s->token.val != ')') {
            return d_bail(c, "bad argument list");
        }
    }
    *pargc = n;
    return d_next(c);
}

/* the arguments of a tagged template: the template object (a constant of the function, one per
   site) followed by the values of the substitutions. The current token is the first part. */
static bool d_template_args(DCtx *c, int base, uint32_t *argc)
{
    JSParseState *s = c->s;
    JSContext *ctx = c->ctx;
    JSValue tobj = ctx->NewArray(), raw = JS_UNDEFINED;
    int idx, n = 1, depth = 0;
    if (JS_IsException(tobj)) { c->hard = true; return d_bail(c, "out of memory"); }
    raw = ctx->NewArray();
    if (JS_IsException(raw) || ctx->DefinePropertyValue(tobj, JS_ATOM_raw, ctx->DupValue(raw), JS_PROP_THROW) < 0) {
        ctx->FreeValue(raw); ctx->FreeValue(tobj);
        c->hard = true;
        return d_bail(c, "out of memory");
    }
    idx = cpool_add(s, ctx->DupValue(tobj));
    if (idx < 0) {
        ctx->FreeValue(raw); ctx->FreeValue(tobj);
        c->hard = true;
        return d_bail(c, "out of memory");
    }
    d_ldk_cpool(c, d_temp(c, base), idx);
    while (s->token.val == TOK_TEMPLATE) {
        const uint8_t *p = s->token.ptr + 1;
        JSToken cooked = s->token;
        if (ctx->DefinePropertyValueUint32(raw, depth, ctx->DupValue(s->token.u.str.str),
                                           JS_PROP_ENUMERABLE | JS_PROP_THROW) < 0 ||
            (js_parse_string(s, '`', FALSE, p, &cooked, &p) ? (cooked.u.str.str = JS_UNDEFINED, 0) : 0,
             ctx->DefinePropertyValueUint32(tobj, depth, cooked.u.str.str,
                                            JS_PROP_ENUMERABLE | JS_PROP_THROW) < 0)) {
            ctx->FreeValue(raw); ctx->FreeValue(tobj);
            c->hard = true;
            return d_bail(c, "template object");
        }
        depth++;
        if (s->token.u.str.sep == '`')
            break;
        if (!d_next(c) || !d_expr(c, base + n)) {
            ctx->FreeValue(raw); ctx->FreeValue(tobj);
            return false;
        }
        n++;
        if (s->token.val != '}') {
            ctx->FreeValue(raw); ctx->FreeValue(tobj);
            return d_bail(c, "template expression");
        }
        free_token(s, &s->token);
        s->got_lf = FALSE;
        if (js_parse_template_part(s, s->buf_ptr)) {
            ctx->FreeValue(raw); ctx->FreeValue(tobj);
            c->hard = true;
            return d_bail(c, "template part");
        }
    }
    seal_template_obj(ctx, raw);
    seal_template_obj(ctx, tobj);
    ctx->FreeValue(raw);
    ctx->FreeValue(tobj);
    *argc = (uint32_t)n;
    return d_next(c);
}

static bool d_decorators(DCtx *c, int d, JSAtom *list, int *n);
static bool d_postfix(DCtx *c, int d)
{
    JSParseState *s = c->s;
    uint32_t t = d_temp(c, d);

    uint32_t lchain = IR_NO_LABEL; /* where an optional chain that meets null or undefined ends */
    bool opt_call;
    bool del = c->delete_next;
    bool no_index = c->dec_expr;
    c->delete_next = false;
    c->dec_expr = false;
    auto chain_test = [&](uint32_t reg) {
        if (lchain == IR_NO_LABEL)
            lchain = d_label(c);
        d_op(c, IROp::isundefnull_any, D_BT, reg);
        d_jump(c, IROp::jtrue_boolean, D_BT, lchain);
    };
    D_TRY(d_primary(c, d));
    for (;;) {
        int tok = s->token.val;
        opt_call = false;
        if (tok == '<' && c->types && !s->got_lf) {
            /* explicit type arguments of a call: erased */
            int r = js_is_type_call(s);
            if (r < 0 || (r && js_skip_type_args(s, 0))) { c->hard = true; return d_bail(c, "lexer error"); }
            tok = s->token.val;
        }
        if (tok == '!' && c->types && !s->got_lf) {
            /* non-null assertion: erased */
            D_TRY(d_next(c));
            continue;
        }
        d_here(c);
        uint32_t mpos = c->pos; /* an access is reported at its '.' or '[' */
        if (tok == TOK_QUESTION_MARK_DOT) {
            int nt = peek_token(s, FALSE);
            if (nt == '(') {
                if (!d_next(c))
                    return false;
                tok = '(';
                opt_call = true;
            } else if (nt == '[') {
                chain_test(t);
                if (!d_next(c))
                    return false;
                tok = '[';
            } else {
                chain_test(t);
                tok = '.';
            }
        }
        if (tok == '.') {
            JSAtom atom;
            if (!d_next(c))
                return false;
            if (s->token.val == TOK_PRIVATE_NAME) {
                atom = d_atom(c, s->token.u.ident.atom);
                if (!d_next(c))
                    return false;
                c->pos = mpos;
                d_priv(c, IROp::getpriv_any, t, t, d_const(c, ConstKind::atom, atom));
                d_setty(c, d, JSStaticType::JS_TYPE_NONE);
                d_set_lv(c, 2, d);
                c->last_kind = 1;
            } else {
                if (!token_is_ident(s->token.val))
                    return d_bail(c, "unsupported member name");
                atom = d_atom(c, s->token.u.ident.atom);
                if (!d_next(c))
                    return false;
                c->pos = mpos;
                d_k(c, IROp::getf_any, t, t, d_const(c, ConstKind::atom, atom));
                d_setty(c, d, JSStaticType::JS_TYPE_NONE);
                d_set_lv(c, 2, d);
                c->last_kind = 1;
            }
        } else if (tok == '[' && !no_index) {
            if (!d_next(c))
                return false;
            D_TRY(d_expr(c, d + 1));
            D_TRY(d_expect(c, ']'));
            c->pos = mpos;
            {
                JSStaticType ta = d_ty(c, d), ti = d_ty(c, d + 1);
                c->lv_obj = ta;
                c->lv_idx = ti;
                if (ti == JSStaticType::JS_TYPE_I32 && ta == JSStaticType::JS_TYPE_F64ARR) {
                    d_op(c, IROp::unbox_i32, D_TI(0), d_temp(c, d + 1));
                    d_op(c, IROp::getel_f64, D_TF(0), t, D_TI(0));
                    d_op(c, IROp::box_f64, t, D_TF(0));
                    d_setty(c, d, JSStaticType::JS_TYPE_F64);
                } else if (ti == JSStaticType::JS_TYPE_I32 && ta == JSStaticType::JS_TYPE_I32ARR) {
                    d_op(c, IROp::unbox_i32, D_TI(0), d_temp(c, d + 1));
                    d_op(c, IROp::getel_i32, D_TI(1), t, D_TI(0));
                    d_op(c, IROp::box_i32, t, D_TI(1));
                    d_setty(c, d, JSStaticType::JS_TYPE_I32);
                } else {
                    d_op(c, IROp::getidx_any, t, t, d_temp(c, d + 1));
                    d_setty(c, d, JSStaticType::JS_TYPE_NONE);
                }
            }
            d_set_lv(c, 3, d);
            c->last_kind = 2;
        } else if (tok == '(' || (tok == TOK_TEMPLATE && lchain == IR_NO_LABEL)) {
            uint32_t argc;
            bool method = false;
            uint32_t callpos = c->pos; /* the call is reported at its parenthesis */
            DInst *last = c->D->ninsts > 0 ? &c->D->insts[c->D->ninsts - 1] : NULL;
            auto args = [&](int base, bool *spread_out) {
                if (tok == TOK_TEMPLATE) {
                    *spread_out = false;
                    return d_template_args(c, base, &argc);
                }
                return d_args(c, base, &argc, spread_out);
            };
            if (tok == '(' && !d_next(c))
                return false;
            if (tok == '(' && last && last->kind == DK_VGET && last->a == t && (JSAtom)last->imm == JS_ATOM_eval &&
                lchain == IR_NO_LABEL && !opt_call && c->last_kind == 0 && c->paren_end != c->D->ninsts) {
                /* a direct eval: the code sees the variables of the scope of the call */
                bool sp = false;
                last->thisreg = 0;
                d_setty(c, d, JSStaticType::JS_TYPE_NONE);
                D_TRY(d_args(c, d + 1, &argc, &sp));
                c->pos = callpos;
                if (sp)
                    d_imm(c, IROp::evalapply_any, t, IR_NO_REG, c->cur_scope);
                else
                    d_imm(c, IROp::evalcall_any, t, IR_NO_REG, (int32_t)(argc | ((uint32_t)c->cur_scope << 16)));
                c->lv.kind = 0;
                c->last_kind = 0;
                c->last_end = c->D->ninsts;
                continue;
            }
            if (tok == '(' && last && last->kind == DK_VGET && last->a == t && (JSAtom)last->imm == JS_ATOM_eval && !opt_call && c->paren_end != c->D->ninsts)
                return d_bail(c, "direct eval form");
            uint64_t csig = 0;
            JSAtom cname = JS_ATOM_NULL;
            bool wcall = false;
            if (last && last->kind == DK_VGET && last->a == t) {
                if (has_with_scope(c->fd, c->cur_scope)) {
                    /* a binding found in a with object is called with that object as this */
                    last->thisreg = 2;
                    wcall = method = true;
                } else {
                    last->thisreg = 1; /* a call target: phase 2 checks the signature */
                    last->sig = csig = d_callee_sig(c, cname = (JSAtom)last->imm);
                }
            }
            d_setty(c, d, JSStaticType::JS_TYPE_NONE);
            if (c->last_kind == 4) {
                method = true; /* a parenthesized optional chain: this and the function are in place */
            } else if (c->last_kind != 0 && last && c->D->ninsts == c->last_end && last->kind == DK_PLAIN &&
                last->a == t) {
                /* the callee is a property: keep the object as the this value */
                last->a = d_temp(c, d + 1);
                if (c->last_kind == 2)
                    last->c = d_temp(c, d + 1);
                method = true;
            }
            bool spread = false;
            if (opt_call)
                chain_test(method && !wcall ? d_temp(c, d + 1) : t);
            if (method) {
                D_TRY(args(d + 2, &spread));
                if (spread && wcall) {
                    /* func, this, array are in place */
                } else if (spread) {
                    /* func, this, array */
                    d_op(c, IROp::mov_any, d_temp(c, d + 3), t);
                    d_op(c, IROp::mov_any, t, d_temp(c, d + 1));
                    d_op(c, IROp::mov_any, d_temp(c, d + 1), d_temp(c, d + 3));
                } else if (wcall) {
                    c->pos = callpos;
                    d_call(c, IROp::callm, t, t, d_temp(c, d + 1), d_temp(c, d + 2), argc);
                } else {
                    c->pos = callpos;
                    d_call(c, IROp::callm, t, d_temp(c, d + 1), t, d_temp(c, d + 2), argc);
                }
            } else {
                D_TRY(args(d + 1, &spread));
                if (spread) {
                    d_op(c, IROp::mov_any, d_temp(c, d + 2), d_temp(c, d + 1));
                    d_op(c, IROp::ld_undef, d_temp(c, d + 1));
                } else {
                    c->pos = callpos;
                    d_call(c, IROp::call, t, t, IR_NO_REG, d_temp(c, d + 1), argc);
                }
            }
            if (spread) {
                c->pos = callpos;
                d_imm(c, IROp::applyfn, t, t, 0);
            }
            if (csig && !method) {
                /* a proven argument error is reported by the stack path */
                int np = (int)((csig >> 4) & 15);
                for (int i = 0; i < np && !spread; i++) {
                    JSStaticType pt = (JSStaticType)((csig >> (8 + 4 * i)) & 15);
                    JSStaticType at = i < (int)argc ? d_ty(c, d + 1 + i) : JSStaticType::JS_TYPE_NONE;
                    if (tp_arg_mismatch(pt, at) || (pt != JSStaticType::JS_TYPE_NONE && i >= (int)argc)) {
                        JSFunctionDef *fd = c->fd;
                        char fbuf[ATOM_GET_STR_BUF_SIZE], vbuf[ATOM_GET_STR_BUF_SIZE];
                        const char *fname = fd->func_name == JS_ATOM_NULL ? "<anonymous>" : JS_AtomGetStr(c->ctx, fbuf, sizeof(fbuf), fd->func_name);
                        const char *vname = JS_AtomGetStr(c->ctx, vbuf, sizeof(vbuf), cname);
                        const uint8_t *ep = callpos > 0 ? s->buf_start + (callpos - 1) : s->token.ptr;
                        c->hard = true;
                        if (i >= (int)argc)
                            js_parse_error_pos(s, ep, "type error in '%s': missing argument %d in the call of '%s'",
                                               fname, i + 1, vname);
                        else
                            js_parse_error_pos(s, ep, "type error in '%s': cannot pass %s as argument %d of '%s' (%s parameter%s)",
                                               fname, tp_type_name(at), i + 1, vname, tp_type_name(pt),
                                               pt == JSStaticType::JS_TYPE_I32 && at == JSStaticType::JS_TYPE_F64 ? ", use | 0 to convert" : "");
                        return false;
                    }
                }
                d_setty(c, d, (JSStaticType)(csig & 15));
            }
            c->lv.kind = 0;
            c->last_kind = 0;
            c->call_end = (uint32_t)c->D->ninsts;
        } else if ((tok == TOK_INC || tok == TOK_DEC) && !s->got_lf) {
            IROp op = tok == TOK_INC ? IROp::inc_any : IROp::dec_any;
            if (!d_lv_valid(c, d) && c->call_end == (uint32_t)c->D->ninsts) {
                /* Annex B: a call as the operand throws a ReferenceError once evaluated */
                d_call_target_throw(c, t);
                d_setty(c, d, JSStaticType::JS_TYPE_NONE);
                if (!d_next(c)) return false;
                continue;
            }
            if (!d_lv_valid(c, d))
                return d_bail(c, "bad postfix operand");
            if (!tp_is_num(d_ty(c, d)))
                d_setty(c, d, JSStaticType::JS_TYPE_NONE);
            if (c->lv.kind == 1) {
                /* VGET t; t = ToNumeric(t); u = t + 1; store u */
                JSCodegen *D = c->D;
                DInst *g = &D->insts[D->ninsts - 1];
                JSAtom atom = (JSAtom)g->imm;
                if (has_with_scope(c->fd, (int)g->b)) {
                    /* the reference is resolved once: t, t + 1 */
                    g->c = 3;
                    d_op(c, IROp::getrefv_any, d_temp(c, d + 2), t, d_temp(c, d + 1));
                    d_op(c, IROp::tonum_any, d_temp(c, d + 2), d_temp(c, d + 2));
                    d_op(c, op, d_temp(c, d + 3), d_temp(c, d + 2));
                    d_op(c, IROp::putrefv_any, t, d_temp(c, d + 1), d_temp(c, d + 3));
                    d_op(c, IROp::mov_any, t, d_temp(c, d + 2));
                } else {
                    d_op(c, IROp::tonum_any, t, t);
                    d_op(c, op, d_temp(c, d + 1), t);
                    d_vput(c, d_temp(c, d + 1), atom, 0);
                    d_ns_mirror(c, atom, d + 2);
                }
            } else if (c->lv.kind == 2) {
                DInst *g = &c->D->insts[c->D->ninsts - 1];
                uint32_t k = g->k; bool pv = g->op == (uint16_t)IROp::getpriv_any;
                g->a = d_temp(c, d + 1); /* keep the object in t */
                d_op(c, IROp::tonum_any, d_temp(c, d + 1), d_temp(c, d + 1));
                d_op(c, op, d_temp(c, d + 2), d_temp(c, d + 1));
                d_setm(c, pv, t, d_temp(c, d + 2), k);
                d_op(c, IROp::mov_any, t, d_temp(c, d + 1));
            } else if (c->lv.kind == 3 && d_getidx_rmw(c, d)) {
                c->D->insts[c->D->ninsts - 1].a = d_temp(c, d + 2);
                d_op(c, IROp::tonum_any, d_temp(c, d + 2), d_temp(c, d + 2));
                d_op(c, op, d_temp(c, d + 3), d_temp(c, d + 2));
                d_op(c, IROp::setidx_any, t, d_temp(c, d + 1), d_temp(c, d + 3));
                d_op(c, IROp::mov_any, t, d_temp(c, d + 2));
            } else if (c->lv.kind == 5 && c->D->insts[c->D->ninsts - 1].op == (uint16_t)IROp::getsuperval_any) {
                c->D->insts[c->D->ninsts - 1].a = d_temp(c, d + 4);
                d_op(c, IROp::tonum_any, d_temp(c, d + 4), d_temp(c, d + 4));
                d_op(c, op, d_temp(c, d + 3), d_temp(c, d + 4));
                d_op(c, IROp::putsuperval_any, t);
                d_op(c, IROp::mov_any, t, d_temp(c, d + 4));
            } else {
                return d_bail(c, "postfix on an index");
            }
            c->lv.kind = 0;
            c->last_kind = 0;
            if (!d_next(c))
                return false;
        } else {
            break;
        }
        c->last_end = c->D->ninsts;
        if (c->why || c->hard)
            return false;
    }
    if (lchain != IR_NO_LABEL) {
        uint32_t lend = d_label(c);
        if (del) {
            /* 'delete a?.b': the last access is the deletion, true when the chain is cut short */
            JSCodegen *D = c->D;
            DInst *g = D->ninsts > 0 ? &D->insts[D->ninsts - 1] : NULL;
            if (d_lv_valid(c, d) && c->lv.kind == 2 && g && g->kind == DK_PLAIN &&
                g->op == (uint16_t)IROp::getf_any && g->a == t && g->b == t) {
                JSAtom atom = (JSAtom)D->consts[g->k].payload;
                JSValue kv = c->ctx->AtomToString(atom);
                int idx;
                if (JS_IsException(kv)) { c->hard = true; return d_bail(c, "out of memory"); }
                idx = cpool_add(s, kv);
                if (idx < 0) { c->hard = true; return d_bail(c, "out of memory"); }
                D->ninsts--;
                d_ldk_cpool(c, d_temp(c, d + 1), idx);
                d_op(c, IROp::delete_any, D_BT, t, d_temp(c, d + 1));
            } else if (d_lv_valid(c, d) && c->lv.kind == 3 && d_last_getidx(c, d)) {
                c->D->ninsts--;
                d_op(c, IROp::delete_any, D_BT, t, d_temp(c, d + 1));
            } else if (!d_lv_valid(c, d) && c->call_end == (uint32_t)D->ninsts) {
                /* 'delete a?.()': the call is evaluated and the result is true */
                d_ldk_bool(c, t, true);
                d_jump(c, IROp::jmp, IR_NO_REG, lend);
                d_bind(c, lchain);
                d_ldk_bool(c, t, true);
                d_bind(c, lend);
                d_setty(c, d, JSStaticType::JS_TYPE_NONE);
                c->lv.kind = 0;
                c->last_kind = 0;
                c->delete_done = true;
                return true;
            } else {
                return d_bail(c, "delete of an optional chain");
            }
            d_op(c, IROp::box_boolean, t, D_BT);
            d_jump(c, IROp::jmp, IR_NO_REG, lend);
            d_bind(c, lchain);
            d_ldk_bool(c, t, true);
            d_bind(c, lend);
            d_setty(c, d, JSStaticType::JS_TYPE_NONE);
            c->lv.kind = 0;
            c->last_kind = 0;
            c->delete_done = true;
            return true;
        }
        bool split = false;
        {
            /* '(a?.b)(x)': the callee is split in the this value (t) and the function (d + 1) */
            DInst *g = c->D->ninsts > 0 ? &c->D->insts[c->D->ninsts - 1] : NULL;
            if (c->last_kind != 0 && s->token.val == ')' && !c->expr_comma &&
                d_call_follows(s) &&
                c->D->ninsts == c->last_end && g && g->kind == DK_PLAIN && g->a == t) {
                g->a = d_temp(c, d + 1);
                if (c->last_kind == 2)
                    g->c = d_temp(c, d + 1);
                split = true;
            }
        }
        d_jump(c, IROp::jmp, IR_NO_REG, lend);
        d_bind(c, lchain);
        d_op(c, IROp::ld_undef, t);
        if (split)
            d_op(c, IROp::ld_undef, d_temp(c, d + 1));
        d_bind(c, lend);
        d_setty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0;
        c->chain_kind = split ? 4 : c->last_kind;
        c->last_kind = 0;
        c->chain_end_at = c->D->ninsts;
    }
    return true;
}

static bool d_binary(DCtx *c, int d, int minprec);

static bool d_unary(DCtx *c, int d)
{
    JSParseState *s = c->s;
    uint32_t t = d_temp(c, d);
    int tok = s->token.val;
    uint32_t oppos = (uint32_t)(s->token.ptr - s->buf_start) + 1; /* errors are reported at the operator */

    if (++c->depth > 150) {
        c->depth--;
        return d_bail(c, "nesting too deep");
    }
    bool ok = true;
    switch (tok) {
    case '-': case '+': case '~': {
        if (!d_next(c)) { ok = false; break; }
        if (!d_unary(c, d)) { ok = false; break; }
        {
            JSCodegen *D = c->D;
            DInst *last = D->ninsts > 0 ? &D->insts[D->ninsts - 1] : NULL;
            JSStaticType ot = d_ty(c, d);
            if (tok == '-' && last && last->kind == DK_PLAIN && last->op == (uint16_t)IROp::ldk_any &&
                last->a == t && last->k == c->lit_k && ot == JSStaticType::JS_TYPE_I32 &&
                D->consts[last->k].kind == ConstKind::value) {
                /* -literal is a literal (like the constant folding of the stack path) */
                int32_t v = (int32_t)(uint32_t)D->consts[last->k].payload;
                if (v != 0 && v != INT32_MIN) {
                    D->ninsts--;
                    d_ldk_int(c, t, -v);
                    c->lit_k = D->insts[D->ninsts - 1].k;
                    c->lv.kind = 0; c->last_kind = 0;
                    break;
                }
            }
            c->pos = oppos;
            d_op(c, tok == '-' ? IROp::neg_any : tok == '+' ? IROp::plus_any : IROp::bnot_any, t, t);
            d_setty(c, d, tok == '+' ? (ot == JSStaticType::JS_TYPE_I32 ? JSStaticType::JS_TYPE_I32 : JSStaticType::JS_TYPE_F64) :
                    tok == '~' ? (tp_is_num(ot) ? JSStaticType::JS_TYPE_I32 : JSStaticType::JS_TYPE_NONE) :
                    tp_is_int(ot) ? JSStaticType::JS_TYPE_INT : tp_is_num(ot) ? JSStaticType::JS_TYPE_F64 : JSStaticType::JS_TYPE_NONE);
        }
        c->lv.kind = 0; c->last_kind = 0;
        break;
    }
    case '!':
        if (!d_next(c) || !d_unary(c, d)) { ok = false; break; }
        c->pos = oppos;
        d_op(c, IROp::lnot_any, D_BT, t);
        d_op(c, IROp::box_boolean, t, D_BT);
        d_setty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->last_kind = 0;
        break;
    case TOK_VOID:
        if (!d_next(c) || !d_unary(c, d)) { ok = false; break; }
        d_op(c, IROp::ld_undef, t);
        d_setty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->last_kind = 0;
        break;
    case TOK_TYPEOF: {
        if (!d_next(c) || !d_unary(c, d)) { ok = false; break; }
        JSCodegen *D = c->D;
        if (d_lv_valid(c, d) && c->lv.kind == 1 && D->ninsts > 0 &&
            D->insts[D->ninsts - 1].kind == DK_VGET) {
            D->insts[D->ninsts - 1].c = 1; /* typeof of an unresolvable name does not throw */
        }
        d_op(c, IROp::typeof_any, t, t);
        d_setty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->last_kind = 0;
        break;
    }
    case TOK_INC: case TOK_DEC: {
        IROp op = tok == TOK_INC ? IROp::inc_any : IROp::dec_any;
        if (!d_next(c) || !d_unary(c, d)) { ok = false; break; }
        if (!d_lv_valid(c, d) && c->call_end == (uint32_t)c->D->ninsts) {
            d_call_target_throw(c, d_temp(c, d));
            d_setty(c, d, JSStaticType::JS_TYPE_NONE);
            break;
        }
        if (!d_lv_valid(c, d)) { ok = d_bail(c, "bad prefix operand"); break; }
        {
            JSStaticType ot = d_ty(c, d);
            d_setty(c, d, tp_is_int(ot) ? JSStaticType::JS_TYPE_INT : tp_is_num(ot) ? JSStaticType::JS_TYPE_F64 : JSStaticType::JS_TYPE_NONE);
            if (c->lv.kind == 1 && c->D->ninsts > 0 && c->D->insts[c->D->ninsts - 1].kind == DK_VGET &&
                (JSStaticType)c->D->insts[c->D->ninsts - 1].argc == JSStaticType::JS_TYPE_I32)
                d_setty(c, d, JSStaticType::JS_TYPE_I32); /* the checked value of an i32 variable */
        }
        c->pos = oppos;
        if (c->lv.kind == 1) {
            JSCodegen *D = c->D;
            JSAtom atom = (JSAtom)D->insts[D->ninsts - 1].imm;
            if (has_with_scope(c->fd, (int)D->insts[D->ninsts - 1].b)) {
                D->insts[D->ninsts - 1].c = 3;
                d_op(c, IROp::getrefv_any, d_temp(c, d + 2), t, d_temp(c, d + 1));
                d_op(c, op, d_temp(c, d + 2), d_temp(c, d + 2));
                d_op(c, IROp::putrefv_any, t, d_temp(c, d + 1), d_temp(c, d + 2));
                d_op(c, IROp::mov_any, t, d_temp(c, d + 2));
            } else {
                d_op(c, op, t, t);
                d_vput(c, t, atom, 0);
                d_ns_mirror(c, atom, d + 1);
            }
        } else if (c->lv.kind == 2) {
            DInst *g = &c->D->insts[c->D->ninsts - 1];
            uint32_t k = g->k; bool pv = g->op == (uint16_t)IROp::getpriv_any;
            g->a = d_temp(c, d + 1);
            d_op(c, op, d_temp(c, d + 1), d_temp(c, d + 1));
            d_setm(c, pv, t, d_temp(c, d + 1), k);
            d_op(c, IROp::mov_any, t, d_temp(c, d + 1));
        } else if (c->lv.kind == 3 && d_getidx_rmw(c, d)) {
            c->D->insts[c->D->ninsts - 1].a = d_temp(c, d + 2);
            d_op(c, op, d_temp(c, d + 2), d_temp(c, d + 2));
            d_op(c, IROp::setidx_any, t, d_temp(c, d + 1), d_temp(c, d + 2));
            d_op(c, IROp::mov_any, t, d_temp(c, d + 2));
        } else if (c->lv.kind == 5 && c->D->insts[c->D->ninsts - 1].op == (uint16_t)IROp::getsuperval_any) {
            c->D->insts[c->D->ninsts - 1].a = d_temp(c, d + 3);
            d_op(c, op, d_temp(c, d + 3), d_temp(c, d + 3));
            d_op(c, IROp::putsuperval_any, t);
            d_op(c, IROp::mov_any, t, d_temp(c, d + 3));
        } else {
            ok = d_bail(c, "prefix on an index");
            break;
        }
        c->lv.kind = 0; c->last_kind = 0;
        break;
    }
    case TOK_DELETE: {
        JSCodegen *D;
        DInst *g;
        if (!d_next(c)) { ok = false; break; }
        c->delete_next = s->token.val == TOK_IDENT || s->token.val == TOK_THIS || s->token.val == '(' || s->token.val == '[' ||
                         s->token.val == '{' || s->token.val == TOK_STRING || s->token.val == TOK_NUMBER ||
                         s->token.val == TOK_NULL || s->token.val == TOK_TRUE || s->token.val == TOK_FALSE;
        c->delete_done = false;
        if (!d_unary(c, d)) { c->delete_next = false; ok = false; break; }
        c->delete_next = false;
        if (c->delete_done) {
            c->delete_done = false;
            break;
        }
        D = c->D;
        g = D->ninsts > 0 ? &D->insts[D->ninsts - 1] : NULL;
        if (d_lv_valid(c, d) && c->lv.kind == 1 && (JSAtom)D->insts[D->ninsts - 1].imm == JS_ATOM_new_target) {
            d_ldk_bool(c, t, true); /* not a reference: delete (new.target) is true */
        } else if (d_lv_valid(c, d) && c->lv.kind == 1) {
            /* the read of the name becomes its deletion: false for a variable, true or the result of the
               deletion for a global */
            D->insts[D->ninsts - 1].c = 2;
            d_temp(c, d + 1);
        } else if (d_lv_valid(c, d) && c->lv.kind == 2 && g && g->kind == DK_PLAIN &&
                   g->op == (uint16_t)IROp::getf_any && g->a == t && g->b == t) {
            JSAtom atom = (JSAtom)D->consts[g->k].payload;
            JSValue kv = c->ctx->AtomToString(atom);
            int idx;
            if (JS_IsException(kv)) { c->hard = true; ok = d_bail(c, "out of memory"); break; }
            idx = cpool_add(s, kv);
            if (idx < 0) { c->hard = true; ok = d_bail(c, "out of memory"); break; }
            D->ninsts--;
            d_ldk_cpool(c, d_temp(c, d + 1), idx);
            d_op(c, IROp::delete_any, D_BT, t, d_temp(c, d + 1));
            d_op(c, IROp::box_boolean, t, D_BT);
        } else if (d_lv_valid(c, d) && c->lv.kind == 3 && d_last_getidx(c, d)) {
            D->ninsts--;
            d_op(c, IROp::delete_any, D_BT, t, d_temp(c, d + 1));
            d_op(c, IROp::box_boolean, t, D_BT);
        } else if (d_lv_valid(c, d) && c->lv.kind == 5 && g && g->kind == DK_PLAIN && g->op == (uint16_t)IROp::getsuperval_any) {
            /* delete super.x: a reference error once the operands were evaluated */
            D->ninsts--;
            d_k(c, IROp::throwerr, t, IR_NO_REG,
                d_const(c, ConstKind::atom, (uint64_t)JS_ATOM_NULL | ((uint64_t)JS_THROW_ERROR_DELETE_SUPER << 32)));
        } else if (d_lv_valid(c, d)) {
            ok = d_bail(c, "delete of a reference");
        } else if (c->chain_end_at && c->chain_end_at == D->ninsts) {
            ok = d_bail(c, "delete of an optional chain");
        } else {
            d_ldk_bool(c, t, true);
        }
        d_setty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->last_kind = 0;
        break;
    }
    case TOK_AWAIT:
        if (!(c->fd->func_kind & JS_FUNC_ASYNC)) {
            ok = d_bail(c, "await outside an async function");
            break;
        }
        if (!d_next(c) || !d_unary(c, d)) { ok = false; break; }
        d_imm(c, IROp::susp, t, IR_NO_REG, 0);
        d_op(c, IROp::recv_any, t);
        d_setty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->last_kind = 0;
        break;
    case TOK_PRIVATE_NAME: {
        /* #x in obj */
        JSAtom pn = d_atom(c, s->token.u.ident.atom);
        if (!d_next(c)) { ok = false; break; }
        if (s->token.val != TOK_IN) { ok = d_bail(c, "unsupported expression"); break; }
        if (!d_next(c) || !d_binary(c, d, 9)) { ok = false; break; }
        d_priv(c, IROp::privin_any, t, t, d_const(c, ConstKind::atom, pn));
        d_setty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->last_kind = 0;
        break;
    }
    case '<':
        if (c->fd->js_mode & JS_MODE_TYPES) {
            /* <T>expr: the same as 'expr as T' */
            JSStaticType ty;
            if (js_parse_type(s, &ty)) { c->hard = true; ok = d_bail(c, "lexer error"); break; }
            if (s->token.val != '>') { c->hard = true; ok = d_bail(c, "type assertion"); break; }
            if (!d_next(c) || !d_unary(c, d)) { ok = false; break; }
            if (ty == JSStaticType::JS_TYPE_I32) {
                d_ldk_int(c, d_temp(c, d + 1), 0);
                d_setty(c, d, d_binval(c, IROp::bor_any, t, d_temp(c, d + 1), d_ty(c, d), JSStaticType::JS_TYPE_I32));
            } else if (ty == JSStaticType::JS_TYPE_F64) {
                d_op(c, IROp::plus_any, t, t);
                d_setty(c, d, JSStaticType::JS_TYPE_F64);
            }
            c->lv.kind = 0; c->last_kind = 0;
            break;
        }
        ok = d_postfix(c, d);
        break;
    default:
        ok = d_postfix(c, d);
        break;
    }
    c->depth--;
    return ok && !c->hard && !c->why;
}

struct DBin { int prec; IROp op; int kind; }; /* kind: 0 value, 1 compare, 2 && , 3 ||, 4 ?? */

static bool d_binop(DCtx *c, DBin *b)
{
    switch (c->s->token.val) {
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

static bool d_binary(DCtx *c, int d, int minprec)
{
    JSParseState *s = c->s;
    uint32_t t = d_temp(c, d);
    DBin b;

    if (++c->depth > 150) {
        c->depth--;
        return d_bail(c, "nesting too deep");
    }
    bool ok = d_unary(c, d);
    for (;;) {
        if (!ok)
            break;
        if (s->token.val == TOK_IDENT && !s->got_lf && minprec <= 8 && (c->fd->js_mode & JS_MODE_TYPES) &&
            (s->token.u.ident.atom == JS_ATOM_as || s->token.u.ident.atom == JS_ATOM_satisfies)) {
            bool conv = s->token.u.ident.atom == JS_ATOM_as;
            JSStaticType ty;
            if (js_parse_type(s, &ty)) { c->hard = true; ok = d_bail(c, "lexer error"); break; }
            if (conv && ty == JSStaticType::JS_TYPE_I32) {
                d_ldk_int(c, d_temp(c, d + 1), 0);
                d_setty(c, d, d_binval(c, IROp::bor_any, t, d_temp(c, d + 1), d_ty(c, d), JSStaticType::JS_TYPE_I32));
            } else if (conv && ty == JSStaticType::JS_TYPE_F64) {
                d_op(c, IROp::plus_any, t, t);
                d_setty(c, d, JSStaticType::JS_TYPE_F64);
            }
            c->lv.kind = 0; c->last_kind = 0;
            continue;
        }
        if (!d_binop(c, &b) || b.prec < minprec)
            break;
        if (c->noin_ptr && s->token.ptr == c->noin_ptr)
            break;  /* the 'in' of a for-in head */
        uint32_t oppos = (uint32_t)(s->token.ptr - s->buf_start) + 1; /* errors are reported at the operator */
        /* in "use types" code '<' may open explicit type arguments */
        if (s->token.val == '<' && (c->fd->js_mode & JS_MODE_TYPES)) {
            int r = js_is_type_call(s);
            if (r != 0) {
                if (r < 0)
                    c->hard = true;
                ok = d_bail(c, "type arguments");
                break;
            }
        }
        if (!d_next(c)) { ok = false; break; }
        if (b.kind >= 2) {
            uint32_t lend = d_label(c);
            if (b.kind == 4) {
                d_op(c, IROp::isundefnull_any, D_BT, t);
                d_jump(c, IROp::jfalse_boolean, D_BT, lend);
            } else {
                d_cond_jump(c, d, b.kind == 3, lend, false);
            }
            {
                JSStaticType tl = d_ty(c, d);
                if (!d_binary(c, d, b.prec + 1)) { ok = false; break; }
                d_setty(c, d, type_join(tl, d_ty(c, d)));
            }
            d_bind(c, lend);
        } else {
            if (!d_binary(c, d + 1, b.prec == 12 ? b.prec : b.prec + 1)) { ok = false; break; }
            c->pos = oppos;
            if (b.kind == 1) {
                d_op(c, b.op, D_BT, t, d_temp(c, d + 1));
                d_op(c, IROp::box_boolean, t, D_BT);
                d_setty(c, d, JSStaticType::JS_TYPE_NONE);
            } else {
                d_setty(c, d, d_binval(c, b.op, t, d_temp(c, d + 1), d_ty(c, d), d_ty(c, d + 1)));
            }
        }
        c->lv.kind = 0; c->last_kind = 0;
    }
    c->depth--;
    return ok && !c->hard && !c->why;
}

static bool d_cond(DCtx *c, int d)
{
    JSParseState *s = c->s;
    D_TRY(d_binary(c, d, 1));
    if (s->token.val == '?') {
        uint32_t lelse = d_label(c), lend = d_label(c);
        if (!d_next(c))
            return false;
        d_cond_jump(c, d, false, lelse);
        D_TRY(d_assign(c, d));
        {
            JSStaticType tthen = d_ty(c, d);
            D_TRY(d_expect(c, ':'));
            d_jump(c, IROp::jmp, IR_NO_REG, lend);
            d_bind(c, lelse);
            D_TRY(d_assign(c, d));
            d_setty(c, d, type_join(tthen, d_ty(c, d)));
        }
        d_bind(c, lend);
        c->lv.kind = 0; c->last_kind = 0;
    }
    return true;
}

/* the operation of a compound assignment is reported at its operator */
static JSStaticType d_binval_at(DCtx *c, uint32_t pos, IROp op, uint32_t a, uint32_t b, JSStaticType ta, JSStaticType tb)
{
    c->pos = pos;
    return d_binval(c, op, a, b, ta, tb);
}

static IROp d_compound_op(int tok)
{
    switch (tok) {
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
static DInst *d_last_getidx(DCtx *c, int d)
{
    JSCodegen *D = c->D;
    DInst *g = D->ninsts > 0 ? &D->insts[D->ninsts - 1] : NULL;
    if (g && g->kind == DK_PLAIN && g->op == (uint16_t)IROp::getidx_any && g->a == d_temp(c, d) &&
        g->b == g->a && g->c == d_temp(c, d + 1))
        return g;
    return NULL;
}

/* the read of an element that is read and then written: the key is converted once, before the read */
static DInst *d_getidx_rmw(DCtx *c, int d)
{
    JSCodegen *D = c->D;
    if (c->types && c->lv_idx == JSStaticType::JS_TYPE_I32 && D->ninsts >= 3 &&
        (c->lv_obj == JSStaticType::JS_TYPE_F64ARR || c->lv_obj == JSStaticType::JS_TYPE_I32ARR) &&
        D->insts[D->ninsts - 3].op == (uint16_t)IROp::unbox_i32 &&
        D->insts[D->ninsts - 2].op == (uint16_t)(c->lv_obj == JSStaticType::JS_TYPE_F64ARR ? IROp::getel_f64 : IROp::getel_i32) &&
        D->insts[D->ninsts - 1].op == (uint16_t)(c->lv_obj == JSStaticType::JS_TYPE_F64ARR ? IROp::box_f64 : IROp::box_i32)) {
        /* a read-modify-write goes through the generic element access */
        uint32_t t = d_temp(c, d);
        D->ninsts -= 3;
        d_op(c, IROp::getidx_any, t, t, d_temp(c, d + 1));
    }
    if (!d_last_getidx(c, d))
        return NULL;
    DInst save = D->insts[D->ninsts - 1];
    uint32_t key = d_temp(c, d + 1);
    D->ninsts--;
    d_op(c, IROp::tokey_any, key, key, d_temp(c, d));
    DInst *n = d_new(c, 0, DK_PLAIN);
    *n = save;
    c->lv.end = D->ninsts;
    return n;
}

/* jump to label if the value in the register keeps a logical assignment from storing */
static void d_logic_skip(DCtx *c, int tok, uint32_t reg, uint32_t label)
{
    if (tok == TOK_LAND_ASSIGN) {
        d_jump(c, IROp::jfalse_any, reg, label);
    } else if (tok == TOK_LOR_ASSIGN) {
        d_jump(c, IROp::jtrue_any, reg, label);
    } else {
        d_op(c, IROp::isundefnull_any, D_BT, reg);
        d_jump(c, IROp::jfalse_boolean, D_BT, label);
    }
}

static bool d_assign(DCtx *c, int d)
{
    JSParseState *s = c->s;
    uint32_t t = d_temp(c, d);
    int tok;
    bool ok;

    if (++c->depth > 150) {
        c->depth--;
        return d_bail(c, "nesting too deep");
    }
    if (s->token.val == TOK_YIELD) {
        uint32_t t1 = d_temp(c, d + 1), lnext = d_label(c);
        if (!(c->fd->func_kind & JS_FUNC_GENERATOR)) {
            c->depth--;
            return d_bail(c, "yield outside a generator");
        }
        if (!d_next(c)) { c->depth--; return false; }
        if (s->token.val != ';' && s->token.val != ')' && s->token.val != ']' &&
            s->token.val != '}' && s->token.val != ',' && s->token.val != ':' && !s->got_lf) {
            if (s->token.val == '*') {
                bool r;
                if (!d_next(c)) { c->depth--; return false; }
                r = d_yield_star(c, d);
                c->depth--;
                return r && !c->why && !c->hard;
            }
            if (!d_assign(c, d)) { c->depth--; return false; }
        } else {
            d_op(c, IROp::ld_undef, t);
        }
        if (c->fd->func_kind == JS_FUNC_ASYNC_GENERATOR) {
            d_imm(c, IROp::susp, t, IR_NO_REG, 0);
            d_op(c, IROp::recv_any, t);
        }
        d_imm(c, IROp::susp, t, IR_NO_REG, 1);
        d_op(c, IROp::recv2_any, t, t1);
        d_jump(c, IROp::jfalse_any, t1, lnext);
        ok = d_suspend_return(c, t);
        if (ok)
            d_bind(c, lnext);
        d_setty(c, d, JSStaticType::JS_TYPE_NONE);
        c->lv.kind = 0; c->last_kind = 0;
        c->depth--;
        return ok && !c->why && !c->hard;
    }
    if ((s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved && peek_token(s, FALSE) == TOK_ARROW) ||
        (s->token.val == '(' && js_parse_skip_parens_token(s, NULL, FALSE) == TOK_ARROW) ||
        (c->types && (s->token.val == '(' || s->token.val == '<') && js_is_arrow_params(s))) {
        ok = d_closure(c, d);
        c->depth--;
        return ok && !c->why && !c->hard;
    }
    if (token_is_pseudo_keyword(s, JS_ATOM_async)) {
        int nt = peek_token(s, TRUE);
        if (nt != TOK_FUNCTION && nt != '\n') {
            JSParsePos pos;
            bool arrow;
            js_parse_get_pos(s, &pos);
            if (next_token(s)) { c->hard = true; c->depth--; return d_bail(c, "lexer error"); }
            arrow = ((s->token.val == '(' || (c->types && s->token.val == '<')) && js_is_arrow_params(s)) ||
                    ((s->token.val == TOK_OF || (s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved)) && peek_token(s, TRUE) == TOK_ARROW);
            if (js_parse_seek_token(s, &pos)) { c->hard = true; c->depth--; return d_bail(c, "lexer error"); }
            if (arrow) {
                ok = d_closure(c, d);
                c->depth--;
                return ok && !c->why && !c->hard;
            }
        }
    }
    if (s->token.val == '[' || s->token.val == '{') {
        int bits;
        if (js_parse_skip_parens_token(s, &bits, FALSE) == '=') {
            /* an assignment pattern: the value stays in temp d as the result */
            int i0 = c->D->ninsts, n;
            DInst *block;
            if (!d_pat(c, d + 1, 0)) { c->depth--; return false; }
            block = d_cut(c, i0, &n);
            if (c->hard || c->why) { c->ctx->Free(block); c->depth--; return false; }
            if (!d_next(c) || !d_assign(c, d)) { c->ctx->Free(block); c->depth--; return false; }
            d_op(c, IROp::mov_any, d_temp(c, d + 1), t);
            ok = d_paste(c, block, n);
            d_setty(c, d, JSStaticType::JS_TYPE_NONE);
            c->lv.kind = 0; c->last_kind = 0;
            c->depth--;
            return ok;
        }
    }
    ok = d_cond(c, d);
    tok = s->token.val;
    uint32_t oppos = (uint32_t)(s->token.ptr - s->buf_start) + 1;
    if (ok && (tok == '=' || (tok >= TOK_MUL_ASSIGN && tok <= TOK_DOUBLE_QUESTION_MARK_ASSIGN))) {
        IROp cop = d_compound_op(tok);
        JSCodegen *D = c->D;
        uint32_t saved_sp = c->store_pos;
        c->store_pos = c->lv.kind >= 1 ? c->lv.pos : 0;
        struct SpRestore { DCtx *c; uint32_t v; ~SpRestore() { c->store_pos = v; } } sp_restore = { c, saved_sp };
        if (!d_lv_valid(c, d) && c->call_end == (uint32_t)D->ninsts &&
            (tok == '=' || tok == TOK_PLUS_ASSIGN || cop != IROp::nop)) {
            d_call_target_throw(c, t);
            ok = d_next(c) && d_assign(c, d + 1);
            d_setty(c, d, JSStaticType::JS_TYPE_NONE);
        } else if (!d_lv_valid(c, d)) {
            ok = d_bail(c, "bad assignment target");
        } else if (tok != '=' && cop == IROp::nop) {
            /* a &&= b, a ||= b and a ??= b store only if the left side does not decide */
            DInst *g = &D->insts[D->ninsts - 1];
            uint32_t lshort = d_label(c);
            if (!d_next(c)) {
                ok = false;
            } else if (c->lv.kind == 1 && has_with_scope(c->fd, (int)g->b)) {
                JSAtom atom = (JSAtom)g->imm;
                bool parenlhs = c->paren_lv_end == (uint32_t)D->ninsts;
                g->c = 3;
                d_op(c, IROp::getrefv_any, d_temp(c, d + 2), t, d_temp(c, d + 1));
                d_logic_skip(c, tok, d_temp(c, d + 2), lshort);
                ok = d_assign(c, d + 2);
                if (ok) {
                    if (!parenlhs)
                        d_name_anon(c, d + 2, atom);
                    d_op(c, IROp::putrefv_any, t, d_temp(c, d + 1), d_temp(c, d + 2));
                    d_bind(c, lshort);
                    d_op(c, IROp::mov_any, t, d_temp(c, d + 2));
                    d_setty(c, d, JSStaticType::JS_TYPE_NONE);
                }
            } else if (c->lv.kind == 1) {
                JSAtom atom = (JSAtom)g->imm;
                int scope = (int)g->b;
                bool parenlhs = c->paren_lv_end == (uint32_t)D->ninsts;
                d_logic_skip(c, tok, t, lshort);
                ok = d_assign(c, d);
                if (ok) {
                    if (!parenlhs)
                        d_name_anon(c, d, atom);
                    DInst *p = d_new(c, 0, DK_VPUT);
                    p->a = t; p->imm = (int32_t)atom; p->b = (uint32_t)scope; p->c = 0;
                    d_ns_mirror(c, atom, d + 1);
                    d_bind(c, lshort);
                    d_setty(c, d, JSStaticType::JS_TYPE_NONE);
                }
            } else if (c->lv.kind == 2) {
                uint32_t k = g->k; bool pv = g->op == (uint16_t)IROp::getpriv_any;
                g->a = d_temp(c, d + 1);
                d_logic_skip(c, tok, d_temp(c, d + 1), lshort);
                ok = d_assign(c, d + 1);
                if (ok) {
                    d_setm(c, pv, t, d_temp(c, d + 1), k);
                    d_bind(c, lshort);
                    d_op(c, IROp::mov_any, t, d_temp(c, d + 1));
                    d_setty(c, d, JSStaticType::JS_TYPE_NONE);
                }
            } else if (c->lv.kind == 3 && d_getidx_rmw(c, d)) {
                g = &D->insts[D->ninsts - 1];
                g->a = d_temp(c, d + 2);
                d_logic_skip(c, tok, d_temp(c, d + 2), lshort);
                ok = d_assign(c, d + 2);
                if (ok) {
                    d_op(c, IROp::setidx_any, t, d_temp(c, d + 1), d_temp(c, d + 2));
                    d_bind(c, lshort);
                    d_op(c, IROp::mov_any, t, d_temp(c, d + 2));
                    d_setty(c, d, JSStaticType::JS_TYPE_NONE);
                }
            } else if (c->lv.kind == 5 && g->op == (uint16_t)IROp::getsuperval_any) {
                g->a = d_temp(c, d + 3);
                d_logic_skip(c, tok, d_temp(c, d + 3), lshort);
                ok = d_assign(c, d + 3);
                if (ok) {
                    d_op(c, IROp::putsuperval_any, t);
                    d_bind(c, lshort);
                    d_op(c, IROp::mov_any, t, d_temp(c, d + 3));
                    d_setty(c, d, JSStaticType::JS_TYPE_NONE);
                }
            } else {
                ok = d_bail(c, "logical assignment to an index");
            }
        } else if (!d_next(c)) {
            ok = false;
        } else if (c->lv.kind == 1) {
            DInst *g = &D->insts[D->ninsts - 1];
            JSAtom atom = (JSAtom)g->imm;
            int scope = (int)g->b;
            JSStaticType tt = (JSStaticType)g->argc;
            bool withref = false;
            if (has_with_scope(c->fd, scope)) {
                /* the reference is resolved before the right side runs */
                bool parenlhs = c->paren_lv_end == (uint32_t)D->ninsts;
                g->c = 3;
                withref = true;
                if (tok == '=') {
                    ok = d_assign(c, d + 2);
                    if (ok && !parenlhs)
                        d_name_anon(c, d + 2, atom);
                } else {
                    d_op(c, IROp::getrefv_any, d_temp(c, d + 2), t, d_temp(c, d + 1));
                    ok = d_assign(c, d + 3);
                    if (ok)
                        d_binval_at(c, oppos, cop, d_temp(c, d + 2), d_temp(c, d + 3), JSStaticType::JS_TYPE_NONE, d_ty(c, d + 3));
                }
                if (ok) {
                    d_op(c, IROp::putrefv_any, t, d_temp(c, d + 1), d_temp(c, d + 2));
                    d_op(c, IROp::mov_any, t, d_temp(c, d + 2));
                    d_setty(c, d, JSStaticType::JS_TYPE_NONE);
                }
            } else if (tok == '=') {
                bool parenlhs = c->paren_lv_end == (uint32_t)D->ninsts;
                D->ninsts--; /* no read of the old value */
                ok = d_assign(c, d);
                if (ok && !parenlhs)
                    d_name_anon(c, d, atom);
            } else {
                ok = d_assign(c, d + 1);
                if (ok)
                    d_setty(c, d, d_binval_at(c, oppos, cop, t, d_temp(c, d + 1), d_ty(c, d), d_ty(c, d + 1)));
            }
            if (ok && !withref && tt == JSStaticType::JS_TYPE_I32)
                d_setty(c, d, JSStaticType::JS_TYPE_I32); /* the checked value of an i32 variable */
            if (ok && !withref) {
                DInst *p = d_new(c, 0, DK_VPUT);
                p->a = t; p->imm = (int32_t)atom; p->b = (uint32_t)scope; p->c = 0;
                d_ns_mirror(c, atom, d + 2);
            }
        } else if (c->lv.kind == 2) {
            DInst *g = &D->insts[D->ninsts - 1];
            uint32_t k = g->k; bool pv = g->op == (uint16_t)IROp::getpriv_any;
            if (tok == '=') {
                D->ninsts--;
                ok = d_assign(c, d + 1);
                if (ok) {
                    d_setm(c, pv, t, d_temp(c, d + 1), k);
                    d_op(c, IROp::mov_any, t, d_temp(c, d + 1));
                    d_setty(c, d, d_ty(c, d + 1));
                }
            } else {
                g->a = d_temp(c, d + 1);
                d_setty(c, d + 1, JSStaticType::JS_TYPE_NONE);
                ok = d_assign(c, d + 2);
                if (ok) {
                    d_setty(c, d + 1, d_binval_at(c, oppos, cop, d_temp(c, d + 1), d_temp(c, d + 2),
                                               d_ty(c, d + 1), d_ty(c, d + 2)));
                    d_setm(c, pv, t, d_temp(c, d + 1), k);
                    d_op(c, IROp::mov_any, t, d_temp(c, d + 1));
                    d_setty(c, d, d_ty(c, d + 1));
                }
            }
        } else if (c->lv.kind == 5) {
            DInst *g = &D->insts[D->ninsts - 1];
            if (tok == '=') {
                D->ninsts--;
                ok = d_assign(c, d + 3);
            } else {
                g->a = d_temp(c, d + 3);
                d_setty(c, d + 3, JSStaticType::JS_TYPE_NONE);
                ok = d_assign(c, d + 4);
                if (ok)
                    d_setty(c, d + 3, d_binval_at(c, oppos, cop, d_temp(c, d + 3), d_temp(c, d + 4),
                                               JSStaticType::JS_TYPE_NONE, d_ty(c, d + 4)));
            }
            if (ok) {
                d_op(c, IROp::putsuperval_any, t);
                d_op(c, IROp::mov_any, t, d_temp(c, d + 3));
                d_setty(c, d, d_ty(c, d + 3));
            }
        } else if (c->lv.kind == 3 && tok == '=') {
            JSStaticType lo = c->lv_obj, li = c->lv_idx;
            D->ninsts--;
            ok = d_assign(c, d + 2);
            if (ok) {
                JSStaticType tv = d_ty(c, d + 2);
                if (c->types && li == JSStaticType::JS_TYPE_I32 && lo == JSStaticType::JS_TYPE_F64ARR && tp_is_num(tv)) {
                    d_op(c, IROp::unbox_i32, D_TI(0), d_temp(c, d + 1));
                    d_op(c, IROp::unbox_f64, D_TF(0), d_temp(c, d + 2));
                    d_op(c, IROp::setel_f64, t, D_TI(0), D_TF(0));
                } else if (c->types && li == JSStaticType::JS_TYPE_I32 && lo == JSStaticType::JS_TYPE_I32ARR && tv == JSStaticType::JS_TYPE_I32) {
                    d_op(c, IROp::unbox_i32, D_TI(0), d_temp(c, d + 1));
                    d_op(c, IROp::unbox_i32, D_TI(1), d_temp(c, d + 2));
                    d_op(c, IROp::setel_i32, t, D_TI(0), D_TI(1));
                } else {
                    d_op(c, IROp::setidx_any, t, d_temp(c, d + 1), d_temp(c, d + 2));
                }
                d_op(c, IROp::mov_any, t, d_temp(c, d + 2));
                d_setty(c, d, d_ty(c, d + 2));
            }
        } else if (c->lv.kind == 3 && d_getidx_rmw(c, d)) {
            DInst *g = &D->insts[D->ninsts - 1];
            g->a = d_temp(c, d + 2);
            d_setty(c, d + 2, JSStaticType::JS_TYPE_NONE);
            ok = d_assign(c, d + 3);
            if (ok) {
                d_setty(c, d + 2, d_binval_at(c, oppos, cop, d_temp(c, d + 2), d_temp(c, d + 3),
                                           JSStaticType::JS_TYPE_NONE, d_ty(c, d + 3)));
                d_op(c, IROp::setidx_any, t, d_temp(c, d + 1), d_temp(c, d + 2));
                d_op(c, IROp::mov_any, t, d_temp(c, d + 2));
                d_setty(c, d, JSStaticType::JS_TYPE_NONE);
            }
        } else {
            ok = d_bail(c, "compound assignment to an index");
        }
        c->lv.kind = 0; c->last_kind = 0;
    }
    c->depth--;
    return ok && !c->hard && !c->why;
}

static bool d_expr(DCtx *c, int d)
{
    bool comma = false;
    D_TRY(d_assign(c, d));
    while (c->s->token.val == ',') {
        comma = true;
        if (!d_next(c))
            return false;
        D_TRY(d_assign(c, d));
    }
    c->expr_comma = comma;
    return true;
}

/* ---- statements ---- */

static bool d_paren_expr(DCtx *c, int d)
{
    D_TRY(d_expect(c, '('));
    D_TRY(d_expr(c, d));
    return d_expect(c, ')');
}

/* leaving a scope detaches the closures of its captured variables */
static void d_leave(DCtx *c, int scope)
{
    DInst *in = d_new(c, 0, DK_LEAVE);
    in->imm = scope;
}

static void d_pop_scope(DCtx *c, int prev)
{
    d_leave(c, c->cur_scope);
    c->cur_scope = prev;
}

static int d_push_scope(DCtx *c)
{
    int scope = c->next_scope++;
    int prev = c->cur_scope;
    c->cur_scope = scope;
    d_scope_enter(c, scope);
    return prev;
}

/* the code emitted since instruction i0 is taken out so that it can be put back after the code
   of an expression that comes later in the source but runs first */
static DInst *d_cut(DCtx *c, int i0, int *pn)
{
    int n = c->D->ninsts - i0;
    DInst *block = NULL;
    *pn = n;
    if (n > 0) {
        block = (DInst *)c->ctx->Malloc((size_t)n * sizeof(DInst));
        if (!block) {
            c->hard = true;
            d_bail(c, "out of memory");
            *pn = 0;
            return NULL;
        }
        memcpy(block, c->D->insts + i0, (size_t)n * sizeof(DInst));
        c->D->ninsts = i0;
    }
    return block;
}

static bool d_paste(DCtx *c, DInst *block, int n)
{
    for (int i = 0; i < n && !c->hard && !c->why; i++) {
        DInst *in = d_new(c, 0, DK_PLAIN);
        *in = block[i];
    }
    c->ctx->Free(block);
    c->bound_at = -1;
    c->anon_at = -1;
    return !c->hard && !c->why;
}

/* the target of a destructuring element whose value is in temp V: a variable, or a nested
   pattern, followed by an optional default value. `name` is a shorthand property name
   that was already read. */
/* in a with statement the binding of a variable target is resolved before the value is read:
   the reference goes to temps V + 1, V + 2 */
static void d_pat_preref(DCtx *c, int V, int mode, JSAtom name)
{
    JSParseState *s = c->s;
    c->preref = false;
    c->pt_kind = 0;
    if (mode != 0)
        return;
    if (name == JS_ATOM_NULL) {
        int nt;
        if (s->token.val == '[' || s->token.val == '{') {
            int after = js_parse_skip_parens_token(s, NULL, FALSE);
            if (after == ',' || after == '=' || after == '}' || after == ']')
                return;
            nt = 0;
        } else
        nt = s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved ? peek_token(s, FALSE) : 0;
        if (nt == 0 || (nt != ',' && nt != '=' && nt != '}' && nt != ']')) {
            /* a property of an object: its reference is made before the value is read */
            DInst *g;
            if (!d_postfix(c, V + 1))
                return;
            g = c->D->ninsts > 0 ? &c->D->insts[c->D->ninsts - 1] : NULL;
            if (d_lv_valid(c, V + 1) && c->lv.kind == 2 && g && g->kind == DK_PLAIN &&
                (g->op == (uint16_t)IROp::getf_any || g->op == (uint16_t)IROp::getpriv_any) &&
                g->a == d_temp(c, V + 1) && g->b == g->a) {
                c->pt_ro = V + 1;
                c->pt_kind = 2; c->pt_k = g->k; c->pt_pv = g->op == (uint16_t)IROp::getpriv_any;
                c->D->ninsts--;
            } else if (d_lv_valid(c, V + 1) && c->lv.kind == 1 && g && g->kind == DK_VGET && g->c == 0 &&
                       !has_with_scope(c->fd, (int)g->b)) {
                /* a variable in parentheses */
                c->pt_ro = V + 1;
                c->pt_kind = 1;
                c->pt_k = (uint32_t)g->imm;
                c->D->ninsts--;
            } else if (d_lv_valid(c, V + 1) && c->lv.kind == 3 && d_last_getidx(c, V + 1)) {
                c->pt_ro = V + 1;
                c->pt_kind = 3;
                c->D->ninsts--;
            } else if (d_lv_valid(c, V + 1) && c->lv.kind == 5 && g && g->kind == DK_PLAIN &&
                       g->op == (uint16_t)IROp::getsuperval_any) {
                /* super.x or super[k]: the operands stay in V + 1 .. V + 3, the value goes to V + 4 */
                c->pt_ro = V + 1;
                c->pt_kind = 4;
                c->D->ninsts--;
                d_temp(c, V + 4);
            } else {
                d_bail(c, "destructuring target");
            }
            c->lv.kind = 0; c->last_kind = 0;
            d_temp(c, V + 2);
            return;
        }
        if (!has_with_scope(c->fd, c->cur_scope))
            return;
        name = s->token.u.ident.atom;
    } else if (!has_with_scope(c->fd, c->cur_scope))
        return;
    d_atom(c, name);
    d_vget(c, d_temp(c, V + 1), name, 3);
    d_temp(c, V + 2);
    c->preref = true;
}

static bool d_pat_target(DCtx *c, int V, int mode, JSAtom name)
{
    JSParseState *s = c->s;
    if (name == JS_ATOM_NULL && !c->pt_kind && (s->token.val == '[' || s->token.val == '{')) {
        int i0 = c->D->ninsts, n;
        DInst *block;
        int after = js_parse_skip_parens_token(s, NULL, FALSE);
        if (after != ',' && after != '=' && after != '}' && after != ']')
            return d_bail(c, "destructuring target");
        D_TRY(d_pat(c, V, mode));
        block = d_cut(c, i0, &n);
        if (c->hard || c->why) { c->ctx->Free(block); return false; }
        if (s->token.val == '=') {
            uint32_t lskip = d_label(c);
            d_op(c, IROp::isundef_any, D_BT, d_temp(c, V));
            d_jump(c, IROp::jfalse_boolean, D_BT, lskip);
            if (!d_next(c) || !d_assign(c, V)) { c->ctx->Free(block); return false; }
            d_bind(c, lskip);
        }
        return d_paste(c, block, n);
    }
    if (c->pt_kind) {
        int kind = c->pt_kind;
        c->pt_kind = 0;
        if (s->token.val == '=') {
            uint32_t lhas = d_label(c);
            d_op(c, IROp::isundef_any, D_BT, d_temp(c, V));
            d_jump(c, IROp::jfalse_boolean, D_BT, lhas);
            D_TRY(d_next(c));
            int dv = kind == 4 ? V + 5 : V + 3;
            D_TRY(d_assign(c, dv));
            d_op(c, IROp::mov_any, d_temp(c, V), d_temp(c, dv));
            d_bind(c, lhas);
        }
        if (kind == 4) {
            d_op(c, IROp::mov_any, d_temp(c, c->pt_ro + 3), d_temp(c, V));
            d_op(c, IROp::putsuperval_any, d_temp(c, c->pt_ro));
            return true;
        }
        if (kind == 1) {
            d_vput(c, d_temp(c, V), (JSAtom)c->pt_k, 0);
            return true;
        }
        if (kind == 2)
            d_setm(c, c->pt_pv, d_temp(c, c->pt_ro), d_temp(c, V), c->pt_k);
        else
            d_op(c, IROp::setidx_any, d_temp(c, c->pt_ro), d_temp(c, c->pt_ro + 1), d_temp(c, V));
        return true;
    }
    if (name == JS_ATOM_NULL) {
        if (s->token.val != TOK_IDENT || s->token.u.ident.is_reserved)
            return d_bail(c, "destructuring target");
        name = s->token.u.ident.atom;
        {
            int nt = peek_token(s, FALSE);
            if (nt != ',' && nt != '=' && nt != '}' && nt != ']')
                return d_bail(c, "destructuring target");
        }
        d_atom(c, name);
        D_TRY(d_next(c));
    }
    d_note_name(c, name);
    bool withref = mode == 0 && has_with_scope(c->fd, c->cur_scope);
    if (s->token.val == '=') {
        uint32_t lhas = d_label(c);
        d_op(c, IROp::isundef_any, D_BT, d_temp(c, V));
        d_jump(c, IROp::jfalse_boolean, D_BT, lhas);
        D_TRY(d_next(c));
        D_TRY(d_assign(c, V));
        d_name_anon(c, V, name);
        d_bind(c, lhas);
    }
    if (mode == 0 && d_ns_mirror_arg(c, name) != JS_ATOM_NULL)
        return d_bail(c, "namespace destructuring");
    if (withref) {
        /* the reference is resolved here, after the value was read */
        if (!c->preref)
            d_vget(c, d_temp(c, V + 1), name, 3);
        c->preref = false;
        d_op(c, IROp::putrefv_any, d_temp(c, V + 1), d_temp(c, V + 2), d_temp(c, V));
        return true;
    }
    d_vput(c, d_temp(c, V), name, mode);
    return true;
}

/* a destructuring pattern at the current token ('[' or '{'); the value is in temp d and the
   temps above d are used. mode: 0 assigns (var and plain assignment), 1 initialises (let, const) */
static bool d_pat(DCtx *c, int d, int mode)
{
    JSParseState *s = c->s;
    if (d > 110 || c->tdepth > 12)
        return d_bail(c, "destructuring too deep");
    if (s->token.val == '{') {
        int bits = 0, X = -1, b = d + 1;
        js_parse_skip_parens_token(s, &bits, FALSE);
        if (bits & SKIP_HAS_ELLIPSIS) {
            X = d + 1; b = d + 2;
            d_op(c, IROp::new_object, d_temp(c, X));
        }
        D_TRY(d_next(c));
        d_op(c, IROp::chkcoerce_any, d_temp(c, d));
        while (s->token.val != '}') {
            JSAtom atom = JS_ATOM_NULL, shorthand = JS_ATOM_NULL;
            bool computed = false;
            if (s->token.val == TOK_ELLIPSIS) {
                JSAtom name;
                if (X < 0)
                    return d_bail(c, "object rest");
                D_TRY(d_next(c));
                if (s->token.val != TOK_IDENT || s->token.u.ident.is_reserved || peek_token(s, FALSE) != '}') {
                    /* a property of an object */
                    d_pat_preref(c, b, mode, JS_ATOM_NULL);
                    D_TRY(!c->why && !c->hard);
                    if (!c->pt_kind)
                        return d_bail(c, "rest target");
                    if (s->token.val != '}')
                        return d_bail(c, "rest must be last");
                    d_op(c, IROp::copyrest_any, d_temp(c, b), d_temp(c, d), d_temp(c, X));
                    return d_pat_target(c, b, mode, JS_ATOM_NULL) && d_expect(c, '}');
                }
                name = s->token.u.ident.atom;
                d_note_name(c, name);
                d_atom(c, name);
                D_TRY(d_next(c));
                if (s->token.val != '}')
                    return d_bail(c, "rest must be last");
                d_op(c, IROp::copyrest_any, d_temp(c, b), d_temp(c, d), d_temp(c, X));
                d_vput(c, d_temp(c, b), name, mode);
                break;
            }
            if (s->token.val == TOK_IDENT) {
                atom = d_atom(c, s->token.u.ident.atom);
                if (!s->token.u.ident.is_reserved)
                    shorthand = atom;
                D_TRY(d_next(c));
            } else if (s->token.val == TOK_STRING) {
                D_TRY(d_string_atom(c, &atom));
                D_TRY(d_next(c));
            } else if (token_is_ident(s->token.val)) {
                atom = d_atom(c, s->token.u.ident.atom); /* a keyword */
                D_TRY(d_next(c));
            } else if (s->token.val == TOK_NUMBER) {
                JSValue v = s->token.u.num.val;
                computed = true;
                if (v.tag() == JS_TAG_INT) {
                    d_ldk_int(c, d_temp(c, b), v.as_int());
                } else if (JS_TAG_IS_FLOAT64(v.tag())) {
                    int idx = cpool_add(s, v);
                    if (idx < 0) {
                        c->hard = true;
                        return d_bail(c, "out of memory");
                    }
                    d_ldk_cpool(c, d_temp(c, b), idx);
                } else if (v.tag() == JS_TAG_BIG_INT || v.tag() == JS_TAG_SHORT_BIG_INT) {
                    int idx = cpool_add(s, c->ctx->DupValue(v));
                    if (idx < 0) {
                        c->hard = true;
                        return d_bail(c, "out of memory");
                    }
                    d_ldk_cpool(c, d_temp(c, b), idx);
                } else {
                    return d_bail(c, "pattern property name");
                }
                D_TRY(d_next(c));
                d_op(c, IROp::tokey_any, d_temp(c, b), d_temp(c, b), d_temp(c, d));
            } else if (s->token.val == '[') {
                computed = true;
                D_TRY(d_next(c));
                D_TRY(d_assign(c, b));
                D_TRY(d_expect(c, ']'));
                d_op(c, IROp::tokey_any, d_temp(c, b), d_temp(c, b), d_temp(c, d));
            } else {
                return d_bail(c, "pattern property name");
            }
            if (s->token.val == ':') {
                shorthand = JS_ATOM_NULL;
                D_TRY(d_next(c));
            } else if (shorthand == JS_ATOM_NULL) {
                return d_bail(c, "pattern property");
            } else {
                d_note_name(c, shorthand);
            }
            if (computed) {
                if (X >= 0) {
                    d_op(c, IROp::ld_null_any, d_temp(c, b + 1));
                    d_op(c, IROp::defidx_any, d_temp(c, X), d_temp(c, b), d_temp(c, b + 1));
                }
                d_pat_preref(c, b, mode, shorthand);
                d_op(c, IROp::getidx_any, d_temp(c, b), d_temp(c, d), d_temp(c, b));
            } else {
                if (X >= 0) {
                    d_op(c, IROp::ld_null_any, d_temp(c, b));
                    d_k(c, IROp::deff_any, d_temp(c, X), d_temp(c, b), d_const(c, ConstKind::atom, atom));
                }
                d_pat_preref(c, b, mode, shorthand);
                d_k(c, IROp::getf_any, d_temp(c, b), d_temp(c, d), d_const(c, ConstKind::atom, atom));
            }
            D_TRY(d_pat_target(c, b, mode, shorthand));
            if (s->token.val == '}')
                break;
            D_TRY(d_expect(c, ','));
        }
        return d_expect(c, '}');
    }
    if (s->token.val == '[') {
        int I = d + 1, E = d + 3, V = d + 4;
        uint32_t lexc = d_label(c), lend = d_label(c);
        D_TRY(d_next(c));
        d_op(c, IROp::forof_start, d_temp(c, I), d_temp(c, d));
        d_temp(c, I + 1);
        d_temp(c, V + 2);
        if (c->nits >= 15) return d_bail(c, "pattern too deep");
        d_jump(c, IROp::settry, d_temp(c, E), lexc);
        c->tdepth++;
        /* a return from a generator at a yield inside the pattern closes the iterator */
        c->its[c->nits].level = c->tdepth;
        c->its[c->nits].is_async = false;
        c->its[c->nits++].reg = I;
        while (s->token.val != ']') {
            uint32_t ln = d_label(c);
            DInst *nx;
            if (s->token.val == ',') {
                nx = d_new(c, (uint16_t)IROp::forof_next, DK_PLAIN);
                nx->a = d_temp(c, V); nx->b = d_temp(c, I); nx->label = ln;
                d_bind(c, ln);
                D_TRY(d_next(c));
                continue;
            }
            if (s->token.val == TOK_ELLIPSIS) {
                uint32_t lloop = d_label(c), ldn = d_label(c);
                D_TRY(d_next(c));
                c->pt_kind = 0;
                if (mode == 0) {
                    int nt = s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved ? peek_token(s, FALSE) : 0;
                    if (nt != ']') {
                        /* the property of an object is resolved first */
                        d_pat_preref(c, V + 2, mode, JS_ATOM_NULL);
                        D_TRY(!c->why && !c->hard);
                    }
                }
                d_call(c, IROp::arrayfrom, d_temp(c, V), d_temp(c, V), IR_NO_REG, d_temp(c, V), 0);
                d_ldk_int(c, d_temp(c, V + 1), 0);
                d_bind(c, lloop);
                nx = d_new(c, (uint16_t)IROp::forof_next, DK_PLAIN);
                nx->a = d_temp(c, V + 2); nx->b = d_temp(c, I); nx->label = ldn;
                d_op(c, IROp::arrpush, d_temp(c, V), d_temp(c, V + 2));
                d_jump(c, IROp::jmp, IR_NO_REG, lloop);
                d_bind(c, ldn);
                D_TRY(d_pat_target(c, V, mode, JS_ATOM_NULL));
                if (s->token.val != ']')
                    return d_bail(c, "rest must be last");
                break;
            }
            d_pat_preref(c, V, mode, JS_ATOM_NULL);
            nx = d_new(c, (uint16_t)IROp::forof_next, DK_PLAIN);
            nx->a = d_temp(c, V); nx->b = d_temp(c, I); nx->label = ln;
            d_bind(c, ln);
            D_TRY(d_pat_target(c, V, mode, JS_ATOM_NULL));
            if (s->token.val == ']')
                break;
            D_TRY(d_expect(c, ','));
        }
        D_TRY(d_next(c));
        d_op(c, IROp::endtry, IR_NO_REG);
        c->tdepth--; c->nits--;
        d_op(c, IROp::iterclose, d_temp(c, I));
        d_jump(c, IROp::jmp, IR_NO_REG, lend);
        d_bind(c, lexc);
        d_op(c, IROp::iterclose_throw, d_temp(c, I), d_temp(c, E));
        d_bind(c, lend);
        return true;
    }
    return d_bail(c, "pattern");
}

/* var, let and const declarations; the keyword token has been consumed */
static bool d_var(DCtx *c, int tok)
{
    JSParseState *s = c->s;
    for (;;) {
        JSAtom atom;
        if (s->token.val == '[' || s->token.val == '{') {
            /* a pattern: its code is made first, as the stack path does, and runs after the value */
            int i0 = c->D->ninsts, n;
            DInst *block;
            D_TRY(d_pat(c, c->base, tok == TOK_VAR ? 0 : 1));
            block = d_cut(c, i0, &n);
            if (c->hard || c->why) { c->ctx->Free(block); return false; }
            if (s->token.val != '=') { c->ctx->Free(block); return d_bail(c, "pattern without value"); }
            if (!d_next(c) || !d_assign(c, c->base)) { c->ctx->Free(block); return false; }
            D_TRY(d_paste(c, block, n));
            if (s->token.val == ',') {
                D_TRY(d_next(c));
                continue;
            }
            break;
        }
        if (s->token.val != TOK_IDENT || s->token.u.ident.is_reserved)
            return d_bail(c, "unsupported declaration");
        atom = s->token.u.ident.atom;
        d_note_name(c, atom);
        d_atom(c, atom);
        D_TRY(d_next(c));
        if (s->token.val == '!' && c->types && !s->got_lf && peek_token(s, FALSE) == ':')
            D_TRY(d_next(c));
        if (s->token.val == ':') {
            /* the annotation was parsed by the stack path, which gave the variable its type */
            if (!c->types)
                return d_bail(c, "type annotation");
            if (js_skip_colon_type(s)) {
                c->hard = true;
                return d_bail(c, "bad type");
            }
        }
        if (s->token.val == '=') {
            uint32_t t = d_temp(c, c->base);
            if (tok == TOK_VAR && has_with_scope(c->fd, c->cur_scope)) {
                /* the binding is resolved before the value */
                d_vget(c, t, atom, 3);
                D_TRY(d_next(c));
                D_TRY(d_assign(c, c->base + 2));
                d_name_anon(c, c->base + 2, atom);
                d_op(c, IROp::putrefv_any, t, d_temp(c, c->base + 1), d_temp(c, c->base + 2));
            } else {
                D_TRY(d_next(c));
                D_TRY(d_assign(c, c->base));
                d_name_anon(c, c->base, atom);
                d_vput(c, t, atom, tok == TOK_VAR ? 0 : 1);
            }
        } else if (s->token.val == ',' || s->token.val == ';' || s->token.val == '}' || s->token.val == TOK_EOF || s->got_lf) {
            if (tok == TOK_CONST)
                return d_bail(c, "const without value");
            if (tok == TOK_LET) {
                d_op(c, IROp::ld_undef, d_temp(c, c->base));
                d_vput(c, d_temp(c, c->base), atom, 1);
            }
        } else {
            return d_bail(c, "unsupported declaration");
        }
        if (s->token.val == ',') {
            D_TRY(d_next(c));
            continue;
        }
        break;
    }
    return true;
}

static void d_set_code(DCtx *c, int F, int code)
{
    d_k(c, IROp::ldk_any, d_temp(c, F), IR_NO_REG,
        d_const(c, ConstKind::value, ir_val(IR_VAL_INT, code)));
}

/* return of the value in register t from inside a try with a finally block: the
   value is kept and the block runs first */
static bool d_redirect_return(DCtx *c, uint32_t t)
{
    DFin *f = &c->fins[c->nfins - 1];
    d_unwind(c, f->tdepth0);
    d_op(c, IROp::mov_any, d_temp(c, f->X), t);
    d_set_code(c, f->F, 2);
    d_jump(c, IROp::jmp, IR_NO_REG, f->lc);
    f->has_ret = true;
    return true;
}

/* the final return of the value in register t, once every finally block has run */
static bool d_final_return(DCtx *c, uint32_t t)
{
    if (c->fin > 0)
        return d_redirect_return(c, t);
    if (c->nits > 0 || (c->tdepth > 0 && c->fd->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR))
        d_unwind(c, 0); /* the check of the returned value must not be caught by the try blocks left */
    if (c->fd->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR) {
        /* an object is returned as is, undefined returns this, anything else is an error */
        uint32_t u = d_temp(c, (int)t + 1), lret = d_label(c);
        d_op(c, IROp::chkctorret_any, u, t);
        d_jump(c, IROp::jfalse_any, u, lret);
        d_vget(c, t, JS_ATOM_this, 0);
        c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
        d_bind(c, lret);
    }
    d_op(c, c->fd->func_kind != JS_FUNC_NORMAL ? IROp::retasync : IROp::ret_any, t);
    return true;
}

/* jump to the break or continue target of loop li, through the finally blocks left */
static bool d_emit_jump(DCtx *c, int li, bool is_break)
{
    DLoop *target = &c->loops[li];
    int kind = is_break ? 1 : 2;
    if (c->fin > target->fin) {
        DFin *f = &c->fins[c->nfins - 1];
        int k;
        for (k = 0; k < f->npend; k++)
            if (f->pend[k].kind == kind && f->pend[k].li == li)
                break;
        if (k == f->npend) {
            if (k >= 6)
                return d_bail(c, "too many jumps out of try-finally");
            f->pend[k].kind = kind; f->pend[k].li = li; f->npend++;
        }
        for (int sc = c->cur_scope; sc > f->scope; sc = c->fd->scopes[sc].parent)
            d_leave(c, sc);
        d_unwind(c, f->tdepth0);
        d_set_code(c, f->F, 3 + k);
        d_jump(c, IROp::jmp, IR_NO_REG, f->lc);
        return true;
    }
    for (int sc = c->cur_scope; sc > target->scope; sc = c->fd->scopes[sc].parent)
        d_leave(c, sc);
    d_unwind(c, is_break ? target->tdepth : target->ctdepth);
    d_jump(c, IROp::jmp, IR_NO_REG, is_break ? target->brk : target->cont);
    return true;
}

/* yield* operand: the delegation loop of the generator protocol. The iterator is in temp d
   (next method in d + 1), the received value in d + 2, the done/missing flag in d + 3 */
static bool d_suspend_return(DCtx *c, uint32_t t);
static bool d_yield_star(DCtx *c, int d)
{
    bool as = c->fd->func_kind == JS_FUNC_ASYNC_GENERATOR;
    uint32_t I = d_temp(c, d), V = d_temp(c, d + 2), R = d_temp(c, d + 3), K = d_temp(c, d + 4);
    uint32_t lloop = d_label(c), lyield = d_label(c), lnext = d_label(c), lthrow = d_label(c);
    uint32_t lret1 = d_label(c), lthrow1 = d_label(c), lthrow2 = d_label(c);
    JSAtom a_done = d_atom(c, JS_ATOM_done), a_value = d_atom(c, JS_ATOM_value);
    auto await_v = [&]() {
        if (as) {
            d_imm(c, IROp::susp, V, IR_NO_REG, 0);
            d_op(c, IROp::recv_any, V);
        }
    };
    d_temp(c, d + 1);
    if (!d_assign(c, d))
        return false;
    d_op(c, as ? IROp::forawait_start : IROp::forof_start, I, I);
    d_op(c, IROp::ld_undef, V);
    d_bind(c, lloop);
    d_op(c, IROp::iternext_any, V, I);
    await_v();
    d_op(c, IROp::chkiterobj, V);
    d_k(c, IROp::getf_any, R, V, d_const(c, ConstKind::atom, a_done));
    d_jump(c, IROp::jfalse_any, R, lyield);
    d_jump(c, IROp::jmp, IR_NO_REG, lnext);
    d_bind(c, lyield);
    if (as)
        d_k(c, IROp::getf_any, V, V, d_const(c, ConstKind::atom, a_value));
    d_imm(c, IROp::susp, V, IR_NO_REG, 2);
    d_op(c, IROp::recv2_any, V, R);
    d_jump(c, IROp::jfalse_any, R, lloop);
    d_ldk_int(c, K, 2);
    d_op(c, IROp::seq_any, D_BT, R, K);
    d_jump(c, IROp::jtrue_boolean, D_BT, lthrow);
    /* return */
    await_v();
    d_imm(c, IROp::itercall_any, V, I, 0);
    d_jump(c, IROp::jtrue_any, R, lret1);
    await_v();
    d_op(c, IROp::chkiterobj, V);
    d_k(c, IROp::getf_any, R, V, d_const(c, ConstKind::atom, a_done));
    d_jump(c, IROp::jfalse_any, R, lyield);
    d_k(c, IROp::getf_any, V, V, d_const(c, ConstKind::atom, a_value));
    d_bind(c, lret1);
    if (!d_suspend_return(c, V))
        return false;
    /* throw */
    d_bind(c, lthrow);
    d_imm(c, IROp::itercall_any, V, I, 1);
    d_jump(c, IROp::jtrue_any, R, lthrow1);
    await_v();
    d_op(c, IROp::chkiterobj, V);
    d_k(c, IROp::getf_any, R, V, d_const(c, ConstKind::atom, a_done));
    d_jump(c, IROp::jfalse_any, R, lyield);
    d_jump(c, IROp::jmp, IR_NO_REG, lnext);
    d_bind(c, lthrow1);
    d_imm(c, IROp::itercall_any, V, I, 2);
    d_jump(c, IROp::jtrue_any, R, lthrow2);
    await_v();
    d_bind(c, lthrow2);
    d_k(c, IROp::throwerr, K, IR_NO_REG,
        d_const(c, ConstKind::atom, (uint64_t)JS_ATOM_NULL | ((uint64_t)JS_THROW_ERROR_ITERATOR_THROW << 32)));
    d_bind(c, lnext);
    d_k(c, IROp::getf_any, I, V, d_const(c, ConstKind::atom, a_value));
    d_setty(c, d, JSStaticType::JS_TYPE_NONE);
    return !c->why && !c->hard;
}

/* return of the value in register t from a generator or an async function */
static bool d_suspend_return(DCtx *c, uint32_t t)
{
    if (c->fd->func_kind == JS_FUNC_ASYNC_GENERATOR) {
        d_imm(c, IROp::susp, t, IR_NO_REG, 0);
        d_op(c, IROp::recv_any, t);
    }
    return d_final_return(c, t);
}

/* return without a value: a typed function reports it at run time */
static void d_ret_void(DCtx *c)
{
    if (c->fd->func_kind != JS_FUNC_NORMAL) {
        d_op(c, IROp::ld_undef, d_temp(c, c->base));
        d_final_return(c, d_temp(c, c->base));
        return;
    }
    if (c->fd->ret_type != JSStaticType::JS_TYPE_NONE) {
        d_op(c, IROp::ld_undef, d_temp(c, c->base));
        d_check(c, d_temp(c, c->base), c->fd->ret_type);
        d_final_return(c, d_temp(c, c->base));
    } else if (c->fin > 0 || c->fd->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR) {
        d_op(c, IROp::ld_undef, d_temp(c, c->base));
        d_final_return(c, d_temp(c, c->base));
    } else {
        if (c->nits > 0)
            d_unwind(c, 0);
        d_op(c, IROp::retvoid, IR_NO_REG);
    }
}

/* at the '{' after try: does a catch or a finally clause follow the block?
   The token position is restored. */
static bool d_try_scan(DCtx *c, bool *has_catch, bool *has_finally)
{
    JSParseState *s = c->s;
    JSParsePos pos, e1, e2;
    int tok;
    bool ok = false;
    *has_catch = *has_finally = false;
    if (s->token.val != TOK_TRY)
        return false;
    js_parse_get_pos(s, &pos);
    if (next_token(s) || s->token.val != '{')
        goto done;
    tok = js_parse_skip_group(s, NULL, FALSE, &e1);
    if (tok == TOK_CATCH) {
        *has_catch = true;
        if (js_parse_seek_token(s, &e1) || next_token(s))
            goto done;
        if (s->token.val == '(') {
            if (js_parse_skip_group(s, NULL, FALSE, &e2) < 0 || js_parse_seek_token(s, &e2))
                goto done;
        }
        if (s->token.val != '{')
            goto done;
        tok = js_parse_skip_group(s, NULL, FALSE, &e2);
    }
    if (tok == TOK_FINALLY)
        *has_finally = true;
    else if (!*has_catch)
        goto done;
    ok = true;
 done:
    if (js_parse_seek_token(s, &pos))
        c->hard = true;
    return ok;
}

/* after a finally block: continue with what was pending when it was entered (code F: 0 nothing, 1 rethrow X,
   2 return X, 3 + k the pending jump k) */
static bool d_fin_epilogue(DCtx *c, DFin *fep, int X, int F, uint32_t lend)
{
    DFin &fe = *fep;
    bool ok = true;
    d_jump(c, IROp::jfalse_any, d_temp(c, F), lend);
    {
        uint32_t lret = IR_NO_LABEL, ljmp[6];
        int k;
        if (fe.has_ret) {
            lret = d_label(c);
            d_set_code(c, c->base, 2);
            d_op(c, IROp::seq_any, D_BT, d_temp(c, F), d_temp(c, c->base));
            d_jump(c, IROp::jtrue_boolean, D_BT, lret);
        }
        for (k = 0; k < fe.npend; k++) {
            ljmp[k] = d_label(c);
            d_set_code(c, c->base, 3 + k);
            d_op(c, IROp::seq_any, D_BT, d_temp(c, F), d_temp(c, c->base));
            d_jump(c, IROp::jtrue_boolean, D_BT, ljmp[k]);
        }
        d_op(c, IROp::throw_any, d_temp(c, X));
        if (fe.has_ret) {
            d_bind(c, lret);
            d_final_return(c, d_temp(c, X));
        }
        for (k = 0; k < fe.npend; k++) {
            d_bind(c, ljmp[k]);
            if (!d_emit_jump(c, fe.pend[k].li, fe.pend[k].kind == 1)) { ok = false; break; }
        }
    }
    return ok;
}

/* using declarations: the rest of the block runs in a try-finally whose finally part disposes the resources */
static bool d_using_open(DCtx *c, bool async)
{
    DUsing *u;
    if (c->nusings > 0 && c->usings[c->nusings - 1].scope == c->cur_scope) {
        if (async)
            c->usings[c->nusings - 1].async = true;
        return true;
    }
    if (c->nusings >= 4 || c->tdepth > 12 || c->base > 140 || c->nfins >= 8)
        return d_bail(c, "using too deep");
    u = &c->usings[c->nusings++];
    memset(u, 0, sizeof(*u));
    u->scope = c->cur_scope; u->savebase = c->base; u->async = async;
    u->X = c->base; u->F = c->base + 1; u->S = c->base + 2;
    c->base += 3;
    u->lfin = d_label(c); u->lc = d_label(c); u->lend = d_label(c);
    d_jump(c, IROp::settry, d_temp(c, u->X), u->lfin);
    {
        DFin *f = &c->fins[c->nfins++];
        memset(f, 0, sizeof(*f));
        f->X = u->X; f->F = u->F; f->lc = u->lc;
        f->tdepth0 = c->tdepth; f->scope = c->cur_scope;
    }
    c->tdepth++; c->fin++;
    return true;
}

/* the end of the statement list of the block with the using declarations */
static bool d_using_close(DCtx *c)
{
    DUsing u = c->usings[--c->nusings];
    JSFunctionDef *fd = c->fd;
    DFin fe;
    uint32_t lskip = d_label(c);
    d_op(c, IROp::endtry, IR_NO_REG);
    c->tdepth--; c->fin--;
    fe = c->fins[--c->nfins];
    d_set_code(c, u.F, 0);
    d_jump(c, IROp::jmp, IR_NO_REG, u.lc);
    d_bind(c, u.lfin);
    d_set_code(c, u.F, 1);
    d_bind(c, u.lc);
    /* the error state: the exception when leaving by one, else uninitialized */
    d_op(c, IROp::ld_uninit, d_temp(c, u.S));
    d_set_code(c, c->base, 1);
    d_op(c, IROp::seq_any, D_BT, d_temp(c, u.F), d_temp(c, c->base));
    d_jump(c, IROp::jfalse_boolean, D_BT, lskip);
    d_op(c, IROp::mov_any, d_temp(c, u.S), d_temp(c, u.X));
    d_bind(c, lskip);
    for (int vi = fd->scopes[u.scope].first; vi >= 0;) {
        JSVarDef *vd = &fd->vars[vi];
        if (vd->scope_level != u.scope)
            break;
        if (vd->var_kind == JSVarKindEnum::JS_VAR_USING) {
            if (u.async) {
                uint32_t R = d_temp(c, c->base), E = d_temp(c, c->base + 1);
                uint32_t lcatch = d_label(c), lnext = d_label(c);
                d_jump(c, IROp::settry, E, lcatch);
                c->tdepth++;
                DInst *in = d_new(c, 0, DK_USING);
                in->imm = vi; in->a = R; in->c = 1;
                d_imm(c, IROp::susp, R, IR_NO_REG, 0);
                d_op(c, IROp::recv_any, R);
                d_op(c, IROp::endtry, IR_NO_REG);
                c->tdepth--;
                d_jump(c, IROp::jmp, IR_NO_REG, lnext);
                d_bind(c, lcatch);
                d_op(c, IROp::usingmerge_any, d_temp(c, u.S), E);
                d_bind(c, lnext);
            } else {
                DInst *in = d_new(c, 0, DK_USING);
                in->imm = vi; in->a = d_temp(c, u.S); in->c = 0;
            }
        }
        vi = vd->scope_next;
    }
    d_op(c, IROp::usingend_any, d_temp(c, u.S));
    if (!d_fin_epilogue(c, &fe, u.X, u.F, u.lend))
        return false;
    d_bind(c, u.lend);
    c->base = u.savebase;
    return !c->why && !c->hard;
}

/* 'using a = x, b = y;' and 'await using a = x;' (the current token is the first name) */
static bool d_using_decl(DCtx *c, bool async)
{
    JSParseState *s = c->s;
    if (c->using_scope != c->cur_scope || c->cur_scope < 0)
        return d_bail(c, "using context");
    D_TRY(d_using_open(c, async));
    for (;;) {
        JSAtom name, mname;
        JSValue nv;
        uint32_t t, m;
        if (s->token.val != TOK_IDENT || s->token.u.ident.is_reserved)
            return d_bail(c, "using binding");
        name = d_atom(c, s->token.u.ident.atom);
        nv = c->ctx->AtomToString(name);
        if (JS_IsException(nv)) { c->hard = true; return d_bail(c, "out of memory"); }
        nv = JS_ConcatString(c->ctx, c->ctx->NewString(CSTR("<dispose>")), nv);
        if (JS_IsException(nv)) { c->hard = true; return d_bail(c, "out of memory"); }
        mname = c->ctx->ValueToAtom(nv);
        c->ctx->FreeValue(nv);
        if (mname == JS_ATOM_NULL) { c->hard = true; return d_bail(c, "out of memory"); }
        d_atom(c, mname);
        c->ctx->FreeAtom(mname);
        D_TRY(d_next(c));
        if (s->token.val == ':') {
            if (!c->types || js_skip_colon_type(s)) { c->hard = true; return d_bail(c, "bad type"); }
        }
        if (s->token.val != '=')
            return d_bail(c, "using initializer");
        t = d_temp(c, c->base); m = d_temp(c, c->base + 1);
        D_TRY(d_next(c));
        D_TRY(d_assign(c, c->base));
        d_name_anon(c, c->base, name);
        d_imm(c, IROp::usingchk_any, m, t, async ? 1 : 0);
        d_vput(c, m, mname, 1);
        d_vput(c, t, name, 1);
        if (s->token.val != ',')
            break;
        D_TRY(d_next(c));
    }
    return d_semi(c);
}

static bool d_block_rest(DCtx *c)
{
    /* the current token is after '{' */
    JSParseState *s = c->s;
    if (s->token.val != '}') {
        int prev = d_push_scope(c);
        int saved_us = c->using_scope;
        c->using_scope = c->cur_scope;
        while (s->token.val != '}') {
            if (s->token.val == TOK_EOF)
                return d_bail(c, "unterminated block");
            D_TRY(d_stmt(c));
        }
        if (c->nusings > 0 && c->usings[c->nusings - 1].scope == c->cur_scope)
            D_TRY(d_using_close(c));
        c->using_scope = saved_us;
        d_pop_scope(c, prev);
    }
    return d_next(c);
}

/* a class statement: constructor, methods, getters and setters, static members and extends.
   Fields, private names, static blocks and decorators leave the function to the stack path. */
static bool d_class_next_is_name(DCtx *c)
{
    int nt = peek_token(c->s, FALSE);
    return nt == '(' || nt == ';' || nt == '}' || nt == '=' || nt == ':' || nt == '?' || nt == '!' || nt == '<';
}

/* the next hidden variable the stack parser defined for a decorator */
static JSAtom d_hid(DCtx *c)
{
    if (c->hid_next >= c->fd->hid_count) {
        d_bail(c, "decorator variable");
        return JS_ATOM_NULL;
    }
    return d_atom(c, c->fd->hid[c->hid_next++]);
}

/* '@expr' lists: each expression is kept in a hidden constant, d is a free temporary */
static bool d_decorators(DCtx *c, int d, JSAtom *list, int *n)
{
    JSParseState *s = c->s;
    while (s->token.val == '@') {
        JSAtom a;
        if (!c->types || *n >= 8)
            return d_bail(c, "decorator");
        D_TRY(d_next(c));
        c->dec_expr = true;
        D_TRY(d_postfix(c, d));
        c->lv.kind = 0; c->last_kind = 0;
        a = d_hid(c);
        if (a == JS_ATOM_NULL)
            return false;
        d_vput(c, d_temp(c, d), a, 1);
        list[(*n)++] = a;
    }
    return true;
}

static void d_dec_helper(DCtx *c, uint32_t dst, JSCFunction *fn, int nargs)
{
    JSValue f = c->ctx->NewCFunction2(fn, CSTR(""), nargs, JS_CFUNC_generic, 0);
    int idx = JS_IsException(f) ? -1 : cpool_add(c->s, f);
    if (idx < 0) {
        c->hard = true;
        d_bail(c, "out of memory");
        return;
    }
    d_ldk_cpool(c, dst, idx);
}

static void d_dec_str(DCtx *c, uint32_t dst, const char *str)
{
    JSAtom a = c->ctx->NewAtomLen(str, strlen(str));
    if (a == JS_ATOM_NULL) {
        c->hard = true;
        d_bail(c, "out of memory");
        return;
    }
    d_atom(c, a);
    d_k(c, IROp::ldk_any, dst, IR_NO_REG, d_const(c, ConstKind::value, ir_val(IR_VAL_ATOM, (uint32_t)a)));
    c->ctx->FreeAtom(a);
}

/* the context object given to a decorator, in register dst (d + 1 .. d + 3 are scratch) */
static void d_dec_context(DCtx *c, int d, uint32_t dst, const char *kind, JSAtom name, bool is_static, int name_reg = -1)
{
    char nbuf[8];
    bool has_name = name != JS_ATOM_NULL && JS_AtomGetStr(c->ctx, nbuf, sizeof(nbuf), name)[0] != '#';
    uint32_t h = d_temp(c, d), a0 = d_temp(c, d + 1), a1 = d_temp(c, d + 2), a2 = d_temp(c, d + 3);
    d_dec_helper(c, h, js_dec_context, 3);
    d_dec_str(c, a0, kind);
    if (name_reg >= 0)
        d_op(c, IROp::mov_any, a1, d_temp(c, name_reg)); /* a computed name */
    else if (has_name)
        d_k(c, IROp::ldk_any, a1, IR_NO_REG, d_const(c, ConstKind::value, ir_val(IR_VAL_ATOM, (uint32_t)name)));
    else
        d_op(c, IROp::ld_undef, a1);
    d_ldk_bool(c, a2, is_static);
    d_call(c, IROp::call, dst, h, IR_NO_REG, a0, 3);
}

/* the value in register v goes through the decorators, last one first: a decorator returning undefined
   or null keeps the value. d .. d + 5 are scratch temporaries. */
static bool d_dec_apply(DCtx *c, int d, uint32_t v, JSAtom *list, int n, const char *kind, JSAtom name, bool is_static,
                        int *pncx = NULL, int name_reg = -1)
{
    bool is_class = strcmp(kind, "class") == 0;
    int ncx = 0;
    for (int i = n - 1; i >= 0; i--) {
        uint32_t t0 = d_temp(c, d), t1 = d_temp(c, d + 1), t2 = d_temp(c, d + 2);
        uint32_t lkeep = d_label(c);
        JSAtom cx = JS_ATOM_NULL;
        d_vget(c, t0, list[i], 0);
        c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
        d_op(c, IROp::mov_any, t1, v);
        d_dec_context(c, d + 2, t2, kind, name, is_static, name_reg);
        cx = d_hid(c);
        if (cx == JS_ATOM_NULL)
            return false;
        d_vput(c, t2, cx, 1);
        d_call(c, IROp::call, t0, t0, IR_NO_REG, t1, 2);
        d_op(c, IROp::isundefnull_any, D_BT, t0);
        d_jump(c, IROp::jtrue_boolean, D_BT, lkeep);
        d_op(c, IROp::mov_any, v, t0);
        d_bind(c, lkeep);
        if (!is_class) {
            ncx++; /* a member: the fields function runs the initializers */
        } else if (cx != JS_ATOM_NULL) {
            d_dec_helper(c, t0, js_dec_run_inits, 2);
            d_vget(c, t1, cx, 0);
            c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
            d_op(c, IROp::mov_any, t2, v);
            d_call(c, IROp::call, v, t0, IR_NO_REG, t1, 2);
        }
        for (int k = d; k < d + 7; k++)
            d_setty(c, k, JSStaticType::JS_TYPE_NONE);
    }
    if (pncx)
        *pncx = ncx;
    return !c->why && !c->hard;
}

/* after the decorators of a member: the marks of the initializers they may add, and the fields function that
   the parser created for them */
static bool d_dec_member_marks(DCtx *c, int ncx, JSFunctionDef **slot)
{
    for (int k = 0; k < ncx; k++) {
        if (c->field_next >= c->fd->field_mark_count || !c->fd->field_marks[c->field_next].is_dec_init)
            return d_bail(c, "decorator initializer");
        c->field_next++;
    }
    if (ncx > 0 && !*slot) {
        JSFunctionDef *fch = d_take_child(c);
        if (!fch || fch->parent_cpool_idx < 0 || fch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_METHOD ||
            fch->func_name != JS_ATOM_NULL)
            return d_bail(c, "fields function");
        *slot = fch;
    }
    return true;
}

static bool d_class_body(DCtx *c, int d, bool is_expr)
{
    JSParseState *s = c->s;
    JSContext *ctx = c->ctx;
    int prev0, prev1, ctor_inst = -1, defclass_inst;
    JSAtom cname = JS_ATOM_NULL;
    uint32_t flags = 0;
    bool have_ctor = false;
    JSFunctionDef *finit[2] = { NULL, NULL };
    bool brand[2] = { false, false };
    uint32_t dd = d_temp(c, d), dp = d_temp(c, d + 1);
    JSAtom cdec[8], mdec[8];
    int ncdec = c->ncdec, nmdec = 0;

    for (int i = 0; i < ncdec; i++)
        cdec[i] = c->cdec[i];
    c->ncdec = 0;
    if (d > 140 || c->nfins >= 8)
        return d_bail(c, "class too deep");
    D_TRY(d_next(c));
    if (s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved) {
        cname = d_atom(c, s->token.u.ident.atom);
        D_TRY(d_next(c));
    } else if (s->token.val == TOK_IDENT) {
        return d_bail(c, "class name");
    }
    if (c->types && s->token.val == '<' && js_skip_type_params(s)) { c->hard = true; return d_bail(c, "lexer error"); }
    prev0 = d_push_scope(c);
    if (s->token.val == TOK_EXTENDS) {
        flags = JS_DEFINE_CLASS_HAS_HERITAGE;
        D_TRY(d_next(c));
        D_TRY(d_postfix(c, d));
        if (c->types && s->token.val == '<' && !s->got_lf && js_skip_type_args(s, 0)) { c->hard = true; return d_bail(c, "lexer error"); }
        c->lv.kind = 0; c->last_kind = 0;
    } else {
        d_op(c, IROp::ld_undef, dd);
    }
    if (c->types && (s->token.val == TOK_IMPLEMENTS ||
                     (s->token.val == TOK_IDENT && s->token.u.ident.atom == JS_ATOM_implements))) {
        /* the interfaces are erased */
        JSStaticType it;
        D_TRY(d_next(c));
        for (;;) {
            if (js_parse_type_primary(s, &it, 0)) { c->hard = true; return d_bail(c, "lexer error"); }
            if (s->token.val != ',')
                break;
            D_TRY(d_next(c));
        }
    }
    D_TRY(d_expect(c, '{'));
    prev1 = d_push_scope(c);
    d_ldk_cpool(c, dp, 0);
    ctor_inst = c->D->ninsts - 1;
    d_k(c, IROp::defclass_any, d_temp(c, d + 2), IR_NO_REG,
        d_const(c, ConstKind::atom, (uint64_t)d_atom(c, cname != JS_ATOM_NULL ? cname : is_expr ? JS_ATOM_empty_string : JS_ATOM_default) | ((uint64_t)flags << 32)));
    defclass_inst = c->D->ninsts - 1;
    for (int i = d; i < d + 3; i++)
        d_setty(c, i, JSStaticType::JS_TYPE_NONE);

    while (s->token.val != '}') {
        bool is_static = false, computed = false, is_star = false, is_async = false, is_priv = false, is_acc = false;
        int kind = 0, mflags = 0;
        JSAtom key = JS_ATOM_NULL;
        JSFunctionDef *ch = NULL;
        const uint8_t *start;
        uint32_t T = d_temp(c, d + 2);

        if (s->token.val == TOK_EOF)
            return d_bail(c, "unexpected end");
        if (s->token.val == ';') {
            D_TRY(d_next(c));
            continue;
        }
        nmdec = 0;
        if (s->token.val == '@')
            D_TRY(d_decorators(c, d + 3, mdec, &nmdec));
        if (c->types && js_skip_member_modifiers(s, &mflags)) { c->hard = true; return d_bail(c, "lexer error"); }
        if (c->types && s->token.val == '[') {
            int r = js_is_index_signature(s);
            if (r < 0) { c->hard = true; return d_bail(c, "lexer error"); }
            if (r) {
                /* index signature: erased */
                JSStaticType ist;
                if (js_skip_type_group(s, 0) || s->token.val != ':' || js_parse_type(s, &ist) || js_parse_expect_semi(s)) {
                    c->hard = true;
                    return d_bail(c, "lexer error");
                }
                continue;
            }
        }
        if (s->token.val == TOK_STATIC && !d_class_next_is_name(c)) {
            is_static = true;
            D_TRY(d_next(c));
            if (s->token.val == '{') {
                /* the block is a function of the static fields function: skip it */
                JSFunctionDef::JSFieldMark *fm;
                JSParsePos pos;
                if (c->field_next >= c->fd->field_mark_count ||
                    c->fd->field_marks[c->field_next].start != s->token.ptr)
                    return d_bail(c, "static block");
                fm = &c->fd->field_marks[c->field_next++];
                if (!finit[1]) {
                    JSFunctionDef *sf = d_take_child(c);
                    if (!sf || sf->parent_cpool_idx < 0 || sf->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_METHOD ||
                        sf->func_name != JS_ATOM_NULL)
                        return d_bail(c, "fields function");
                    finit[1] = sf;
                }
                pos.ptr = fm->end; pos.got_lf = fm->end_got_lf;
                if (js_parse_seek_token(s, &pos)) {
                    c->hard = true;
                    return d_bail(c, "lexer error");
                }
                continue;
            }
            if (c->types && js_skip_member_modifiers(s, &mflags)) { c->hard = true; return d_bail(c, "lexer error"); }
        }
        if (c->types && !(mflags & CM_DECLARE) && s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved &&
            s->token.u.ident.atom == JS_ATOM_accessor) {
            int nt = peek_token(s, TRUE);
            if (!(nt == ';' || nt == '}' || nt == '(' || nt == '=' || nt == ':' || nt == '?' || nt == '!' ||
                  nt == '<' || nt == '\n' || nt == '[' || nt == 0)) {
                /* auto-accessor: a getter and a setter on the class, then the private storage as a field */
                JSAtom akey;
                is_acc = true;
                D_TRY(d_next(c));
                if (!token_is_ident(s->token.val))
                    return d_bail(c, "accessor member");
                akey = d_atom(c, s->token.u.ident.atom);
                if (nmdec) {
                    /* decorated: the getter and setter go through the decorators, then get defined */
                    uint32_t g = d_temp(c, d + 6), st = d_temp(c, d + 7), obj = d_temp(c, d + 10);
                    for (int k = 1; k <= 2; k++) {
                        JSFunctionDef *af = d_take_child(c);
                        if (!af || af->parent_cpool_idx < 0)
                            return d_bail(c, "accessor function");
                        d_k(c, IROp::closure, k == 1 ? g : st, IR_NO_REG,
                            d_const(c, ConstKind::func, (uint64_t)af->parent_cpool_idx));
                    }
                    d_dec_helper(c, d_temp(c, d + 5), js_dec_acc_obj, 2);
                    d_call(c, IROp::call, obj, d_temp(c, d + 5), IR_NO_REG, g, 2);
                    for (int k = nmdec - 1; k >= 0; k--) {
                        JSAtom v = d_hid(c), cxv = d_hid(c);
                        uint32_t r0 = d_temp(c, d + 3), r1 = d_temp(c, d + 4), r2 = d_temp(c, d + 5);
                        if (v == JS_ATOM_NULL || cxv == JS_ATOM_NULL)
                            return false;
                        d_vget(c, r0, mdec[k], 0);
                        c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
                        d_dec_helper(c, r1, js_dec_acc_obj, 1);
                        d_op(c, IROp::mov_any, r2, obj);
                        d_call(c, IROp::call, r1, r1, IR_NO_REG, r2, 1); /* a fresh copy for this decorator */
                        d_dec_context(c, d + 5, r2, "accessor", akey, is_static);
                        d_vput(c, r2, cxv, 1);
                        d_call(c, IROp::call, r0, r0, IR_NO_REG, r1, 2);
                        d_dec_helper(c, d_temp(c, d + 6), js_dec_acc_merge, 2);
                        d_op(c, IROp::mov_any, d_temp(c, d + 7), obj);
                        d_op(c, IROp::mov_any, d_temp(c, d + 8), r0);
                        d_call(c, IROp::call, r0, d_temp(c, d + 6), IR_NO_REG, d_temp(c, d + 7), 2);
                        d_vput(c, r0, v, 1);
                    }
                    d_dec_helper(c, d_temp(c, d + 5), js_dec_acc_define, 3);
                    d_op(c, IROp::mov_any, d_temp(c, d + 6), is_static ? dd : dp);
                    d_k(c, IROp::ldk_any, d_temp(c, d + 7), IR_NO_REG,
                        d_const(c, ConstKind::value, ir_val(IR_VAL_ATOM, (uint32_t)akey)));
                    d_op(c, IROp::mov_any, d_temp(c, d + 8), obj);
                    d_call(c, IROp::call, d_temp(c, d + 5), d_temp(c, d + 5), IR_NO_REG, d_temp(c, d + 6), 3);
                    for (int i = d + 2; i < d + 11; i++)
                        d_setty(c, i, JSStaticType::JS_TYPE_NONE);
                }
                for (int k = 1; k <= 2 && !nmdec; k++) {
                    JSFunctionDef *af = d_take_child(c);
                    if (!af || af->parent_cpool_idx < 0)
                        return d_bail(c, "accessor function");
                    d_op(c, IROp::mov_any, T, is_static ? dd : dp);
                    d_k(c, IROp::closure, d_temp(c, d + 3), IR_NO_REG,
                        d_const(c, ConstKind::func, (uint64_t)af->parent_cpool_idx));
                    d_k(c, IROp::defmethod_any, d_temp(c, d + 4), IR_NO_REG,
                        d_const(c, ConstKind::atom, (uint64_t)akey | ((uint64_t)k << 32)));
                }
                for (int i = d + 2; i < d + 6; i++)
                    d_setty(c, i, JSStaticType::JS_TYPE_NONE);
            }
        }
        start = s->token.ptr;
        if (c->field_next < c->fd->field_mark_count && c->fd->field_marks[c->field_next].start == start) {
            /* a field: its initializer is compiled in the fields function of the class */
            JSFunctionDef::JSFieldMark *fm = &c->fd->field_marks[c->field_next++];
            JSParsePos pos;
            if (s->token.val == '[') {
                D_TRY(d_next(c));
                D_TRY(d_assign(c, d + 3));
                if (s->token.val != ']')
                    return d_bail(c, "bad computed key");
                if (fm->var_name == JS_ATOM_NULL)
                    return d_bail(c, "computed field name");
                d_op(c, IROp::topkey_any, d_temp(c, d + 3), d_temp(c, d + 3));
                d_vput(c, d_temp(c, d + 3), fm->var_name, 1);
                d_setty(c, d + 3, JSStaticType::JS_TYPE_NONE);
            } else if (is_acc) {
                JSAtom pn;
                if (fm->name == JS_ATOM_NULL || !fm->is_private)
                    return d_bail(c, "accessor storage");
                pn = d_atom(c, fm->name);
                d_k(c, IROp::privsym_any, d_temp(c, d + 3), IR_NO_REG, d_const(c, ConstKind::atom, (uint64_t)pn));
                d_vput(c, d_temp(c, d + 3), pn, 1);
                d_setty(c, d + 3, JSStaticType::JS_TYPE_NONE);
            } else if (s->token.val == TOK_PRIVATE_NAME) {
                JSAtom pn = d_atom(c, s->token.u.ident.atom);
                d_k(c, IROp::privsym_any, d_temp(c, d + 3), IR_NO_REG, d_const(c, ConstKind::atom, (uint64_t)pn));
                d_vput(c, d_temp(c, d + 3), pn, 1);
                d_setty(c, d + 3, JSStaticType::JS_TYPE_NONE);
            } else if (!(token_is_ident(s->token.val) || s->token.val == TOK_STRING || s->token.val == TOK_NUMBER)) {
                return d_bail(c, "unsupported member");
            }
            if (nmdec && !is_acc) {
                /* the decorators run now, last first; the functions they return transform the initial value */
                if (!fm->has_dec || fm->fdec_count != nmdec)
                    return d_bail(c, "field decorator");
                if (fm->name == JS_ATOM_NULL) {
                    d_vget(c, d_temp(c, d + 9), fm->var_name, 0); /* the computed name */
                    c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
                }
                for (int k = nmdec - 1; k >= 0; k--) {
                    JSAtom v = d_hid(c);
                    uint32_t r0 = d_temp(c, d + 3), r1 = d_temp(c, d + 4), r2 = d_temp(c, d + 5);
                    if (v == JS_ATOM_NULL)
                        return false;
                    d_vget(c, r0, mdec[k], 0);
                    c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
                    d_op(c, IROp::ld_undef, r1);
                    d_dec_context(c, d + 5, r2, "field", fm->name, is_static, fm->name == JS_ATOM_NULL ? d + 9 : -1);
                    {
                        JSAtom cxv = d_hid(c);
                        if (cxv == JS_ATOM_NULL)
                            return false;
                        d_vput(c, r2, cxv, 1);
                    }
                    d_call(c, IROp::call, r0, r0, IR_NO_REG, r1, 2);
                    d_vput(c, r0, v, 1);
                }
                for (int k = d + 2; k < d + 9; k++)
                    d_setty(c, k, JSStaticType::JS_TYPE_NONE);
            }
            if (!finit[is_static ? 1 : 0]) {
                ch = d_take_child(c);
                if (!ch || ch->parent_cpool_idx < 0 || ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_METHOD ||
                    ch->func_name != JS_ATOM_NULL)
                    return d_bail(c, "fields function");
                finit[is_static ? 1 : 0] = ch;
            }
            for (int k = 0; k < nmdec; k++) {
                /* the initializers added by the decorators of the field */
                if (c->field_next >= c->fd->field_mark_count || !c->fd->field_marks[c->field_next].is_dec_init)
                    return d_bail(c, "decorator initializer");
                c->field_next++;
            }
            pos.ptr = fm->end; pos.got_lf = fm->end_got_lf;
            if (js_parse_seek_token(s, &pos)) {
                c->hard = true;
                return d_bail(c, "lexer error");
            }
            continue;
        }
        if (s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved && s->token.u.ident.atom == JS_ATOM_async &&
            !d_class_next_is_name(c)) {
            is_async = true;
            D_TRY(d_next(c));
            if (s->got_lf)
                return d_bail(c, "async line break");
        }
        if (s->token.val == '*') {
            is_star = true;
            D_TRY(d_next(c));
        }
        if (!is_async && !is_star && s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved &&
            (s->token.u.ident.atom == JS_ATOM_get || s->token.u.ident.atom == JS_ATOM_set) &&
            !d_class_next_is_name(c)) {
            kind = s->token.u.ident.atom == JS_ATOM_get ? 1 : 2;
            D_TRY(d_next(c));
            if (s->got_lf)
                return d_bail(c, "accessor line break");
        }
        if (token_is_ident(s->token.val)) {
            key = d_atom(c, s->token.u.ident.atom);
            D_TRY(d_next(c));
        } else if (s->token.val == TOK_STRING) {
            if (!d_string_atom(c, &key))
                return false;
            D_TRY(d_next(c));
        } else if (s->token.val == TOK_PRIVATE_NAME) {
            is_priv = true;
            key = d_atom(c, s->token.u.ident.atom);
            D_TRY(d_next(c));
        } else if (s->token.val == '[') {
            computed = true;
            d_op(c, IROp::mov_any, T, is_static ? dd : dp);
            D_TRY(d_next(c));
            D_TRY(d_assign(c, d + 3));
            if (s->token.val != ']')
                return d_bail(c, "bad computed key");
            D_TRY(d_next(c));
        } else if (s->token.val == TOK_NUMBER) {
            /* a numeric name is a computed key with a constant value */
            JSValue v = s->token.u.num.val;
            computed = true;
            d_op(c, IROp::mov_any, T, is_static ? dd : dp);
            if (v.tag() == JS_TAG_INT) {
                d_ldk_int(c, d_temp(c, d + 3), v.as_int());
            } else if (JS_TAG_IS_FLOAT64(v.tag())) {
                int idx = cpool_add(s, v);
                if (idx < 0) {
                    c->hard = true;
                    return d_bail(c, "out of memory");
                }
                d_ldk_cpool(c, d_temp(c, d + 3), idx);
            } else if (v.tag() == JS_TAG_BIG_INT || v.tag() == JS_TAG_SHORT_BIG_INT) {
                int idx = cpool_add(s, c->ctx->DupValue(v));
                if (idx < 0) {
                    c->hard = true;
                    return d_bail(c, "out of memory");
                }
                d_ldk_cpool(c, d_temp(c, d + 3), idx);
            } else {
                return d_bail(c, "unsupported member");
            }
            D_TRY(d_next(c));
        } else {
            return d_bail(c, "unsupported member");
        }
        if (c->types && s->token.val != '(' && s->token.val != '<' && (mflags & (CM_DECLARE | CM_ABSTRACT)) && key != JS_ATOM_NULL) {
            /* declared or abstract field: no code */
            JSStaticType ft;
            if (s->token.val == '?' || s->token.val == '!')
                D_TRY(d_next(c));
            if (s->token.val == ':' && js_parse_type(s, &ft)) { c->hard = true; return d_bail(c, "lexer error"); }
            D_TRY(d_semi(c));
            continue;
        }
        if (c->types && s->token.val == '?' && key != JS_ATOM_NULL) {
            int nt = peek_token(s, FALSE);
            if (nt == '(' || nt == '<')
                D_TRY(d_next(c)); /* an optional method */
        }
        if (s->token.val != '(' && !(c->types && s->token.val == '<'))
            return d_bail(c, "field");
        if (c->types && (s->token.val == '(' || s->token.val == '<')) {
            int r = js_signature_without_body(s);
            if (r < 0) { c->hard = true; return d_bail(c, "lexer error"); }
            if (r) {
                /* overload, abstract or ambient method signature: erased */
                JSStaticType st;
                if ((s->token.val == '<' && js_skip_type_params(s)) || js_skip_type_group(s, 0) ||
                    (s->token.val == ':' && js_parse_type(s, &st))) { c->hard = true; return d_bail(c, "lexer error"); }
                D_TRY(d_semi(c));
                continue;
            }
        }
        ch = d_take_child(c);
        if (!ch || ch->parent_cpool_idx < 0)
            return d_bail(c, "missing function");
        if (ch->source_pos != (uint32_t)(start - s->get_line_col_cache.buf_start))
            return d_bail(c, "member position");
        if (!computed && key == JS_ATOM_constructor && !is_static) {
            if (is_star || is_async || kind || have_ctor ||
                (ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR &&
                 ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR))
                return d_bail(c, "constructor");
            have_ctor = true;
            c->D->consts[c->D->insts[ctor_inst].k].payload = ir_val(IR_VAL_CPOOL, (uint32_t)ch->parent_cpool_idx);
            D_TRY(d_skip_child(c, ch));
            continue;
        }
        if (ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_METHOD &&
            ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_GETTER &&
            ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_SETTER)
            return d_bail(c, "unsupported function kind");
        if (is_priv) {
            JSAtom var = key;
            uint32_t F = d_temp(c, d + 3);
            if (kind == 2) {
                JSAtom sn = get_private_setter_name(ctx, key);
                if (sn == JS_ATOM_NULL) {
                    c->hard = true;
                    return d_bail(c, "out of memory");
                }
                var = d_atom(c, sn);
                ctx->FreeAtom(sn);
            }
            d_k(c, IROp::closure, F, IR_NO_REG, d_const(c, ConstKind::func, (uint64_t)ch->parent_cpool_idx));
            d_op(c, IROp::sethome_any, F, is_static ? dd : dp);
            if (nmdec) {
                int ncx = 0;
                uint32_t Fh = d_temp(c, d + 10), Fo = d_temp(c, d + 11), Fa = d_temp(c, d + 12);
                d_op(c, IROp::mov_any, Fo, F);
                D_TRY(d_dec_apply(c, d + 4, F, mdec, nmdec, kind == 1 ? "getter" : kind == 2 ? "setter" : "method", key, is_static, &ncx));
                d_dec_helper(c, Fh, js_dec_rehome, 2);
                d_op(c, IROp::mov_any, Fa, F);
                d_call(c, IROp::call, F, Fh, IR_NO_REG, Fo, 2);
                for (int k = d + 10; k < d + 13; k++)
                    d_setty(c, k, JSStaticType::JS_TYPE_NONE);
                D_TRY(d_dec_member_marks(c, ncx, &finit[is_static ? 1 : 0]));
            }
            if (kind == 0)
                d_k(c, IROp::setname_any, F, IR_NO_REG, d_const(c, ConstKind::atom, (uint64_t)key));
            d_vput(c, F, var, 1);
            brand[is_static ? 1 : 0] = true;
            d_setty(c, d + 3, JSStaticType::JS_TYPE_NONE);
        } else if (computed) {
            d_k(c, IROp::closure, d_temp(c, d + 4), IR_NO_REG, d_const(c, ConstKind::func, (uint64_t)ch->parent_cpool_idx));
            if (nmdec) {
                int ncx = 0;
                D_TRY(d_dec_apply(c, d + 6, d_temp(c, d + 4), mdec, nmdec, kind == 1 ? "getter" : kind == 2 ? "setter" : "method",
                                  JS_ATOM_NULL, is_static, &ncx, d + 3));
                D_TRY(d_dec_member_marks(c, ncx, &finit[is_static ? 1 : 0]));
            }
            d_k(c, IROp::defmethod_any, d_temp(c, d + 5), IR_NO_REG,
                d_const(c, ConstKind::atom, ((uint64_t)(kind | 256)) << 32));
        } else {
            d_op(c, IROp::mov_any, T, is_static ? dd : dp);
            d_k(c, IROp::closure, d_temp(c, d + 3), IR_NO_REG, d_const(c, ConstKind::func, (uint64_t)ch->parent_cpool_idx));
            if (nmdec) {
                int ncx = 0;
                D_TRY(d_dec_apply(c, d + 4, d_temp(c, d + 3), mdec, nmdec, kind == 1 ? "getter" : kind == 2 ? "setter" : "method", key, is_static, &ncx));
                D_TRY(d_dec_member_marks(c, ncx, &finit[is_static ? 1 : 0]));
            }
            d_k(c, IROp::defmethod_any, d_temp(c, d + 4), IR_NO_REG,
                d_const(c, ConstKind::atom, (uint64_t)key | ((uint64_t)kind << 32)));
        }
        for (int i = d + 2; i < d + 6; i++)
            d_setty(c, i, JSStaticType::JS_TYPE_NONE);
        D_TRY(d_skip_child(c, ch));
    }
    if (!have_ctor) {
        JSFunctionDef *ch = d_take_child(c);
        if (!ch || ch->parent_cpool_idx < 0 ||
            (ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR &&
             ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR))
            return d_bail(c, "default constructor");
        c->D->consts[c->D->insts[ctor_inst].k].payload = ir_val(IR_VAL_CPOOL, (uint32_t)ch->parent_cpool_idx);
    }
    if (brand[0] && !finit[0]) {
        /* the brand is added to each instance by the fields function */
        JSFunctionDef *ch = d_take_child(c);
        if (!ch || ch->parent_cpool_idx < 0 || ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_METHOD ||
            ch->func_name != JS_ATOM_NULL)
            return d_bail(c, "fields function");
        finit[0] = ch;
    }
    D_TRY(d_next(c));
    if (brand[0]) {
        d_op(c, IROp::ld_null_any, d_temp(c, d + 2));
        d_op(c, IROp::addbrand_any, d_temp(c, d + 2), dp);
    }
    if (finit[0]) {
        d_k(c, IROp::closure, d_temp(c, d + 2), IR_NO_REG,
            d_const(c, ConstKind::func, (uint64_t)finit[0]->parent_cpool_idx));
        d_op(c, IROp::sethome_any, d_temp(c, d + 2), dp);
    } else {
        d_op(c, IROp::ld_undef, d_temp(c, d + 2));
    }
    d_vput(c, d_temp(c, d + 2), JS_ATOM_class_fields_init, 1);
    if (brand[1])
        d_op(c, IROp::addbrand_any, dd, dd);
    if (cname != JS_ATOM_NULL)
        d_vput(c, dd, cname, 1);
    if (finit[1]) {
        /* the static fields are defined by calling their function on the class */
        d_op(c, IROp::mov_any, d_temp(c, d + 2), dd);
        d_k(c, IROp::closure, d_temp(c, d + 3), IR_NO_REG,
            d_const(c, ConstKind::func, (uint64_t)finit[1]->parent_cpool_idx));
        d_op(c, IROp::sethome_any, d_temp(c, d + 3), dd);
        d_call(c, IROp::callm, d_temp(c, d + 2), d_temp(c, d + 3), d_temp(c, d + 2), d_temp(c, d + 4), 0);
        d_setty(c, d + 3, JSStaticType::JS_TYPE_NONE);
    }
    d_pop_scope(c, prev1);
    d_pop_scope(c, prev0);
    if (ncdec)
        D_TRY(d_dec_apply(c, d + 2, dd, cdec, ncdec, "class", cname, false));
    if (!is_expr)
        d_vput(c, dd, cname != JS_ATOM_NULL ? cname : JS_ATOM__default_, 1); /* export default class {} */
    d_setty(c, d + 2, JSStaticType::JS_TYPE_NONE);
    c->lv.kind = 0; c->last_kind = 0;
    if (is_expr && cname == JS_ATOM_NULL) {
        c->anon_at = c->D->ninsts; c->anon_d = d; c->anon_class = defclass_inst;
    } else {
        c->anon_at = -1;
    }
    (void)ctx;
    return true;
}

/* the class body is strict code */
static bool d_class(DCtx *c, int d, bool is_expr)
{
    int saved = c->fd->js_mode;
    bool ok;
    c->fd->js_mode |= JS_MODE_STRICT;
    ok = d_class_body(c, d, is_expr);
    c->fd->js_mode = saved;
    return ok;
}

/* 'enum Name { A, B = 5, C }' in "use types" code: the same lowering as the stack parser (an object with one
   property per member, numeric members also map the value back to the name). The variable is known already. */
static bool d_enum(DCtx *c)
{
    JSParseState *s = c->s;
    JSContext *ctx = c->ctx;
    int d = c->base;
    uint32_t t = d_temp(c, d), v = d_temp(c, d + 1), k = d_temp(c, d + 2), k2 = d_temp(c, d + 3);
    bool known = true;
    int32_t next_val = 0;
    uint32_t lhave = d_label(c);

    if (!(c->fd->js_mode & JS_MODE_TYPES))
        return d_bail(c, "unsupported statement");
    D_TRY(d_next(c));
    if (s->token.val != TOK_IDENT || s->token.u.ident.is_reserved)
        return d_bail(c, "enum name");
    JSAtom name = d_atom(c, s->token.u.ident.atom);
    D_TRY(d_next(c));
    D_TRY(d_expect(c, '{'));
    d_vget(c, t, name, 0);
    d_jump(c, IROp::jtrue_any, t, lhave);
    d_op(c, IROp::new_object, t);
    d_vput(c, t, name, 0);
    d_bind(c, lhave);
    int prev_scope = d_push_scope(c);
    int eord = c->enum_ord++;
    for (int ri = 0; ri < c->fd->enum_reg_count; ri++) {
        /* the members of earlier blocks of the same enum */
        if (c->fd->enum_reg[ri].ord < eord && c->fd->enum_reg[ri].name == name) {
            JSAtom ma = d_atom(c, c->fd->enum_reg[ri].member), mb = d_atom(c, ma);
            d_vget(c, k, name, 0);
            c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
            d_k(c, IROp::getf_any, v, k, d_const(c, ConstKind::atom, (uint64_t)ma));
            d_vput(c, v, mb, 1);
            d_setty(c, d + 1, JSStaticType::JS_TYPE_NONE);
            d_setty(c, d + 2, JSStaticType::JS_TYPE_NONE);
        }
    }
    while (s->token.val != '}') {
        JSAtom member;
        JSValue kv;
        int rev = 1, idx;
        bool is_id = false;
        if (s->token.val == TOK_IDENT) {
            is_id = !s->token.u.ident.is_reserved && s->token.u.ident.atom != JS_ATOM_eval &&
                    s->token.u.ident.atom != JS_ATOM_arguments;
            member = ctx->DupAtom(s->token.u.ident.atom);
            kv = ctx->AtomToString(member);
        } else if (s->token.val == TOK_STRING) {
            kv = ctx->DupValue(s->token.u.str.str);
            member = ctx->ValueToAtom(kv);
        } else {
            return d_bail(c, "enum member name");
        }
        if (JS_IsException(kv) || member == JS_ATOM_NULL) {
            if (member != JS_ATOM_NULL) ctx->FreeAtom(member);
            if (!JS_IsException(kv)) ctx->FreeValue(kv);
            c->hard = true;
            return d_bail(c, "out of memory");
        }
        idx = cpool_add(s, kv);
        if (idx < 0) {
            ctx->FreeAtom(member);
            c->hard = true;
            return d_bail(c, "out of memory");
        }
        JSAtom katom = d_atom(c, member);
        ctx->FreeAtom(member);
        D_TRY(d_next(c));
        if (s->token.val == '=') {
            D_TRY(d_next(c));
            known = false;
            rev = 2;
            if (s->token.val == TOK_STRING) {
                int t2 = peek_token(s, FALSE);
                if (t2 == ',' || t2 == '}')
                    rev = 0;
            }
            if (s->token.val == TOK_NUMBER && s->token.u.num.val.tag() == JS_TAG_INT) {
                int t2 = peek_token(s, FALSE);
                if (t2 == ',' || t2 == '}') {
                    known = true;
                    rev = 1;
                    next_val = s->token.u.num.val.as_int();
                }
            }
            D_TRY(d_assign(c, d + 1));
        } else {
            if (!known)
                return d_bail(c, "enum initializer");
            d_ldk_int(c, v, next_val);
        }
        if (is_id) {
            d_atom(c, katom);
            d_vput(c, v, katom, 1);
        }
        if (known) {
            if (next_val == INT32_MAX)
                known = false;
            else
                next_val++;
        }
        if (rev == 1) {
            d_ldk_cpool(c, k, idx);
            d_op(c, IROp::defidx_any, t, v, k);
        } else if (rev == 2) {
            uint32_t lskip = d_label(c);
            int nidx = cpool_add(s, ctx->NewString(CSTR("number")));
            if (nidx < 0) { c->hard = true; return d_bail(c, "out of memory"); }
            d_op(c, IROp::typeof_any, k2, v);
            d_ldk_cpool(c, k, nidx);
            d_op(c, IROp::seq_any, D_BT, k2, k);
            d_jump(c, IROp::jfalse_boolean, D_BT, lskip);
            d_ldk_cpool(c, k, idx);
            d_op(c, IROp::defidx_any, t, v, k);
            d_bind(c, lskip);
        }
        d_k(c, IROp::deff_any, t, v, d_const(c, ConstKind::atom, (uint64_t)katom));
        if (s->token.val != ',')
            break;
        D_TRY(d_next(c));
    }
    d_pop_scope(c, prev_scope);
    D_TRY(d_expect(c, '}'));
    d_setty(c, d, JSStaticType::JS_TYPE_NONE);
    return true;
}

/* the completion value of a script is kept in a hidden local */
static void d_evalret_undef(DCtx *c)
{
    if (c->fd->eval_ret_idx >= 0)
        d_op(c, IROp::ld_undef, D_ARG(c->D->nargs + c->fd->eval_ret_idx));
}

static bool d_expr_stmt(DCtx *c)
{
    if (!d_expr(c, c->base))
        return false;
    if (c->fd->eval_ret_idx >= 0)
        d_op(c, IROp::mov_any, D_ARG(c->D->nargs + c->fd->eval_ret_idx), d_temp(c, c->base));
    return d_semi(c);
}

/* a function declaration statement: the closure is created where the scope is entered */
static bool d_func_decl(DCtx *c)
{
    JSFunctionDef *ch;
    bool found = false;
    ch = d_take_child(c);
    if (!ch)
        return d_bail(c, "unsupported function kind");
    for (int i = 0; i < c->fd->arg_count && !found; i++)
        found = c->fd->args[i].func_pool_idx == ch->parent_cpool_idx;
    for (int i = 0; i < c->fd->var_count && !found; i++)
        found = c->fd->vars[i].func_pool_idx == ch->parent_cpool_idx;
    for (int i = 0; i < c->fd->global_var_count && !found; i++)
        found = c->fd->global_vars[i].cpool_idx == ch->parent_cpool_idx;
    if (!found && ch->parent_cpool_idx >= 0 && ch->func_name != JS_ATOM_NULL &&
        ch->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_VAR) {
        /* a function statement under a label: the closure is created and stored where it stands */
        uint32_t t = d_temp(c, c->base);
        int save = c->cur_scope;
        d_k(c, IROp::closure, t, IR_NO_REG, d_const(c, ConstKind::func, (uint64_t)ch->parent_cpool_idx));
        D_TRY(d_skip_child(c, ch));
        d_atom(c, ch->func_name);
        c->cur_scope = 0;
        d_vput(c, t, ch->func_name, 0);
        c->cur_scope = save;
        d_vput(c, t, ch->func_name, 1);
        return !c->why && !c->hard;
    }
    if (!found || ch->parent_cpool_idx < 0)
        return d_bail(c, "function declaration site");
    if (ch->annexb_var && !(c->fd->js_mode & JS_MODE_STRICT) && c->cur_scope != c->fd->body_scope) {
        /* annex B.3.3: evaluating the declaration copies the block binding to the function scope */
        int save = c->cur_scope;
        d_vget(c, d_temp(c, c->base), ch->func_name, 0);
        c->cur_scope = 0;
        d_vput(c, d_temp(c, c->base), ch->func_name, 0);
        c->cur_scope = save;
    }
    return d_skip_child(c, ch);
}

/* skip the clauses of an import or export statement that define no code: the module
   entries are recorded by the stack parser */
static bool d_skip_module_clause(DCtx *c)
{
    JSParseState *s = c->s;
    int braces = 0;
    bool seen_str = false, after_from = false, first = true;
    for (;;) {
        int tok = s->token.val;
        if (tok == TOK_EOF || tok == '=')
            return d_bail(c, "module clause");
        if (tok == '{') braces++;
        if (tok == '}') braces--;
        if (tok == TOK_IDENT && braces == 0 && s->token.u.ident.atom == JS_ATOM_from)
            after_from = true;
        if (tok == TOK_STRING && braces == 0 && (after_from || first)) {
            D_TRY(d_next(c));
            seen_str = true;
            if (s->token.val == TOK_WITH) {
                D_TRY(d_next(c));
                if (s->token.val != '{')
                    return d_bail(c, "module clause");
                while (s->token.val != '}') {
                    if (s->token.val == TOK_EOF)
                        return d_bail(c, "module clause");
                    D_TRY(d_next(c));
                }
                D_TRY(d_next(c));
            }
            break;
        }
        if (tok == '}' && braces == 0) {
            D_TRY(d_next(c));
            if (!(s->token.val == TOK_IDENT && s->token.u.ident.atom == JS_ATOM_from))
                break;
            continue;
        }
        first = false;
        D_TRY(d_next(c));
    }
    (void)seen_str;
    return d_semi(c);
}

/* copy a variable of the namespace body onto the namespace object (argument 0) */
static void d_ns_define(DCtx *c, JSAtom a, int d)
{
    JSAtom nsarg = c->fd->args[0].var_name;
    d_atom(c, nsarg);
    d_vget(c, d_temp(c, d), nsarg, 0);
    c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
    d_vget(c, d_temp(c, d + 1), a, 0);
    c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
    d_atom(c, a);
    d_k(c, IROp::deff_any, d_temp(c, d), d_temp(c, d + 1), d_const(c, ConstKind::atom, a));
}

/* after the declaration of exported names: see js_namespace_export_sync */
static void d_ns_sync(DCtx *c, int first, int end)
{
    JSFunctionDef *fd = c->fd;
    for (int i = first; i < end; i++) {
        JSAtom a = fd->vars[i].var_name;
        bool dup = false;
        char buf[8];
        if (a == JS_ATOM_NULL || a == JS_ATOM__default_ || a == JS_ATOM_this ||
            a == JS_ATOM_new_target || a == JS_ATOM_arguments || fd->vars[i].is_enum_member)
            continue;
        const char *nm = JS_AtomGetStr(c->ctx, buf, sizeof(buf), a);
        if (nm[0] == '<' || nm[0] == '#' || nm[0] == '*')
            continue;
        for (int j = first; j < i; j++)
            if (fd->vars[j].var_name == a)
                dup = true;
        if (!dup)
            d_ns_define(c, a, c->base);
    }
}

/* namespace N { ... }: the body is a function called with the namespace object */
static bool d_namespace(DCtx *c, bool exported, bool keyword = true)
{
    JSParseState *s = c->s;
    int d = c->base;
    uint32_t t = d_temp(c, d), v = d_temp(c, d + 1);
    uint32_t lhave = d_label(c);
    JSFunctionDef *ch;
    if (keyword)
        D_TRY(d_next(c));
    if (s->token.val != TOK_IDENT || s->token.u.ident.is_reserved)
        return d_bail(c, "namespace name");
    JSAtom name = d_atom(c, s->token.u.ident.atom);
    D_TRY(d_next(c));
    if (s->token.val != '{' && s->token.val != '.')
        return d_bail(c, "namespace name");
    ch = d_take_child(c);
    if (!ch || !ch->is_namespace || ch->parent_cpool_idx < 0)
        return d_bail(c, "namespace body");
    d_k(c, IROp::closure, t, IR_NO_REG, d_const(c, ConstKind::func, (uint64_t)ch->parent_cpool_idx));
    D_TRY(d_skip_child(c, ch));
    d_vget(c, v, name, 0);
    d_jump(c, IROp::jtrue_any, v, lhave);
    d_op(c, IROp::new_object, v);
    d_vput(c, v, name, 0);
    d_bind(c, lhave);
    d_call(c, IROp::call, t, t, IR_NO_REG, v, 1);
    if (exported)
        d_ns_define(c, name, d);
    return true;
}

static bool d_sub(DCtx *c)
{
    c->nolet = true;
    return d_stmt(c);
}

static bool d_stmt(DCtx *c)
{
    JSParseState *s = c->s;
    bool ok = true;
    bool nolet = c->nolet;
    c->nolet = false;

    d_here(c);
    if (c->types && s->token.val == '@') {
        D_TRY(d_decorators(c, c->base, c->cdec, &c->ncdec));
        if (s->token.val != TOK_CLASS && s->token.val != TOK_EXPORT)
            return d_bail(c, "decorator");
    }
    if (c->types && c->fd->is_namespace && s->token.val == TOK_EXPORT) {
        int ri;
        D_TRY(d_next(c));
        if (s->token.val == TOK_IDENT && s->token.u.ident.atom == JS_ATOM_namespace &&
            peek_token(s, TRUE) == TOK_IDENT)
            return d_namespace(c, true);
        ri = c->ns_ri++;
        D_TRY(d_stmt(c));
        if (ri >= c->fd->ns_range_count)
            return d_bail(c, "namespace export");
        d_ns_sync(c, c->fd->ns_ranges[2 * ri], c->fd->ns_ranges[2 * ri + 1]);
        return !c->why && !c->hard;
    }
    if (c->types && s->token.val == TOK_IDENT && s->token.u.ident.atom == JS_ATOM_namespace &&
        peek_token(s, TRUE) == TOK_IDENT && !s->token.u.ident.is_reserved)
        return d_namespace(c, false);
    if (c->fd->module && (s->token.val == TOK_IMPORT || s->token.val == TOK_EXPORT)) {
        if (s->token.val == TOK_IMPORT) {
            int nt = peek_token(s, FALSE);
            if (nt == '(' || nt == '.')
                return d_expr_stmt(c); /* import(...) and import.meta */
            D_TRY(d_next(c));
            if (c->types && s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved && peek_token(s, TRUE) == '=') {
                /* 'import A = require("m")' is a namespace import (the stack parser recorded it), and
                   'import A = N.b' is a variable */
                JSAtom alias = d_atom(c, s->token.u.ident.atom);
                D_TRY(d_next(c));
                D_TRY(d_next(c));
                if (s->token.val == TOK_IDENT && s->token.u.ident.atom == JS_ATOM_require && peek_token(s, TRUE) == '(') {
                    while (s->token.val != ')') {
                        if (s->token.val == TOK_EOF)
                            return d_bail(c, "module clause");
                        D_TRY(d_next(c));
                    }
                    D_TRY(d_next(c));
                    {
                        /* the alias is the "export=" value of the module, else its namespace */
                        char nb[96], an[48];
                        JSAtom hid;
                        uint32_t r0 = d_temp(c, c->base), r1 = d_temp(c, c->base + 1), r2 = d_temp(c, c->base + 2);
                        snprintf(nb, sizeof(nb), "<require:%s>", JS_AtomGetStr(c->ctx, an, sizeof(an), alias));
                        hid = c->ctx->NewAtomLen(nb, strlen(nb));
                        if (hid == JS_ATOM_NULL) { c->hard = true; return d_bail(c, "out of memory"); }
                        d_dec_helper(c, r0, js_require_value, 1);
                        d_vget(c, r1, hid, 0);
                        c->D->insts[c->D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
                        d_call(c, IROp::call, r2, r0, IR_NO_REG, r1, 1);
                        d_vput(c, r2, alias, 0);
                        for (int k = 0; k < 3; k++)
                            d_setty(c, c->base + k, JSStaticType::JS_TYPE_NONE);
                    }
                    return d_semi(c);
                }
                D_TRY(d_assign(c, c->base));
                d_vput(c, d_temp(c, c->base), alias, 0);
                return d_semi(c);
            }
            return d_skip_module_clause(c);
        }
        D_TRY(d_next(c));
        if (c->types && s->token.val == '=') {
            /* 'export = expr' is the default export */
            D_TRY(d_next(c));
            D_TRY(d_assign(c, c->base));
            d_vput(c, d_temp(c, c->base), JS_ATOM__default_, 1);
            return d_semi(c);
        }
        if (c->types && s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved) {
            JSAtom a = s->token.u.ident.atom;
            int pk = peek_token(s, TRUE);
            if (a == JS_ATOM_declare && pk != '=') {
                if (js_parse_declare(s)) { c->hard = true; return d_bail(c, "lexer error"); }
                return !c->why && !c->hard;
            }
            if (a == JS_ATOM_as && pk == TOK_IDENT) {
                /* 'export as namespace Name;' */
                D_TRY(d_next(c));
                D_TRY(d_next(c));
                D_TRY(d_next(c));
                return d_semi(c);
            }
            if (a == JS_ATOM_type && (pk == '{' || pk == '*')) {
                D_TRY(d_next(c));
                return d_skip_module_clause(c);
            }
            if (a == JS_ATOM_namespace && pk == TOK_IDENT)
                return d_namespace(c, false);
        }
        if (c->types && s->token.val == '@') {
            D_TRY(d_decorators(c, c->base, c->cdec, &c->ncdec));
            if (s->token.val != TOK_CLASS)
                return d_bail(c, "decorator");
        }
        if (s->token.val == '{' || s->token.val == '*')
            return d_skip_module_clause(c);
        if (s->token.val == TOK_DEFAULT) {
            D_TRY(d_next(c));
            if (c->types && s->token.val == '@') {
                D_TRY(d_decorators(c, c->base, c->cdec, &c->ncdec));
                if (s->token.val != TOK_CLASS)
                    return d_bail(c, "export default declaration");
            }
            if (c->types && s->token.val == TOK_IDENT && s->token.u.ident.atom == JS_ATOM_abstract &&
                peek_token(s, TRUE) == TOK_IDENT)
                D_TRY(d_next(c));
            if (s->token.val == TOK_IDENT && s->token.u.ident.atom == JS_ATOM_async && peek_token(s, TRUE) == TOK_FUNCTION) {
                /* an async function declaration */
            } else if (s->token.val != TOK_CLASS && s->token.val != TOK_FUNCTION) {
                D_TRY(d_assign(c, c->base));
                d_name_anon(c, c->base, JS_ATOM_default);
                d_vput(c, d_temp(c, c->base), JS_ATOM__default_, 1);
                return d_semi(c);
            }
        } else
        if (s->token.val != TOK_VAR && s->token.val != TOK_LET && s->token.val != TOK_CONST &&
            s->token.val != TOK_FUNCTION && s->token.val != TOK_CLASS &&
            !(s->token.val == TOK_IDENT && c->types) && !(c->types && (s->token.val == TOK_ENUM || s->token.val == TOK_INTERFACE)) &&
            !(s->token.val == TOK_IDENT && s->token.u.ident.atom == JS_ATOM_async))
            return d_bail(c, "export form");
        /* an exported declaration: compiled as the declaration */
    }
    if (++c->depth > 100) {
        c->depth--;
        return d_bail(c, "nesting too deep");
    }
    if (s->token.val == TOK_IDENT && token_is_pseudo_keyword(s, JS_ATOM_using)) {
        int nt = peek_token(s, TRUE);
        if (nt == TOK_IDENT || nt == TOK_OF) {
            ok = d_next(c) && d_using_decl(c, false);
            c->depth--;
            return ok && !c->hard && !c->why;
        }
    } else if (s->token.val == TOK_AWAIT && (c->fd->func_kind & JS_FUNC_ASYNC)) {
        JSParsePos pos;
        js_parse_get_pos(s, &pos);
        if (!d_next(c)) { c->depth--; return false; }
        if (s->token.val == TOK_IDENT && token_is_pseudo_keyword(s, JS_ATOM_using)) {
            int nt = peek_token(s, TRUE);
            if (nt == TOK_IDENT || nt == TOK_OF) {
                ok = d_next(c) && d_using_decl(c, true);
                c->depth--;
                return ok && !c->hard && !c->why;
            }
        }
        if (js_parse_seek_token(s, &pos)) { c->hard = true; c->depth--; return d_bail(c, "lexer error"); }
    }
    switch (s->token.val) {
    case '{':
        ok = d_next(c) && d_block_rest(c);
        break;
    case ';':
        ok = d_next(c);
        break;
    case TOK_DEBUGGER:
        ok = d_next(c) && d_semi(c);
        break;
    case TOK_VAR: case TOK_LET: case TOK_CONST: {
        int tok = s->token.val;
        if (tok == TOK_CONST && c->types && peek_token(s, FALSE) == TOK_ENUM) {
            ok = d_next(c) && d_enum(c);
            break;
        }
        ok = d_next(c) && d_var(c, tok) && d_semi(c);
        break;
    }
    case TOK_RETURN:
        if (!d_next(c)) { ok = false; break; }
        if (s->token.val == ';' || s->token.val == '}' || s->got_lf) {
            d_ret_void(c);
            if (s->token.val == ';')
                ok = d_next(c);
        } else {
            ok = d_expr(c, c->base);
            if (ok && c->fd->func_kind != JS_FUNC_NORMAL) {
                ok = d_suspend_return(c, d_temp(c, c->base)) && d_semi(c);
            } else if (ok) {
                if (c->fd->ret_type != JSStaticType::JS_TYPE_NONE) {
                    if (c->types && c->fd->ret_type == JSStaticType::JS_TYPE_I32 &&
                        d_ty(c, c->base) == JSStaticType::JS_TYPE_F64) {
                        d_type_error_assign(c, JS_ATOM_NULL, true);
                        ok = false;
                        break;
                    }
                    d_check(c, d_temp(c, c->base), c->fd->ret_type);
                }
                d_final_return(c, d_temp(c, c->base));
                ok = d_semi(c);
            }
        }
        break;
    case TOK_THROW:
        ok = d_next(c) && d_expr(c, c->base);
        if (ok) {
            d_op(c, IROp::throw_any, d_temp(c, c->base));
            ok = d_semi(c);
        }
        break;
    case TOK_IF: {
        uint32_t lelse = d_label(c), lend = d_label(c);
        int prev;
        if (!d_next(c)) { ok = false; break; }
        prev = d_push_scope(c);
        d_evalret_undef(c);
        if (!d_paren_expr(c, c->base)) { ok = false; break; }
        d_cond_jump(c, c->base, false, lelse);
        if (!d_sub(c)) { ok = false; break; }
        if (s->token.val == TOK_ELSE) {
            d_jump(c, IROp::jmp, IR_NO_REG, lend);
            d_bind(c, lelse);
            if (!d_next(c) || !d_sub(c)) { ok = false; break; }
            d_bind(c, lend);
        } else {
            d_bind(c, lelse);
        }
        d_pop_scope(c, prev);
        break;
    }
    case TOK_WHILE: {
        uint32_t ltop = d_label(c), lbrk = d_label(c);
        if (c->nloops >= 16) { ok = d_bail(c, "loops too deep"); break; }
        if (!d_next(c)) { ok = false; break; }
        d_evalret_undef(c);
        d_bind(c, ltop);
        if (!d_paren_expr(c, c->base)) { ok = false; break; }
        d_cond_jump(c, c->base, false, lbrk);
        d_push_loop(c, lbrk, ltop);
        ok = d_sub(c);
        c->nloops--;
        if (!ok) break;
        d_jump(c, IROp::jmp, IR_NO_REG, ltop);
        d_bind(c, lbrk);
        break;
    }
    case TOK_DO: {
        uint32_t ltop = d_label(c), lcont = d_label(c), lbrk = d_label(c);
        if (c->nloops >= 16) { ok = d_bail(c, "loops too deep"); break; }
        if (!d_next(c)) { ok = false; break; }
        d_bind(c, ltop);
        d_evalret_undef(c);
        d_push_loop(c, lbrk, lcont);
        ok = d_sub(c);
        c->nloops--;
        if (!ok) break;
        if (s->token.val != TOK_WHILE) { ok = d_bail(c, "do without while"); break; }
        if (!d_next(c)) { ok = false; break; }
        d_bind(c, lcont);
        if (!d_paren_expr(c, c->base)) { ok = false; break; }
        d_cond_jump(c, c->base, true, ltop);
        d_bind(c, lbrk);
        if (s->token.val == ';')
            ok = d_next(c);
        break;
    }
    case TOK_FOR: {
        uint32_t ltest = d_label(c), lcont = d_label(c), lbrk = d_label(c);
        int prev, i0 = 0, nblock = 0;
        DInst *block = NULL;
        bool has_incr = false, is_await = false;
        if (c->nloops >= 16) { ok = d_bail(c, "loops too deep"); break; }
        if (!d_next(c)) { ok = false; break; }
        d_evalret_undef(c);
        if (s->token.val == TOK_AWAIT) {
            if (c->fd->func_kind != JS_FUNC_ASYNC && c->fd->func_kind != JS_FUNC_ASYNC_GENERATOR) {
                ok = d_bail(c, "for await outside an async function"); break;
            }
            is_await = true;
            if (!d_next(c)) { ok = false; break; }
        }
        if (s->token.val != '(') { ok = d_bail(c, "for await"); break; }
        if (!d_next(c)) { ok = false; break; }
        prev = d_push_scope(c);
        {
            /* for (var|let|const x of|in e) and for (x of|in e) */
            JSParsePos hp;
            JSAtom hname = JS_ATOM_NULL;
            int htok = 0;
            bool inof = false, husing = false, husing_async = false;
            DInst *hblock = NULL;
            int hn = 0;
            js_parse_get_pos(s, &hp);
            if (token_is_pseudo_keyword(s, JS_ATOM_let)) {
                /* sloppy mode: let is a declaration when a binding follows */
                int r = is_let(s, DECL_MASK_OTHER);
                if (r < 0) { c->hard = true; ok = d_bail(c, "lexer error"); break; }
                if (r) s->token.val = TOK_LET;
            }
            if (s->token.val == TOK_VAR || s->token.val == TOK_LET || s->token.val == TOK_CONST) {
                htok = s->token.val;
                if (!d_next(c)) { ok = false; break; }
            }
            if (!htok && !is_await && s->token.val == TOK_AWAIT && (c->fd->func_kind & JS_FUNC_ASYNC)) {
                /* for (await using x of e) */
                if (!d_next(c)) { ok = false; break; }
                if (d_using_head(c, true)) {
                    husing = husing_async = true; htok = TOK_CONST;
                    if (!d_next(c)) { ok = false; break; }
                } else if (js_parse_seek_token(s, &hp)) { c->hard = true; ok = d_bail(c, "lexer error"); break; }
            } else if (!htok && d_using_head(c, false)) {
                /* for (using x of e): the resource is disposed at the end of each iteration */
                husing = true; htok = TOK_CONST;
                if (!d_next(c)) { ok = false; break; }
            }
            int lvh = 0;
            bool brk_expr = false;
            if (!htok && (s->token.val == '[' || s->token.val == '{')) {
                int after = js_parse_skip_parens_token(s, NULL, FALSE);
                brk_expr = after != TOK_IN && after != TOK_OF && after != ';' && after != -1;
            }
            if (!htok && (s->token.val == TOK_THIS || s->token.val == TOK_SUPER || s->token.val == '(' || brk_expr ||
                          (s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved &&
                           (peek_token(s, FALSE) == '.' || peek_token(s, FALSE) == '[' || peek_token(s, FALSE) == '(' ||
                            peek_token(s, FALSE) == TOK_QUESTION_MARK_DOT)))) {
                lvh = d_for_head_kind(c, &hp);
                if (c->hard) { ok = d_bail(c, "lexer error"); break; }
            }
            if (lvh) {
                /* an expression head 'o.p' or 'a[i]': stored after the next value is read */
                bool of_ = lvh == 2;
                int b0 = c->base, V0 = of_ ? b0 + 3 : b0 + 1, X, i0h;
                uint32_t tt;
                if (b0 > 130 || c->tdepth > 12 || c->nits >= 15) { ok = d_bail(c, "for-of too deep"); break; }
                c->base = of_ ? b0 + 4 : b0 + 2;
                X = c->base;
                tt = d_temp(c, X);
                i0h = c->D->ninsts;
                if (!d_postfix(c, X)) { ok = false; break; }
                if (!(token_is_pseudo_keyword(s, JS_ATOM_of) || s->token.val == TOK_IN)) {
                    ok = d_bail(c, "for head target"); break;
                }
                if (!d_lv_valid(c, X) && c->call_end == (uint32_t)c->D->ninsts) {
                    /* Annex B: a call as the target throws a ReferenceError after each value is read */
                    d_call_target_throw(c, tt);
                } else if (!d_lv_valid(c, X)) {
                    ok = d_bail(c, "for head target"); break;
                } else if (c->lv.kind == 2) {
                    DInst *g = &c->D->insts[c->D->ninsts - 1];
                    uint32_t k = g->k; bool pv = g->op == (uint16_t)IROp::getpriv_any;
                    c->D->ninsts--;
                    d_setm(c, pv, tt, d_temp(c, V0), k);
                } else if (c->lv.kind == 3 && d_last_getidx(c, X)) {
                    c->D->ninsts--;
                    d_op(c, IROp::setidx_any, tt, d_temp(c, X + 1), d_temp(c, V0));
                } else if (c->lv.kind == 1 && c->D->insts[c->D->ninsts - 1].kind == DK_VGET &&
                           c->D->insts[c->D->ninsts - 1].c == 0 &&
                           !has_with_scope(c->fd, (int)c->D->insts[c->D->ninsts - 1].b)) {
                    /* a variable in parentheses */
                    JSAtom a = (JSAtom)c->D->insts[c->D->ninsts - 1].imm;
                    c->D->ninsts--;
                    d_vput(c, d_temp(c, V0), a, 0);
                } else if (c->lv.kind == 5 && c->D->insts[c->D->ninsts - 1].op == (uint16_t)IROp::getsuperval_any) {
                    c->D->ninsts--;
                    d_temp(c, X + 3);
                    d_op(c, IROp::mov_any, d_temp(c, X + 3), d_temp(c, V0));
                    d_op(c, IROp::putsuperval_any, tt);
                } else {
                    ok = d_bail(c, "for head target"); break;
                }
                c->lv.kind = 0; c->last_kind = 0;
                for (int k = X; k < X + 3; k++) d_setty(c, k, JSStaticType::JS_TYPE_NONE);
                hblock = d_cut(c, i0h, &hn);
                c->base = b0;
                if (c->hard || c->why) { c->ctx->Free(hblock); ok = false; break; }
                inof = true;
            } else if (s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved) {
                hname = s->token.u.ident.atom;
                d_atom(c, hname);  /* the function keeps it: the token drops its reference */
                if (!d_next(c)) { ok = false; break; }
                if (htok == TOK_VAR && s->token.val == '=') {
                    /* Annex B: for (var a = e in o) */
                    const uint8_t *ip = d_find_in(c);
                    if (c->hard) { ok = d_bail(c, "lexer error"); break; }
                    if (ip) {
                        c->noin_ptr = ip;
                        d_atom(c, hname);
                        if (!d_next(c) || !d_assign(c, c->base)) { c->noin_ptr = NULL; ok = false; break; }
                        c->noin_ptr = NULL;
                        d_name_anon(c, c->base, hname);
                        d_vput(c, d_temp(c, c->base), hname, 0);
                    }
                }
                inof = token_is_pseudo_keyword(s, JS_ATOM_of) || s->token.val == TOK_IN;
                if (inof && hname == JS_ATOM_async && token_is_pseudo_keyword(s, JS_ATOM_of) && peek_token(s, FALSE) == TOK_ARROW)
                    inof = false;  /* for (async of => {}; ...) */
            } else if (s->token.val == '[' || s->token.val == '{') {
                /* a destructuring head: the pattern is emitted now to keep the source order of
                   the functions it contains, and pasted after the next value is read */
                int after = js_parse_skip_parens_token(s, NULL, FALSE);
                if (after == TOK_IN || after == TOK_OF) {
                    bool of_ = after == TOK_OF;
                    int b0 = c->base;
                    int V0 = of_ ? b0 + 3 : b0 + 1;
                    int i0h;
                    if (b0 > 130 || c->tdepth > 12 || c->nits >= 15) { ok = d_bail(c, "for-of too deep"); break; }
                    c->base = of_ ? b0 + 4 : b0 + 2;
                    i0h = c->D->ninsts;
                    if (!d_pat(c, V0, htok == TOK_LET || htok == TOK_CONST ? 1 : 0)) { ok = false; break; }
                    hblock = d_cut(c, i0h, &hn);
                    c->base = b0;
                    if (c->hard || c->why) { c->ctx->Free(hblock); ok = false; break; }
                    inof = token_is_pseudo_keyword(s, JS_ATOM_of) || s->token.val == TOK_IN;
                    if (!inof) { c->ctx->Free(hblock); ok = d_bail(c, "for head pattern"); break; }
                }
            }
            if (!inof) {
                if (js_parse_seek_token(s, &hp)) { c->hard = true; ok = d_bail(c, "lexer error"); break; }
            } else {
                bool is_of = s->token.val != TOK_IN;
                if (is_await && !is_of) { c->ctx->Free(hblock); ok = d_bail(c, "for await in"); break; }
                int base0 = c->base, I = base0, E, V;
                uint32_t lcont = d_label(c), lbrk = d_label(c), ldone = d_label(c), lexc = IR_NO_LABEL;
                DLoop *l;
                DInst *nx;
                if (base0 > 130 || c->tdepth > 12 || c->nits >= 15) { ok = d_bail(c, "for-of too deep"); break; }
                if (hname != JS_ATOM_NULL) d_atom(c, hname);
                if (!d_next(c)) { c->ctx->Free(hblock); ok = false; break; }
                if (is_of ? !d_assign(c, base0) : !d_expr(c, base0)) { c->ctx->Free(hblock); ok = false; break; }
                d_leave(c, c->cur_scope);  /* close the scope after the expression: the closures see the TDZ values */
                if (is_of) {
                    d_op(c, is_await ? IROp::forawait_start : IROp::forof_start, d_temp(c, I), d_temp(c, I));
                    d_temp(c, I + 1);
                    E = I + 2; V = I + 3;
                    if (is_await)
                        d_temp(c, I + 4);
                } else {
                    d_op(c, IROp::forin_start, d_temp(c, I), d_temp(c, I));
                    V = I + 1; E = 0;
                }
                if (!d_expect(c, ')')) { c->ctx->Free(hblock); ok = false; break; }
                d_push_loop(c, lbrk, lcont);
                l = &c->loops[c->nloops - 1];
                l->scope = prev;
                if (is_of) {
                    lexc = d_label(c);
                    d_jump(c, IROp::settry, d_temp(c, E), lexc);
                    c->tdepth++;
                    l->ctdepth = c->tdepth;
                    c->its[c->nits].level = c->tdepth;
                    c->its[c->nits].is_async = is_await;
                    c->its[c->nits++].reg = I;
                    c->base = base0 + (is_await ? 5 : 4);
                } else {
                    c->base = base0 + 2;
                }
                d_bind(c, lcont);
                if (is_await) {
                    /* exceptions of next() do not close the iterator */
                    d_op(c, IROp::endtry, IR_NO_REG);
                    d_op(c, IROp::forawait_next, d_temp(c, V), d_temp(c, I));
                    d_imm(c, IROp::susp, d_temp(c, V), IR_NO_REG, 0);
                    d_op(c, IROp::recv_any, d_temp(c, V));
                    d_op(c, IROp::getvaldone_any, d_temp(c, V), d_temp(c, I));
                    d_jump(c, IROp::settry, d_temp(c, E), lexc);
                    d_jump(c, IROp::jtrue_any, d_temp(c, V + 1), ldone);
                } else {
                nx = d_new(c, (uint16_t)(is_of ? IROp::forof_next : IROp::forin_next), DK_PLAIN);
                nx->a = d_temp(c, V); nx->b = d_temp(c, I); nx->label = ldone;
                }
                if (husing) {
                    JSValue nv = c->ctx->AtomToString(hname);
                    JSAtom mname;
                    uint32_t m = d_temp(c, c->base);
                    if (JS_IsException(nv)) { c->hard = true; ok = d_bail(c, "out of memory"); break; }
                    nv = JS_ConcatString(c->ctx, c->ctx->NewString(CSTR("<dispose>")), nv);
                    if (JS_IsException(nv)) { c->hard = true; ok = d_bail(c, "out of memory"); break; }
                    mname = c->ctx->ValueToAtom(nv);
                    c->ctx->FreeValue(nv);
                    if (mname == JS_ATOM_NULL) { c->hard = true; ok = d_bail(c, "out of memory"); break; }
                    d_atom(c, mname);
                    c->ctx->FreeAtom(mname);
                    d_imm(c, IROp::usingchk_any, m, d_temp(c, V), husing_async ? 1 : 0);
                    d_vput(c, m, mname, 1);
                    d_vput(c, d_temp(c, V), hname, 1);
                    if (!d_using_open(c, husing_async)) { ok = false; break; }
                } else if (hname != JS_ATOM_NULL)
                    d_vput(c, d_temp(c, V), hname, htok == TOK_LET || htok == TOK_CONST ? 1 : 0);
                else if (!d_paste(c, hblock, hn)) { hblock = NULL; ok = false; break; }
                ok = d_sub(c);
                c->nloops--;
                if (!ok) break;
                if (husing && !d_using_close(c)) { ok = false; break; }
                d_leave(c, c->cur_scope);  /* the closures of the iteration */
                d_jump(c, IROp::jmp, IR_NO_REG, lcont);
                d_bind(c, ldone);
                if (is_of) {
                    d_op(c, IROp::endtry, IR_NO_REG);
                    c->tdepth--; c->nits--;
                    d_jump(c, IROp::jmp, IR_NO_REG, lbrk);
                    d_bind(c, lexc);
                    d_op(c, IROp::iterclose_throw, d_temp(c, I), d_temp(c, E));
                }
                d_bind(c, lbrk);
                c->base = base0;
                d_pop_scope(c, prev);
                break;
            }
        }
        bool cusing = false, cusing_async = false;
        if (d_using_head(c, false)) {
            cusing = true;
        } else if (s->token.val == TOK_AWAIT && (c->fd->func_kind & JS_FUNC_ASYNC)) {
            JSParsePos ap;
            js_parse_get_pos(s, &ap);
            if (!d_next(c)) { ok = false; break; }
            if (d_using_head(c, true)) cusing = cusing_async = true;
            else if (js_parse_seek_token(s, &ap)) { c->hard = true; ok = d_bail(c, "lexer error"); break; }
        }
        if (cusing) {
            /* for (using x = e; ...): disposed when the loop ends */
            int saved_us = c->using_scope;
            bool as = cusing_async;
            c->using_scope = c->cur_scope;
            if (!d_next(c) || !d_using_decl(c, as)) { c->using_scope = saved_us; ok = false; break; }
            c->using_scope = saved_us;
            d_leave(c, c->cur_scope);
        }
        if (!cusing && s->token.val != ';') {
            int tok = s->token.val;
            if (token_is_pseudo_keyword(s, JS_ATOM_let)) {
                int r = is_let(s, DECL_MASK_OTHER);
                if (r < 0) { c->hard = true; ok = d_bail(c, "lexer error"); break; }
                if (r) tok = TOK_LET;
            }
            if (tok == TOK_VAR || tok == TOK_LET || tok == TOK_CONST) {
                if (!d_next(c) || !d_var(c, tok)) { ok = false; break; }
            } else {
                if (!d_expr(c, c->base)) { ok = false; break; }
            }
        }
        if (!cusing) {
            if (s->token.val != ';') { ok = d_bail(c, "for in or of"); break; }
            d_leave(c, c->cur_scope);  /* the closures before the first iteration */
            if (!d_next(c)) { ok = false; break; }
        }
        d_bind(c, ltest);
        if (s->token.val != ';') {
            if (!d_expr(c, c->base)) { ok = false; break; }
            d_cond_jump(c, c->base, false, lbrk);
        }
        if (!d_expect(c, ';')) { ok = false; break; }
        /* the increment is parsed first and emitted after the body */
        i0 = c->D->ninsts;
        if (s->token.val != ')') {
            has_incr = true;
            if (!d_expr(c, c->base)) { ok = false; break; }
        }
        if (!d_expect(c, ')')) { ok = false; break; }
        if (has_incr) {
            nblock = c->D->ninsts - i0;
            if (nblock > 0) {
                block = (DInst *)c->ctx->Malloc((size_t)nblock * sizeof(DInst));
                if (!block) { c->hard = true; ok = d_bail(c, "out of memory"); break; }
                memcpy(block, c->D->insts + i0, (size_t)nblock * sizeof(DInst));
                c->D->ninsts = i0;
            }
        }
        d_push_loop(c, lbrk, lcont);
        ok = d_sub(c);
        c->nloops--;
        if (ok) {
            d_leave(c, c->cur_scope);  /* the closures of the iteration */
            d_bind(c, lcont);
            for (int i = 0; i < nblock && ok; i++) {
                DInst *in = d_new(c, 0, DK_PLAIN);
                *in = block[i];
                ok = !c->hard && !c->why;
            }
            d_jump(c, IROp::jmp, IR_NO_REG, ltest);
            d_bind(c, lbrk);
            if (cusing && !d_using_close(c)) ok = false;
            d_pop_scope(c, prev);
        }
        c->ctx->Free(block);
        break;
    }
    case TOK_BREAK: case TOK_CONTINUE: {
        bool is_break = s->token.val == TOK_BREAK;
        if (!d_next(c)) { ok = false; break; }
        DLoop *target = NULL;
        if (s->token.val == TOK_IDENT && !s->got_lf && !s->token.u.ident.is_reserved) {
            JSAtom name = s->token.u.ident.atom;
            for (int i = c->nloops - 1; i >= 0 && !target; i--)
                if (c->loops[i].name == name)
                    target = &c->loops[i];
            if (!target || (!is_break && target->cont == IR_NO_LABEL)) { ok = d_bail(c, "unknown jump label"); break; }
            if (!d_next(c)) { ok = false; break; }
        } else {
            for (int i = c->nloops - 1; i >= 0 && !target; i--) {
                if (c->loops[i].block)
                    continue;
                if (is_break || c->loops[i].cont != IR_NO_LABEL)
                    target = &c->loops[i];
            }
            if (!target) { ok = d_bail(c, "jump outside a loop"); break; }
        }
        ok = d_emit_jump(c, (int)(target - c->loops), is_break) && d_semi(c);
        break;
    }
    case TOK_CLASS:
        ok = d_class(c, c->base, false);
        break;
    case TOK_ENUM:
        ok = d_enum(c);
        break;
    case TOK_FUNCTION:
        ok = d_func_decl(c);
        break;
    case TOK_TRY: {
        uint32_t lend = d_label(c), lcatch = IR_NO_LABEL, lcend, lfin = IR_NO_LABEL, lc = IR_NO_LABEL;
        bool hc = false, hf = false;
        int savebase = c->base, X = 0, F = 0;
        DFin fe;
        memset(&fe, 0, sizeof(fe));
        if (c->tdepth > 12 || c->base > 140 || c->nfins >= 8) { ok = d_bail(c, "try too deep"); break; }
        if (!d_try_scan(c, &hc, &hf)) { ok = d_bail(c, "try shape"); break; }
        if (!d_next(c)) { ok = false; break; }
        if (hf) {
            X = c->base; F = c->base + 1; c->base += 2;
            lfin = d_label(c); lc = d_label(c);
            d_jump(c, IROp::settry, d_temp(c, X), lfin);
            {
                DFin *f = &c->fins[c->nfins++];
                memset(f, 0, sizeof(*f));
                f->X = X; f->F = F; f->lc = lc;
                f->tdepth0 = c->tdepth; f->scope = c->cur_scope;
            }
            c->tdepth++; c->fin++;
        }
        lcend = hf ? d_label(c) : lend;
        uint32_t E = d_temp(c, c->base);
        if (hc) {
            lcatch = d_label(c);
            d_jump(c, IROp::settry, E, lcatch);
            c->tdepth++;
        }
        d_evalret_undef(c);
        if (!d_expect(c, '{') || !d_block_rest(c)) { ok = false; break; }
        if (hc) {
            int prev, prev2;
            JSAtom name = JS_ATOM_NULL;
            d_op(c, IROp::endtry, IR_NO_REG);
            c->tdepth--;
            d_jump(c, IROp::jmp, IR_NO_REG, lcend);
            if (!d_next(c)) { ok = false; break; }  /* catch */
            prev = d_push_scope(c);
            d_bind(c, lcatch);
            if (s->token.val != '{') {
                if (!d_expect(c, '(')) { ok = false; break; }
                if (s->token.val == '[' || s->token.val == '{') {
                    /* the pattern takes its value from the exception in E */
                    if (!d_pat(c, (int)c->base, 1) || !d_expect(c, ')')) { ok = false; break; }
                    goto catch_body;
                }
                if (s->token.val != TOK_IDENT || s->token.u.ident.is_reserved) {
                    ok = d_bail(c, "catch destructuring"); break;
                }
                name = s->token.u.ident.atom;
                d_atom(c, name);
                if (!d_next(c)) { ok = false; break; }
                if (s->token.val == ':') {
                    if (!c->types || js_skip_colon_type(s)) { ok = d_bail(c, "catch annotation"); break; }
                }
                if (!d_expect(c, ')')) { ok = false; break; }
                d_vput(c, E, name, 1);
            }
        catch_body:
            prev2 = d_push_scope(c);
            d_evalret_undef(c);
            if (!d_expect(c, '{') || !d_block_rest(c)) { ok = false; break; }
            d_pop_scope(c, prev2);
            d_pop_scope(c, prev);
        }
        if (hf) {
            d_bind(c, lcend);
            d_op(c, IROp::endtry, IR_NO_REG);
            c->tdepth--; c->fin--;
            fe = c->fins[--c->nfins];
            d_set_code(c, F, 0);
            d_jump(c, IROp::jmp, IR_NO_REG, lc);
            d_bind(c, lfin);
            d_set_code(c, F, 1);
            d_bind(c, lc);
            if (!d_next(c)) { ok = false; break; }  /* finally */
            int saved_ret = -1;
            if (c->fd->eval_ret_idx >= 0) {
                /* the nth finally uses the (n+1)th hidden variable */
                int n = c->nfinally++ + 1;
                for (int vi = 0; vi < c->fd->var_count; vi++)
                    if (c->fd->vars[vi].var_name == JS_ATOM__ret_ && n-- == 0) { saved_ret = vi; break; }
                if (saved_ret < 0) { ok = d_bail(c, "completion variable"); break; }
                d_op(c, IROp::mov_any, D_ARG(c->D->nargs + saved_ret), D_ARG(c->D->nargs + c->fd->eval_ret_idx));
                d_evalret_undef(c);
            }
            if (!d_expect(c, '{') || !d_block_rest(c)) { ok = false; break; }
            if (saved_ret >= 0)
                d_op(c, IROp::mov_any, D_ARG(c->D->nargs + c->fd->eval_ret_idx), D_ARG(c->D->nargs + saved_ret));
            if (!d_fin_epilogue(c, &fe, X, F, lend)) { ok = false; break; }
        }
        d_bind(c, lend);
        c->base = savebase;
        break;
    }
    case TOK_SWITCH: {
        uint32_t lbrk = d_label(c), lcase = IR_NO_LABEL, ldef = IR_NO_LABEL, lbody = IR_NO_LABEL;
        int prev;
        bool seen_default = false;
        if (c->nloops >= 16 || c->base > 150) { ok = d_bail(c, "switch too deep"); break; }
        if (!d_next(c)) { ok = false; break; }
        d_evalret_undef(c);
        if (!d_paren_expr(c, c->base)) { ok = false; break; }
        prev = d_push_scope(c);
        if (!d_expect(c, '{')) { ok = false; break; }
        c->base++;
        d_push_loop(c, lbrk, IR_NO_LABEL);
        c->loops[c->nloops - 1].block = false;
        while (ok && s->token.val != '}') {
            if (s->token.val == TOK_CASE) {
                lbody = IR_NO_LABEL;
                if (lcase != IR_NO_LABEL) {
                    lbody = d_label(c);
                    d_jump(c, IROp::jmp, IR_NO_REG, lbody); /* the previous body falls into this one */
                    d_bind(c, lcase);
                    lcase = IR_NO_LABEL;
                }
                for (;;) {
                    if (!d_next(c)) { ok = false; break; }
                    if (!d_expr(c, c->base)) { ok = false; break; }
                    if (!d_expect(c, ':')) { ok = false; break; }
                    d_op(c, IROp::seq_any, D_BT, d_temp(c, c->base - 1), d_temp(c, c->base));
                    if (s->token.val == TOK_CASE) {
                        if (lbody == IR_NO_LABEL)
                            lbody = d_label(c);
                        d_jump(c, IROp::jtrue_boolean, D_BT, lbody);
                    } else {
                        lcase = d_label(c);
                        d_jump(c, IROp::jfalse_boolean, D_BT, lcase);
                        if (lbody != IR_NO_LABEL)
                            d_bind(c, lbody);
                        break;
                    }
                }
            } else if (s->token.val == TOK_DEFAULT) {
                if (seen_default) { ok = d_bail(c, "duplicate default"); break; }
                if (!d_next(c) || !d_expect(c, ':')) { ok = false; break; }
                seen_default = true;
                if (lcase == IR_NO_LABEL) {
                    lcase = d_label(c);
                    d_jump(c, IROp::jmp, IR_NO_REG, lcase);
                }
                ldef = d_label(c);
                d_bind(c, ldef);
            } else {
                if (lcase == IR_NO_LABEL && !seen_default) { ok = d_bail(c, "statement before case"); break; }
                if (!d_stmt(c)) { ok = false; break; }
            }
            if (c->why || c->hard) ok = false;
        }
        c->nloops--;
        c->base--;
        if (!ok) break;
        if (seen_default) {
            d_jump(c, IROp::jmp, IR_NO_REG, lbrk);
            if (lcase != IR_NO_LABEL) {
                d_bind(c, lcase);
                d_jump(c, IROp::jmp, IR_NO_REG, ldef);
            }
        } else if (lcase != IR_NO_LABEL) {
            d_bind(c, lcase);
        }
        d_bind(c, lbrk);
        d_pop_scope(c, prev);
        ok = d_next(c); /* '}' */
        break;
    }
    case TOK_WITH: {
        int prev;
        if (c->fd->js_mode & JS_MODE_STRICT) { ok = d_bail(c, "unsupported statement"); break; }
        if (!d_next(c)) { ok = false; break; }
        if (!d_paren_expr(c, c->base)) { ok = false; break; }
        prev = d_push_scope(c);
        d_op(c, IROp::toobj_any, d_temp(c, c->base), d_temp(c, c->base));
        d_vput(c, d_temp(c, c->base), JS_ATOM__with_, 1);
        d_evalret_undef(c);
        if (!d_sub(c)) { ok = false; break; }
        d_pop_scope(c, prev);
        break;
    }
    case TOK_INTERFACE:
        if (!(c->fd->js_mode & JS_MODE_TYPES) || peek_token(s, TRUE) != TOK_IDENT) {
            ok = d_bail(c, "unsupported statement");
            break;
        }
        if (js_parse_interface_decl(s)) { c->hard = true; ok = d_bail(c, "lexer error"); }
        break;
    case TOK_IDENT:
        if (token_is_pseudo_keyword(s, JS_ATOM_async) && peek_token(s, TRUE) == TOK_FUNCTION) {
            ok = d_func_decl(c);
            break;
        }
        if (token_is_pseudo_keyword(s, JS_ATOM_let)) {
            /* sloppy mode: 'let' may be a declaration or an identifier */
            int r = is_let(s, nolet ? 0 : DECL_MASK_OTHER);
            if (r < 0) { c->hard = true; ok = d_bail(c, "lexer error"); break; }
            if (r) {
                ok = d_next(c) && d_var(c, TOK_LET) && d_semi(c);
                break;
            }
        }
        if ((c->fd->js_mode & JS_MODE_TYPES) && !s->token.u.ident.is_reserved) {
            /* declarations that only exist for the type system are erased */
            JSAtom a = s->token.u.ident.atom;
            int pk = peek_token(s, TRUE);
            if (a == JS_ATOM_declare && (pk == TOK_IDENT || pk == TOK_FUNCTION || pk == TOK_CONST ||
                pk == TOK_VAR || pk == TOK_CLASS || pk == TOK_ENUM || pk == TOK_INTERFACE)) {
                if (js_parse_declare(s)) { c->hard = true; ok = d_bail(c, "lexer error"); }
                break;
            }
            if (a == JS_ATOM_abstract && pk == TOK_IDENT) {
                JSParsePos pos;
                js_parse_get_pos(s, &pos);
                if (!d_next(c)) { ok = false; break; }
                if (s->token.val == TOK_CLASS) {
                    ok = d_stmt(c);
                    break;
                }
                if (js_parse_seek_token(s, &pos)) { c->hard = true; ok = d_bail(c, "lexer error"); break; }
            }
            if (pk == TOK_IDENT && (a == JS_ATOM_type || a == JS_ATOM_interface)) {
                if ((a == JS_ATOM_type ? js_parse_type_alias_decl(s) : js_parse_interface_decl(s))) {
                    c->hard = true; ok = d_bail(c, "lexer error");
                }
                break;
            }
        }
        if (!s->token.u.ident.is_reserved && peek_token(s, FALSE) == ':') {
            JSAtom name = d_atom(c, s->token.u.ident.atom);
            uint32_t lbrk;
            if (c->nloops >= 16 || c->pending_label != JS_ATOM_NULL) { ok = d_bail(c, "labels too deep"); break; }
            if (!d_next(c) || !d_next(c)) { ok = false; break; }
            if (s->token.val == TOK_FOR || s->token.val == TOK_WHILE || s->token.val == TOK_DO) {
                c->pending_label = name;
                ok = d_stmt(c);
                c->pending_label = JS_ATOM_NULL;
            } else {
                DLoop *l;
                lbrk = d_label(c);
                l = &c->loops[c->nloops++];
                l->brk = lbrk; l->cont = IR_NO_LABEL; l->name = name; l->block = true; l->tdepth = l->ctdepth = c->tdepth; l->fin = c->fin; l->scope = c->cur_scope;
                ok = d_sub(c);
                c->nloops--;
                if (ok)
                    d_bind(c, lbrk);
            }
            break;
        }
        ok = d_expr_stmt(c);
        break;
    case TOK_AWAIT: case TOK_YIELD:
    case TOK_NUMBER: case TOK_STRING: case TOK_TEMPLATE: case '(': case '[': case TOK_NEW: case '-': case '+': case '!':
    case '~': case TOK_INC: case TOK_DEC: case TOK_TYPEOF: case TOK_VOID: case TOK_NULL: case TOK_DELETE: case '/':
    case TOK_TRUE: case TOK_FALSE: case TOK_THIS: case TOK_SUPER: case TOK_DIV_ASSIGN: case TOK_PRIVATE_NAME:
        ok = d_expr_stmt(c);
        break;
    case TOK_IMPORT:
        /* import(...) and import.meta; an import declaration is handled with the module code */
        if (peek_token(s, FALSE) == '(' || peek_token(s, FALSE) == '.')
            ok = d_expr_stmt(c);
        else
            ok = d_bail(c, "unsupported statement");
        break;
    default:
        ok = d_bail(c, "unsupported statement");
        break;
    }
    c->depth--;
    return ok && !c->hard && !c->why;
}

/* ---- phase 1 driver ---- */

/* the parameter list of a function with default values, patterns or a rest parameter: the code
   that the stack parser emitted before the body. The arguments are the first registers. */
static bool d_params_in(DCtx *c, const JSParsePos *pstart, int arg_scope)
{
    JSParseState *s = c->s;
    JSFunctionDef *fd = c->fd;
    bool pe = fd->has_parameter_expressions;
    int argi = 0, mode = pe ? 1 : 0;
    uint32_t t = d_temp(c, 0);

    if (js_parse_seek_token(s, pstart)) { c->hard = true; return d_bail(c, "lexer error"); }
    if (pe) {
        c->cur_scope = arg_scope;
        d_scope_enter(c, arg_scope);
    }
    while (s->token.val != ')') {
        bool rest = false;
        if (s->token.val == TOK_EOF) return d_bail(c, "unexpected end");
        if (c->types) {
            const uint8_t *p0 = s->token.ptr;
            int mflags = 0;
            if (s->token.val == TOK_THIS) {
                /* the erased 'this' parameter */
                JSStaticType tt;
                D_TRY(d_next(c));
                if (s->token.val == ':' && js_parse_type(s, &tt)) { c->hard = true; return d_bail(c, "lexer error"); }
                if (s->token.val == ')')
                    break;
                if (s->token.val != ',') return d_bail(c, "this parameter");
                D_TRY(d_next(c));
                continue;
            }
            if (js_skip_member_modifiers(s, &mflags)) { c->hard = true; return d_bail(c, "lexer error"); }
            if (s->token.ptr != p0 && !fd->has_param_props) return d_bail(c, "parameter property");
        }
        if (s->token.val == TOK_ELLIPSIS) {
            rest = true;
            D_TRY(d_next(c));
        }
        if (s->token.val == '[' || s->token.val == '{') {
            int i0, n;
            DInst *block;
            if (rest) {
                d_imm(c, IROp::rest_any, t, IR_NO_REG, argi);
            } else {
                d_op(c, IROp::mov_any, t, D_ARG(argi));
                argi++;
            }
            i0 = c->D->ninsts;
            D_TRY(d_pat(c, 0, mode));
            block = d_cut(c, i0, &n);
            if (c->hard || c->why) { c->ctx->Free(block); return false; }
            if (s->token.val == ':' && c->types) {
                JSStaticType ty;
                if (js_parse_type(s, &ty)) { c->ctx->Free(block); c->hard = true; return d_bail(c, "lexer error"); }
            }
            if (!rest && s->token.val == '=') {
                uint32_t lskip = d_label(c);
                d_op(c, IROp::isundef_any, D_BT, t);
                d_jump(c, IROp::jfalse_boolean, D_BT, lskip);
                if (!d_next(c) || !d_assign(c, 0)) { c->ctx->Free(block); return false; }
                d_bind(c, lskip);
            }
            D_TRY(d_paste(c, block, n));
        } else if (s->token.val == TOK_IDENT && !s->token.u.ident.is_reserved) {
            JSAtom name = s->token.u.ident.atom;
            int idx = argi++;
            bool optional = false;
            d_atom(c, name);
            D_TRY(d_next(c));
            if (s->token.val == '?' && !rest && c->types) {
                optional = true;
                D_TRY(d_next(c));
            }
            (void)optional;
            if (s->token.val == ':' && c->types) {
                JSStaticType ty;
                if (js_parse_type(s, &ty)) { c->hard = true; return d_bail(c, "lexer error"); }
            }
            if (rest) {
                d_imm(c, IROp::rest_any, t, IR_NO_REG, idx);
                d_op(c, IROp::mov_any, D_ARG(idx), t);
                if (pe)
                    d_vput(c, t, name, 1);
            } else if (s->token.val == '=') {
                uint32_t lhas = d_label(c);
                d_op(c, IROp::mov_any, t, D_ARG(idx));
                d_op(c, IROp::isundef_any, D_BT, t);
                d_jump(c, IROp::jfalse_boolean, D_BT, lhas);
                D_TRY(d_next(c));
                D_TRY(d_assign(c, 0));
                d_name_anon(c, 0, name);
                d_op(c, IROp::mov_any, D_ARG(idx), t);
                d_bind(c, lhas);
                d_vput(c, t, name, 1);
            } else if (pe) {
                d_op(c, IROp::mov_any, t, D_ARG(idx));
                d_vput(c, t, name, 1);
            }
        } else {
            return d_bail(c, "parameter form");
        }
        if (rest && s->token.val != ')') return d_bail(c, "rest parameter");
        if (s->token.val == ')') break;
        if (s->token.val != ',') return d_bail(c, "parameter list");
        D_TRY(d_next(c));
    }
    if (pe) {
        /* the variables of the argument scope that are not arguments are copied to the variable scope */
        for (int vi = fd->scopes[arg_scope].first; vi >= 0;) {
            JSVarDef *vd = &fd->vars[vi];
            if (vd->scope_level != arg_scope)
                break;
            if (find_arg(c->ctx, fd, vd->var_name) < 0) {
                d_atom(c, vd->var_name);
                d_vget(c, t, vd->var_name, 0);
                c->cur_scope = 0;
                d_vput(c, t, vd->var_name, 0);
                c->cur_scope = arg_scope;
            }
            vi = vd->scope_next;
        }
        d_leave(c, arg_scope);
        c->cur_scope = fd->body_scope;
    }
    return true;
}

/* the scopes made while the parameters were parsed come right after the parameter scope */
static bool d_params(DCtx *c, const JSParsePos *pstart, int arg_scope)
{
    int saved = c->next_scope;
    bool ok;
    if (c->fd->has_parameter_expressions)
        c->next_scope = arg_scope + 1;
    ok = d_params_in(c, pstart, arg_scope);
    c->next_scope = saved;
    return ok;
}

/* which functions go through the direct pass (QJS_DIRECT: 1 = "use types"
   functions, 2 = every strict function) */
static bool js_codegen_eligible(JSContext *ctx, JSFunctionDef *fd)
{
    const char *why = NULL;
    if (fd->is_eval && ((fd->func_kind != JS_FUNC_NORMAL && fd->func_kind != JS_FUNC_ASYNC) || (fd->eval_ret_idx < 0 && !fd->module)))
        why = "ineligible: eval code";
    else if (fd->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_STATEMENT &&
        fd->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_VAR &&
        fd->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_EXPR &&
        fd->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_ARROW &&
        fd->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR &&
        fd->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR &&
        fd->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_METHOD &&
        fd->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_GETTER &&
        fd->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_SETTER &&
        fd->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT)
    {
        static const char *kn[] = { "stmt", "var", "expr", "arrow", "getter", "setter", "method", "static init", "constructor", "derived constructor" };
        static char kb[10][48];
        int k = (int)fd->func_type;
        if (!kb[k][0]) snprintf(kb[k], sizeof(kb[k]), "ineligible kind: %s", kn[k]);
        why = kb[k];
    }
    else if ((uint8_t)fd->ret_type > (uint8_t)JSStaticType::JS_TYPE_OBJECT)
        why = "ineligible: return type";
    if (why) {
        js_vm_note_codegen(NULL, why);
        return false;
    }
    return true;
}

/* Runs at the end of the function body, before the closing '}' is consumed.
   `start` is the position of the first token of the body. Returns -1 only on
   a hard error (the exception is set). */
static int js_codegen_function(JSParseState *s, JSFunctionDef *fd,
                              const JSParsePos *start, int scope_count0,
                              const JSParsePos *pstart, int arg_scope, bool expr_body)
{
    JSContext *ctx = s->ctx;
    DCtx c;
    JSParsePos endpos;
    const uint8_t *last_ptr = s->last_ptr;
    JSCodegen *D;
    int ret = 0;
    bool top = fd->is_eval && (fd->eval_ret_idx >= 0 || fd->module);

    if (!js_codegen_eligible(ctx, fd))
        return 0;
    D = (JSCodegen *)ctx->Mallocz(sizeof(*D));
    if (!D)
        return -1;
    memset(&c, 0, sizeof(c)); c.using_scope = -1;
    c.s = s; c.ctx = ctx; c.fd = fd; c.D = D;
    c.types = (fd->js_mode & JS_MODE_TYPES) != 0;
    c.cur_scope = fd->body_scope;
    c.next_scope = scope_count0;
    c.bound_at = -1;
    c.child_it = fd->child_list.next;
    c.anon_at = -1;
    D->nargs = fd->arg_count;
    D->nlocals = fd->var_count;
    if (top)
        D->maxtemp = 2; /* the hoisting of the global declarations */

    js_parse_get_pos(s, &endpos);
    if (js_parse_seek_token(s, start)) {
        js_codegen_free(ctx, D, false);
        return -1;
    }
    if (fd->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR ||
        fd->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_DERIVED_CLASS_CONSTRUCTOR) {
        d_op(&c, IROp::chkctor, IR_NO_REG);
        if (fd->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR) {
            d_op(&c, IROp::ldthis, d_temp(&c, 0));
            D->uses_this = true;
            d_field_init(&c, d_temp(&c, 0), 1);
        }
    }
    if (!top && (!fd->has_simple_parameter_list || fd->has_parameter_expressions)) {
        if (!pstart) {
            d_bail(&c, "parameter list");
        } else if (!d_params(&c, pstart, arg_scope) && !c.why && !c.hard) {
            d_bail(&c, "parameter list");
        }
        if (!c.why && !c.hard && js_parse_seek_token(s, start))
            c.hard = true;
        c.base = 0;
    }
    if (!c.why && !c.hard && (fd->func_kind == JS_FUNC_GENERATOR || fd->func_kind == JS_FUNC_ASYNC_GENERATOR))
        d_op(&c, IROp::ginit, IR_NO_REG);
    if (!c.why && !c.hard)
        d_scope_enter(&c, fd->body_scope);
    if (!c.why && !c.hard && fd->is_namespace && !fd->ns_dotted && fd->ns_name != JS_ATOM_NULL && fd->arg_count >= 1) {
        for (int ni = 0; ni < fd->ns_pre; ni++) {
            if (s->ns_owner[ni] != fd->ns_name) continue;
            JSAtom a = s->ns_member[ni];
            bool dup = false;
            for (int nj = 0; nj < ni; nj++)
                if (s->ns_owner[nj] == fd->ns_name && s->ns_member[nj] == a) dup = true;
            if (dup) continue;
            JSAtom nsarg = fd->args[0].var_name;
            int t = c.base;
            d_atom(&c, nsarg);
            d_vget(&c, d_temp(&c, t), nsarg, 0);
            c.D->insts[c.D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
            d_k(&c, IROp::getf_any, d_temp(&c, t), d_temp(&c, t), d_const(&c, ConstKind::atom, d_atom(&c, a)));
            d_vput(&c, d_temp(&c, t), a, 0);
        }
    }
    if (!c.why && !c.hard && fd->func_type == JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_CONSTRUCTOR)
        d_param_props(&c, 0);
    c.using_scope = fd->body_scope;
    if (expr_body && !c.why && !c.hard) {
        /* arrow function with an expression body */
        if (d_assign(&c, c.base)) {
            if (fd->func_kind != JS_FUNC_NORMAL) {
                d_suspend_return(&c, d_temp(&c, c.base));
            } else {
                if (fd->ret_type != JSStaticType::JS_TYPE_NONE) {
                    if (c.types && fd->ret_type == JSStaticType::JS_TYPE_I32 &&
                        d_ty(&c, c.base) == JSStaticType::JS_TYPE_F64)
                        d_type_error_assign(&c, JS_ATOM_NULL, true);
                    else
                        d_check(&c, d_temp(&c, c.base), fd->ret_type);
                }
                d_final_return(&c, d_temp(&c, c.base));
            }
        }
    }
    if (fd->ns_dotted && !c.why && !c.hard)
        d_namespace(&c, true, false);
    while (!fd->ns_dotted && !expr_body && !c.why && !c.hard && s->token.val != (top ? TOK_EOF : '}')) {
        if (s->token.val == TOK_EOF) {
            d_bail(&c, "unexpected end");
            break;
        }
        d_stmt(&c);
    }
    if (!c.why && !c.hard && c.nusings > 0)
        d_using_close(&c);
    if (!c.why && !c.hard && c.child_it != &fd->child_list)
        d_bail(&c, "unconsumed function");
    if (!c.why && !c.hard) {
        if (top && fd->eval_ret_idx >= 0 && fd->func_kind == JS_FUNC_ASYNC) {
            /* async eval code (top-level await): the value is wrapped so that a promise is not adopted */
            uint32_t wt = d_temp(&c, c.base);
            d_op(&c, IROp::new_object, wt);
            d_k(&c, IROp::deff_any, wt, D_ARG(D->nargs + fd->eval_ret_idx), d_const(&c, ConstKind::atom, d_atom(&c, JS_ATOM_value)));
            d_final_return(&c, wt);
        } else if (top && fd->eval_ret_idx >= 0)
            d_final_return(&c, D_ARG(D->nargs + fd->eval_ret_idx));
        else
            d_ret_void(&c);
    }
    if (js_parse_seek_token(s, &endpos))
        c.hard = true;
    s->last_ptr = last_ptr;
    if (c.hard) {
        js_codegen_free(ctx, D, false);
        return -1;
    }
    if (c.why) {
        js_vm_note_codegen(NULL, c.why);
        js_codegen_free(ctx, D, false);
        return 0;
    }
    fd->codegen = D;
    return ret;
}

/* a function without source: the implicit constructor of a class (kind 0 base, 1 derived)
   or the getter (2) or setter (3) of an auto-accessor reading the private storage 'priv' */
static int js_codegen_synth(JSParseState *s, JSFunctionDef *fd, int kind, JSAtom priv)
{
    JSContext *ctx = s->ctx;
    DCtx c;
    JSCodegen *D;
    bool derived = kind == 1;

    if (!js_codegen_eligible(ctx, fd))
        return 0;
    D = (JSCodegen *)ctx->Mallocz(sizeof(*D));
    if (!D)
        return -1;
    memset(&c, 0, sizeof(c)); c.using_scope = -1;
    c.s = s; c.ctx = ctx; c.fd = fd; c.D = D;
    c.types = (fd->js_mode & JS_MODE_TYPES) != 0;
    c.cur_scope = fd->body_scope;
    c.next_scope = fd->scope_count;
    c.bound_at = -1;
    c.child_it = fd->child_list.next;
    c.anon_at = -1;
    D->nargs = fd->arg_count;
    D->nlocals = fd->var_count;
    d_scope_enter(&c, fd->body_scope);
    if (kind >= 2) {
        uint32_t t = d_temp(&c, 0);
        uint32_t k = d_const(&c, ConstKind::atom, d_atom(&c, priv));
        d_op(&c, IROp::ldthis, t);
        D->uses_this = true;
        if (kind == 2) {
            d_priv(&c, IROp::getpriv_any, t, t, k);
            if (!c.why && !c.hard)
                d_final_return(&c, t);
        } else {
            d_priv(&c, IROp::putpriv_any, t, D_ARG(0), k);
        }
        if (kind == 2)
            goto done;
    } else if (derived) {
        uint32_t t = d_temp(&c, 0);
        d_op(&c, IROp::initctor_any, t);
        d_vput(&c, t, JS_ATOM_this, 1);
        d_field_init(&c, t, 1);
    } else {
        d_op(&c, IROp::chkctor, IR_NO_REG);
        d_op(&c, IROp::ldthis, d_temp(&c, 0));
        D->uses_this = true;
        d_field_init(&c, d_temp(&c, 0), 1);
    }
    if (!c.why && !c.hard)
        d_ret_void(&c);
done:
    if (c.hard) {
        js_codegen_free(ctx, D, false);
        return -1;
    }
    if (c.why) {
        js_vm_note_codegen(NULL, c.why);
        js_codegen_free(ctx, D, false);
        return 0;
    }
    fd->codegen = D;
    return 0;
}

/* the function that defines the fields of a class: no source of its own, each initializer is read
   from where it appears in the class body (the marks that the parser recorded) */
static int js_codegen_fields(JSParseState *s, JSFunctionDef *fd, bool brand)
{
    JSContext *ctx = s->ctx;
    JSFunctionDef *pf = fd->parent;
    DCtx c;
    JSCodegen *D;
    JSParsePos endpos;
    const uint8_t *last_ptr = s->last_ptr;

    if (!js_codegen_eligible(ctx, fd))
        return 0;
    for (int i = 0; i < pf->field_mark_count; i++) {
    }
    D = (JSCodegen *)ctx->Mallocz(sizeof(*D));
    if (!D)
        return -1;
    memset(&c, 0, sizeof(c)); c.using_scope = -1;
    c.s = s; c.ctx = ctx; c.fd = fd; c.D = D;
    c.types = (fd->js_mode & JS_MODE_TYPES) != 0;
    c.cur_scope = fd->scope_level;
    c.next_scope = fd->scope_count0;
    c.bound_at = -1;
    c.child_it = fd->child_list.next;
    c.anon_at = -1;
    D->nargs = fd->arg_count;
    D->nlocals = fd->var_count;
    js_parse_get_pos(s, &endpos);
    s->cur_func = fd; /* constants go to the pool of the function */
    D->uses_home = true; /* the stack code of the class keeps a home object variable even without a brand */
    if (brand) {
        d_op(&c, IROp::ldthis, d_temp(&c, 0));
        D->uses_this = true;
        d_vget(&c, d_temp(&c, 1), JS_ATOM_home_object, 0);
        c.D->insts[c.D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
        D->uses_home = true;
        d_op(&c, IROp::addbrand_any, d_temp(&c, 0), d_temp(&c, 1));
    }
    for (int i = 0; i < pf->field_mark_count && !c.why && !c.hard; i++) {
        JSFunctionDef::JSFieldMark *m = &pf->field_marks[i];
        uint32_t t0 = d_temp(&c, 0), t1 = d_temp(&c, 1), t2 = d_temp(&c, 2);
        if (m->finit != fd)
            continue;
        d_op(&c, IROp::ldthis, t0);
        D->uses_this = true;
        if (m->is_dec_init) {
            uint32_t t3 = d_temp(&c, 3), t4 = d_temp(&c, 4), t5 = d_temp(&c, 5);
            d_dec_helper(&c, t3, js_dec_run_inits, 2);
            d_vget(&c, t4, m->dec_ctx, 0);
            c.D->insts[c.D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
            d_op(&c, IROp::mov_any, t5, t0);
            d_call(&c, IROp::call, t3, t3, IR_NO_REG, t4, 2);
            for (int k = 0; k < 6; k++)
                d_setty(&c, k, JSStaticType::JS_TYPE_NONE);
            continue;
        }
        if (m->is_block) {
            /* a static block: call its function with the class as this */
            JSFunctionDef *ch = d_take_child(&c);
            int prev;
            if (!ch || ch->parent_cpool_idx < 0 || ch->func_type != JSParseFunctionEnum::JS_PARSE_FUNC_CLASS_STATIC_INIT) {
                d_bail(&c, "static block function");
                break;
            }
            prev = d_push_scope(&c);
            d_k(&c, IROp::closure, t1, IR_NO_REG, d_const(&c, ConstKind::func, (uint64_t)ch->parent_cpool_idx));
            d_skip_child(&c, ch);
            d_op(&c, IROp::sethome_any, t1, t0); /* super.x in the block */
            d_call(&c, IROp::callm, t1, t1, t0, t2, 0);
            d_pop_scope(&c, prev);
            continue;
        }
        if (m->name == JS_ATOM_NULL)
            d_vget(&c, t1, m->var_name, 0);
        else if (m->is_private)
            d_vget(&c, t1, m->name, 0);
        c.anon_at = -1;
        if (m->init_ptr) {
            JSParsePos pos;
            pos.ptr = m->init_ptr; pos.got_lf = m->init_got_lf;
            if (js_parse_seek_token(s, &pos)) { c.hard = true; break; }
            if (!d_assign(&c, 2))
                break;
        } else {
            d_op(&c, IROp::ld_undef, t2);
        }
        for (int fi = 0; fi < m->fdec_count; fi++) {
            uint32_t t3 = d_temp(&c, 3), t4 = d_temp(&c, 4);
            uint32_t lskip = d_label(&c);
            d_vget(&c, t3, m->fdec[fi], 0);
            c.D->insts[c.D->ninsts - 1].argc = (uint32_t)JSStaticType::JS_TYPE_NONE;
            d_op(&c, IROp::isundefnull_any, D_BT, t3);
            d_jump(&c, IROp::jtrue_boolean, D_BT, lskip);
            d_op(&c, IROp::mov_any, t4, t2);
            d_call(&c, IROp::callm, t2, t3, t0, t4, 1);
            d_bind(&c, lskip);
        }
        if (m->name != JS_ATOM_NULL && !m->is_private) {
            d_name_anon(&c, 2, m->name);
            d_k(&c, IROp::deff_any, t0, t2, d_const(&c, ConstKind::atom, d_atom(&c, m->name)));
        } else {
            if (c.anon_at == c.D->ninsts && c.anon_d == 2)
                d_op(&c, IROp::setnamec_any, t2, t1);
            d_op(&c, m->is_private ? IROp::defpriv_any : IROp::defidx_any, t0, t1, t2);
        }
        c.anon_at = -1;
    }
    if (!c.why && !c.hard && c.child_it != &fd->child_list)
        d_bail(&c, "unconsumed function");
    if (!c.why && !c.hard)
        d_ret_void(&c);
    s->cur_func = pf;
    if (js_parse_seek_token(s, &endpos))
        c.hard = true;
    s->last_ptr = last_ptr;
    if (c.hard) {
        js_codegen_free(ctx, D, false);
        return -1;
    }
    if (c.why) {
        js_vm_note_codegen(NULL, c.why);
        js_codegen_free(ctx, D, false);
        return 0;
    }
    fd->codegen = D;
    return 0;
}

/* ---- phase 2 ---- */

static uint32_t d_map(uint32_t v, uint32_t ntemp0, uint32_t bt, uint32_t ti0, uint32_t tf0)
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

static int d_decode(const ResIns *t, int n, int *idx, int *op, int *chk)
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
    *idx = t[0].idx;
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

static void d_emit_check(IRFunc *f, uint32_t r, JSStaticType t, uint32_t ti0, uint32_t tf0)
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
static int js_codegen_build(JSContext *ctx, JSFunctionDef *fd)
{
    JSCodegen *D = fd->codegen;
    JSRuntime *rt = ctx->rt;
    RegAllocator al = { rt, js_vm_alloc_cb };
    IRFunc *f = NULL;
    uint32_t *labels = NULL;
    uint32_t nfixed, ntemp0, bt, ti0 = 0, tf0 = 0, privk = 0, privt = 0, thisreg = IR_NO_REG;
    const char *why = NULL;
    int ret = 0, fail_n = -1;

    if (!D)
        return 0;
    /* the variables that a direct eval can see live in closure cells */
    for (int i = 0; i < D->ninsts; i++) {
        DInst *in = &D->insts[i];
        if (in->kind == DK_PLAIN && (in->op == (uint16_t)IROp::evalcall_any || in->op == (uint16_t)IROp::evalapply_any)) {
            int sc = in->op == (uint16_t)IROp::evalcall_any ? (int)((uint32_t)in->imm >> 16) : in->imm;
            if (mark_eval_captured_variables(ctx, fd, sc) < 0)
                return -1;
        }
    }
    if (D->uses_this && fd->this_var_idx < 0) {
        /* the stack path creates the variable of 'this' when it resolves the names:
           make it now so the frame layout does not change afterwards */
        fd->this_var_idx = add_var_this(ctx, fd);
        if (fd->this_var_idx < 0)
            return -1;
    }
    if (fd->is_derived_class_constructor) {
        if (fd->this_var_idx < 0) {
            fd->this_var_idx = add_var_this(ctx, fd);
            if (fd->this_var_idx < 0)
                return -1;
        }
        if (D->uses_superctor) {
            if (fd->this_active_func_var_idx < 0) {
                fd->this_active_func_var_idx = add_var(ctx, fd, JS_ATOM_this_active_func);
                if (fd->this_active_func_var_idx < 0)
                    return -1;
            }
            if (fd->new_target_var_idx < 0) {
                fd->new_target_var_idx = add_var(ctx, fd, JS_ATOM_new_target);
                if (fd->new_target_var_idx < 0)
                    return -1;
            }
        }
    }
    if (D->uses_home && fd->home_object_var_idx < 0) {
        fd->home_object_var_idx = add_var(ctx, fd, JS_ATOM_home_object);
        if (fd->home_object_var_idx < 0)
            return -1;
    }
    if (fd->has_this_binding && D->uses_newtarget && fd->new_target_var_idx < 0) {
        fd->new_target_var_idx = add_var(ctx, fd, JS_ATOM_new_target);
        if (fd->new_target_var_idx < 0)
            return -1;
    }
    bool mapped_args = (D->uses_arguments || fd->arguments_var_idx >= 0) && !(fd->js_mode & JS_MODE_STRICT) && fd->has_simple_parameter_list;
    if (D->uses_arguments && fd->has_arguments_binding && fd->arguments_var_idx < 0 &&
        add_arguments_var(ctx, fd) < 0)
        return -1;
    if (mapped_args && fd->arguments_var_idx >= 0) {
        /* the arguments are implicitly captured: the object holds references to them */
        for (int i = 0; i < fd->arg_count; i++)
            if (capture_var(fd, &fd->args[i]))
                return -1;
    }
    if (D->uses_funcname && fd->is_func_expr && fd->func_var_idx < 0 &&
        add_func_var(ctx, fd, fd->func_name) < 0)
        return -1;
    /* the child functions may have added variables (this) at the end */
    if (fd->var_count < D->nlocals || fd->arg_count != D->nargs) {
        why = "variables changed";
        goto drop;
    }
    D->nlocals = fd->var_count;
    if (fd->arguments_arg_idx >= 0 && fd->arguments_var_idx < 0) {
        why = "implicit variable";
        goto drop;
    }
    f = (IRFunc *)ctx->Mallocz(sizeof(*f));
    if (!f)
        return -1;
    f->init(al);
    D->ir = f;
    nfixed = (uint32_t)(D->nargs + D->nlocals);
    for (uint32_t i = 0; i < nfixed; i++)
        f->new_reg(IRType::any);
    ntemp0 = nfixed;
    for (int i = 0; i < D->maxtemp; i++)
        f->new_reg(IRType::any);
    bt = f->new_reg(IRType::boolean);
    if (fd->js_mode & JS_MODE_TYPES) {
        ti0 = f->new_reg(IRType::i32);
        f->new_reg(IRType::i32);
        f->new_reg(IRType::i32);
        tf0 = f->new_reg(IRType::f64);
    }
    if (D->uses_priv) {
        privk = f->new_reg(IRType::any);
        privt = f->new_reg(IRType::any);
    }
    if (!(fd->js_mode & JS_MODE_STRICT)) {
        /* a primitive this is converted to an object once, not at each use */
        int nthis = 0;
        for (int i = 0; i < D->ninsts; i++)
            if (D->insts[i].kind == DK_PLAIN && D->insts[i].op == (uint16_t)IROp::ldthis)
                nthis++;
        bool shared = fd->this_var_idx >= 0 && !fd->is_derived_class_constructor &&
                      (fd->vars[fd->this_var_idx].is_captured || fd->has_eval_call);
        if (nthis > 1 || (nthis > 0 && shared))
            thisreg = f->new_reg(IRType::any);
    }
    for (int i = 0; i < D->nconsts; i++)
        f->add_const(D->consts[i].kind, D->consts[i].payload);
    labels = (uint32_t *)ctx->Malloc(((size_t)D->nlabels + 1) * sizeof(uint32_t));
    if (!labels) {
        ret = -1;
        goto drop_silent;
    }
    for (int i = 0; i < D->nlabels; i++)
        labels[i] = IR_NO_LABEL;

#define LBL(id) ((id) == IR_NO_LABEL ? IR_NO_LABEL : \
                 (labels[id] != IR_NO_LABEL ? labels[id] : (labels[id] = f->new_label())))

    /* the entry check of the typed arguments */
    f->cur_src_pc = 0;
    for (int i = 0; i < fd->arg_count && f->ok(); i++) {
        JSStaticType at = fd->args[i].var_type;
        if (at != JSStaticType::JS_TYPE_NONE)
            d_emit_check(f, (uint32_t)i, at, ti0, tf0);
    }

    if (fd->new_target_var_idx >= 0)
        f->emit_imm(IROp::special_any, (uint32_t)(D->nargs + fd->new_target_var_idx), IR_NO_REG,
                    (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_NEW_TARGET);
    if (fd->arguments_var_idx >= 0)
        f->emit_imm(IROp::special_any, (uint32_t)(D->nargs + fd->arguments_var_idx), IR_NO_REG,
                    (int32_t)(mapped_args ? OPSpecialObjectEnum::OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS
                                          : OPSpecialObjectEnum::OP_SPECIAL_OBJECT_ARGUMENTS));
    if (fd->arguments_var_idx >= 0 && fd->arguments_arg_idx >= 0)
        f->emit(IROp::mov_any, (uint32_t)(D->nargs + fd->arguments_arg_idx), (uint32_t)(D->nargs + fd->arguments_var_idx));
    if (fd->home_object_var_idx >= 0)
        f->emit_imm(IROp::special_any, (uint32_t)(D->nargs + fd->home_object_var_idx), IR_NO_REG,
                    (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_HOME_OBJECT);
    if (fd->this_active_func_var_idx >= 0)
        f->emit_imm(IROp::special_any, (uint32_t)(D->nargs + fd->this_active_func_var_idx), IR_NO_REG,
                    (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_THIS_FUNC);
    if (fd->func_var_idx >= 0)
        f->emit_imm(IROp::special_any, (uint32_t)(D->nargs + fd->func_var_idx), IR_NO_REG,
                    (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_THIS_FUNC);
    if (fd->var_object_idx >= 0)
        f->emit_imm(IROp::special_any, (uint32_t)(D->nargs + fd->var_object_idx), IR_NO_REG,
                    (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_VAR_OBJECT);
    if (fd->arg_var_object_idx >= 0)
        f->emit_imm(IROp::special_any, (uint32_t)(D->nargs + fd->arg_var_object_idx), IR_NO_REG,
                    (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_VAR_OBJECT);
    if (fd->this_var_idx >= 0 && fd->is_derived_class_constructor)
        f->emit(IROp::ld_uninit, (uint32_t)(D->nargs + fd->this_var_idx));
    else if (fd->this_var_idx >= 0 && (fd->vars[fd->this_var_idx].is_captured || fd->has_eval_call))
        f->emit(IROp::ldthis, (uint32_t)(D->nargs + fd->this_var_idx)); /* the closures read it */
    if (thisreg != IR_NO_REG) {
        if (fd->this_var_idx >= 0 && !fd->is_derived_class_constructor &&
            (fd->vars[fd->this_var_idx].is_captured || fd->has_eval_call))
            f->emit(IROp::mov_any, thisreg, (uint32_t)(D->nargs + fd->this_var_idx)); /* the same wrapper */
        else
            f->emit(IROp::ldthis, thisreg);
    }

    for (int n = 0; n < D->ninsts && f->ok(); n++) {
        DInst *in = &D->insts[n];
        fail_n = n;
        f->cur_src_pc = in->pos;
        switch (in->kind) {
        case DK_BIND:
            f->bind(LBL(in->label));
            break;
        case DK_USING: {
            uint32_t var = (uint32_t)D->nargs + (uint32_t)in->imm;
            if (in->imm < 0 || in->imm + 1 >= D->nlocals) { why = "variable index"; goto drop; }
            f->emit(in->c ? IROp::usingdispa_any : IROp::usingdisp_any, d_map(in->a, ntemp0, bt, ti0, tf0), var);
            break;
        }
        case DK_LEAVE: {
            int scope = in->imm;
            for (int vi = fd->scopes[scope].first; vi >= 0;) {
                JSVarDef *vd = &fd->vars[vi];
                if (vd->scope_level != scope)
                    break;
                if (vd->is_captured)
                    f->emit_imm(IROp::closeloc, (uint32_t)(D->nargs + vi), IR_NO_REG, vi);
                vi = vd->scope_next;
            }
            break;
        }
        case DK_SCOPE: {
            int scope = in->imm;
            if (scope == fd->body_scope) {
                /* the hoisted function declarations */
                for (int i = 0; i < fd->arg_count; i++)
                    if (fd->args[i].func_pool_idx >= 0)
                        f->emit_k(IROp::closure, (uint32_t)i, IR_NO_REG,
                                  f->add_const(ConstKind::func, (uint64_t)fd->args[i].func_pool_idx));
                for (int i = 0; i < fd->var_count; i++)
                    if (fd->vars[i].scope_level == 0 && fd->vars[i].func_pool_idx >= 0)
                        f->emit_k(IROp::closure, (uint32_t)(D->nargs + i), IR_NO_REG,
                                  f->add_const(ConstKind::func, (uint64_t)fd->vars[i].func_pool_idx));
            }
            uint32_t lmodnext = 0;
            if (scope == fd->body_scope && fd->is_eval) {
                if (fd->module) {
                    /* called with this true, a module only initialises its global declarations */
                    f->emit(IROp::ldthis, ntemp0);
                    f->emit_jump(IROp::jfalse_any, ntemp0, IR_NO_REG, lmodnext = f->new_label());
                }
                /* a lexical variable of the caller cannot be redeclared by a var of a direct eval */
                for (int gi = 0; gi < fd->global_var_count && fd->eval_type == JS_EVAL_TYPE_DIRECT; gi++) {
                    JSGlobalVar *hf = &fd->global_vars[gi];
                    for (int k = 0; k < fd->closure_var_count; k++) {
                        JSClosureVar *cv = &fd->closure_var[k];
                        if (cv->closure_type == JSClosureTypeEnum::JS_CLOSURE_GLOBAL_REF ||
                            cv->closure_type == JSClosureTypeEnum::JS_CLOSURE_GLOBAL_DECL ||
                            cv->closure_type == JSClosureTypeEnum::JS_CLOSURE_GLOBAL ||
                            cv->closure_type == JSClosureTypeEnum::JS_CLOSURE_MODULE_DECL ||
                            cv->closure_type == JSClosureTypeEnum::JS_CLOSURE_MODULE_IMPORT)
                            continue;
                        if (cv->var_name == hf->var_name) {
                            if (cv->is_lexical)
                                f->emit_k(IROp::throwerr, ntemp0, IR_NO_REG,
                                          f->add_const(ConstKind::atom, (uint64_t)hf->var_name | ((uint64_t)JS_THROW_VAR_REDECL << 32)));
                            break;
                        }
                        if (cv->var_name == JS_ATOM__var_ || cv->var_name == JS_ATOM__arg_var_)
                            continue;
                    }
                }
                /* the hoisted global variables and functions */
                for (int gi = 0; gi < fd->global_var_count; gi++) {
                    JSGlobalVar *hf = &fd->global_vars[gi];
                    int cvi = -1;
                    bool has_var_obj = false, force_init = hf->force_init;
                    for (int k = 0; k < fd->closure_var_count && cvi < 0; k++) {
                        JSAtom vn = fd->closure_var[k].var_name;
                        if (vn == hf->var_name) {
                            force_init = false;
                            cvi = k;
                        } else if (vn == JS_ATOM__var_ || vn == JS_ATOM__arg_var_) {
                            has_var_obj = true; force_init = true;
                            cvi = k;
                        }
                    }
                    if (cvi < 0) { why = "global variable closure"; break; }
                    if (hf->cpool_idx >= 0) {
                        f->emit_k(IROp::closure, ntemp0 + 1, IR_NO_REG,
                                  f->add_const(ConstKind::func, (uint64_t)hf->cpool_idx));
                        if (hf->var_name == JS_ATOM__default_) /* the name of a default export function */
                            f->emit_k(IROp::setname_any, ntemp0 + 1, IR_NO_REG, f->add_const(ConstKind::atom, (uint64_t)JS_ATOM_default));
                    } else if (force_init) {
                        f->emit(IROp::ld_undef, ntemp0 + 1);
                    } else {
                        continue;
                    }
                    if (!has_var_obj) {
                        f->emit_imm(IROp::setcv_any, ntemp0 + 1, IR_NO_REG, cvi);
                    } else {
                        f->emit_imm(IROp::getcv_any, ntemp0, IR_NO_REG, cvi);
                        f->emit_k(IROp::deff_any, ntemp0, ntemp0 + 1,
                                  f->add_const(ConstKind::atom, (uint64_t)hf->var_name));
                    }
                }
                if (fd->module) {
                    f->emit(IROp::ld_undef, ntemp0);
                    f->emit(IROp::retasync, ntemp0);
                    f->bind(lmodnext);
                }
            }
            for (int vi = fd->scopes[scope].first; vi >= 0;) {
                JSVarDef *vd = &fd->vars[vi];
                if (vd->scope_level != scope)
                    break;
                if (vi != fd->arguments_arg_idx) {
                    if (vd->var_kind == JSVarKindEnum::JS_VAR_FUNCTION_DECL ||
                        vd->var_kind == JSVarKindEnum::JS_VAR_NEW_FUNCTION_DECL) {
                        f->emit_k(IROp::closure, nfixed - (uint32_t)D->nlocals + (uint32_t)vi, IR_NO_REG,
                                  f->add_const(ConstKind::func, (uint64_t)vd->func_pool_idx));
                    } else {
                        f->emit(IROp::ld_uninit, nfixed - (uint32_t)D->nlocals + (uint32_t)vi);
                    }
                }
                vi = vd->scope_next;
            }
            break;
        }
        case DK_VGET: case DK_VPUT: {
            DynBuf bc;
            LabelSlot ls;
            int idx = 0, op = 0, kind, scope_op, chk = 0;
            bool is_put = in->kind == DK_VPUT;
            JSAtom atom = (JSAtom)in->imm;
            uint32_t reg = d_map(in->a, ntemp0, bt, ti0, tf0);
            int nvars_before = fd->var_count;
            int r;

            bool get_ref = !is_put && in->thisreg == 2;
            bool del = !is_put && in->c == 2;
            bool mkref = !is_put && in->c == 3; /* a reference: the object in reg, the key in reg + 1 */
            if (mkref)
                scope_op = OP_scope_make_ref;
            else if (del)
                scope_op = OP_scope_delete_var;
            else if (is_put)
                scope_op = in->c == 1 ? OP_scope_put_var_init : OP_scope_put_var;
            else
                scope_op = get_ref ? OP_scope_get_ref : in->c == 1 ? OP_scope_get_var_undef : OP_scope_get_var;
            memset(&ls, 0, sizeof(ls));
            js_dbuf_init(ctx, &bc);
            r = resolve_scope_var(ctx, fd, atom, (int)in->b, scope_op, &bc, Span<uint8_t>(), &ls, 0);
            const ResIns *tb = (const ResIns *)(const void *)bc.buf;
            int tl = r < 0 ? 0 : (int)(bc.size / sizeof(ResIns)), wpos = 0;
            uint32_t lend = IR_NO_LABEL;
            if (r >= 0) {
                /* tests of with objects: [get_loc|get_var_ref idx; with_xxx_var atom label flag]* then the access */
                uint32_t sc = reg + 1;
                while (wpos + 2 <= tl && (tb[wpos].op == OP_get_loc || tb[wpos].op == OP_get_var_ref) &&
                       (tb[wpos + 1].op == OP_with_get_var || tb[wpos + 1].op == OP_with_put_var ||
                        tb[wpos + 1].op == OP_with_get_ref || tb[wpos + 1].op == OP_with_delete_var ||
                        tb[wpos + 1].op == OP_with_make_ref)) {
                    int widx = tb[wpos].idx, wop = tb[wpos + 1].op;
                    uint32_t obj = (is_put || get_ref || del) ? sc : reg;
                    uint32_t lnot;
                    if (mkref != (wop == OP_with_make_ref) || in->a >= 0x100) {
                        why = "with access";
                        goto drop;
                    }
                    if (mkref) {
                        /* the binding is resolved now; its key is kept for the store */
                        if (tb[wpos].op == OP_get_loc) {
                            if (widx >= D->nlocals) { why = "variable index"; goto drop; }
                            f->emit(IROp::mov_any, obj, (uint32_t)D->nargs + (uint32_t)widx);
                        } else {
                            if (widx >= fd->closure_var_count) { why = "closure index"; goto drop; }
                            f->emit_imm(IROp::getcv_any, obj, IR_NO_REG, widx);
                        }
                        if (lend == IR_NO_LABEL)
                            lend = f->new_label();
                        lnot = f->new_label();
                        f->emit_k(IROp::withhas_any, bt, obj, f->add_const(ConstKind::atom, (uint64_t)atom | ((uint64_t)tb[wpos + 1].flag << 32)));
                        f->emit_jump(IROp::jfalse_boolean, bt, IR_NO_REG, lnot);
                        f->emit_k(IROp::ldk_any, reg + 1, IR_NO_REG, f->add_const(ConstKind::value, ir_val(IR_VAL_ATOM, (uint64_t)atom)));
                        f->emit_jump(IROp::jmp, IR_NO_REG, IR_NO_REG, lend);
                        f->bind(lnot);
                        wpos += 2;
                        continue;
                    }
                    if (in->a >= 0x100 || (is_put ? wop != OP_with_put_var : get_ref ? wop != OP_with_get_ref : del ? wop != OP_with_delete_var : wop != OP_with_get_var)) {
                        why = "with access";
                        goto drop;
                    }
                    if (tb[wpos].op == OP_get_loc) {
                        if (widx >= D->nlocals) { why = "variable index"; goto drop; }
                        f->emit(IROp::mov_any, obj, (uint32_t)D->nargs + (uint32_t)widx);
                    } else {
                        if (widx >= fd->closure_var_count) { why = "closure index"; goto drop; }
                        f->emit_imm(IROp::getcv_any, obj, IR_NO_REG, widx);
                    }
                    if (lend == IR_NO_LABEL)
                        lend = f->new_label();
                    lnot = f->new_label();
                    f->emit_k(IROp::withhas_any, bt, obj, f->add_const(ConstKind::atom, (uint64_t)atom | ((uint64_t)tb[wpos + 1].flag << 32)));
                    f->emit_jump(IROp::jfalse_boolean, bt, IR_NO_REG, lnot);
                    {
                        uint32_t kc = f->add_const(ConstKind::atom, (uint64_t)atom);
                        if (is_put)
                            f->emit_k(IROp::withput_any, obj, reg, kc);
                        else if (get_ref)
                            f->emit_k(IROp::withref_any, reg, obj, kc);
                        else if (del) {
                            f->emit_k(IROp::ldk_any, reg, IR_NO_REG, f->add_const(ConstKind::value, ir_val(IR_VAL_ATOM, (uint64_t)atom)));
                            f->emit(IROp::delete_any, bt, obj, reg);
                            f->emit(IROp::box_boolean, reg, bt);
                        }
                        else
                            f->emit_k(IROp::withget_any, reg, reg, kc);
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
            if (del && r >= 0 && fd->var_count == nvars_before) {
                if (tl - wpos == 1 && tb[wpos].op == OP_push_false) {
                    f->emit_k(IROp::ldk_any, reg, IR_NO_REG, f->add_const(ConstKind::value, ir_val(IR_VAL_BOOL, 0)));
                    dbuf_free(&bc);
                    if (lend != IR_NO_LABEL)
                        f->bind(lend);
                    break;
                }
                if (tl - wpos == 1 && tb[wpos].op == OP_delete_var) {
                    f->emit_k(IROp::delglobal, reg, IR_NO_REG, f->add_const(ConstKind::atom, (uint64_t)tb[wpos].atom));
                    dbuf_free(&bc);
                    if (lend != IR_NO_LABEL)
                        f->bind(lend);
                    break;
                }
            }
            if (mkref && r >= 0 && fd->var_count == nvars_before) {
                /* the reference of a variable that is not in a with object */
                int rk = -1;
                uint32_t kc = 0;
                if (tl - wpos == 1 && (tb[wpos].op == OP_make_loc_ref || tb[wpos].op == OP_make_arg_ref || tb[wpos].op == OP_make_var_ref_ref)) {
                    uint32_t mode = tb[wpos].op == OP_make_loc_ref ? 0 : tb[wpos].op == OP_make_arg_ref ? 1 : 2;
                    kc = f->add_const(ConstKind::atom, (uint64_t)tb[wpos].atom | ((uint64_t)((mode << 16) | tb[wpos].idx) << 32));
                    rk = 0;
                } else if (tl - wpos == 1 && tb[wpos].op == OP_make_var_ref) {
                    kc = f->add_const(ConstKind::atom, (uint64_t)tb[wpos].atom);
                    rk = 1;
                }
                if (rk >= 0) {
                    f->emit_k(rk == 0 ? IROp::makeref_any : IROp::makegref_any, reg, IR_NO_REG, kc);
                    dbuf_free(&bc);
                    if (lend != IR_NO_LABEL)
                        f->bind(lend);
                    break;
                }
            }
            kind = r < 0 ? DR_NONE : d_decode(tb + wpos, tl - wpos, &idx, &op, &chk);
            int dbg_op = tl > wpos ? (int)tb[wpos].op : -1, dbg_len = tl - wpos;
            uint32_t terr_atom = 0; int terr_type = 0;
            if (dbg_len == 1 && dbg_op == OP_throw_error) { terr_atom = tb[wpos].atom; terr_type = tb[wpos].flag; }
            dbuf_free(&bc);
            if (r < 0) {
                ret = -1;
                goto drop_silent;
            }
            if (fd->var_count == nvars_before && kind == DR_NONE && is_put && dbg_len == 1 && dbg_op == OP_drop) {
                if (lend != IR_NO_LABEL)
                    f->bind(lend);
                break;  /* a store which is silently ignored */
            }
            if (fd->var_count == nvars_before && kind == DR_NONE && dbg_len == 1 && dbg_op == OP_throw_error &&
                terr_atom == (uint32_t)atom) {
                uint32_t kc = f->add_const(ConstKind::atom, (uint64_t)atom | ((uint64_t)terr_type << 32));
                f->emit_k(IROp::throwerr, reg, IR_NO_REG, kc);
                if (lend != IR_NO_LABEL)
                    f->bind(lend);
                break;
            }
            if (kind == DR_NONE || fd->var_count != nvars_before) {
                if (rt->dump_ir) { char ab[64]; jspal_printf(rt->pal, "DVAR op=%d len=%d nv=%d/%d atom=%s ft=%d\n", dbg_op, dbg_len, fd->var_count, nvars_before, JS_AtomGetStr(ctx, ab, (int)sizeof(ab), atom), (int)fd->func_type); }
                why = "unsupported variable form";
                goto drop;
            }
            if (chk && (!is_put || (kind != DR_LOC && kind != DR_LOC_CHECK && kind != DR_ARG))) {
                why = "check of a store";
                goto drop;
            }
            if (!is_put && (kind == DR_LOC || kind == DR_LOC_CHECK || kind == DR_ARG)) {
                /* the resolver must find the variable the types were computed for */
                JSStaticType vt = kind == DR_ARG ? (idx < fd->arg_count ? fd->args[idx].var_type : JSStaticType::JS_TYPE_NONE)
                                                 : (idx < fd->var_count ? fd->vars[idx].var_type : JSStaticType::JS_TYPE_NONE);
                if ((uint32_t)vt != in->argc) {
                    why = "variable type";
                    goto drop;
                }
            } else if (!is_put && (uint32_t)in->argc != (uint32_t)JSStaticType::JS_TYPE_NONE) {
                why = "variable type";
                goto drop;
            }
            if (in->kind == DK_VGET && in->thisreg == 1 && (fd->js_mode & JS_MODE_TYPES)) {
                /* a call target: the signature assumed when the call was emitted
                   (its result type) must be the one of the variable found here */
                /* a call emitted untyped (signature not known yet: recursion, a function
                   declared later) is sound, the callee checks its own arguments */
                if (in->sig && d_actual_sig(fd, kind, idx) != in->sig) {
                    why = "typed callee";
                    goto drop;
                }
            }
            if (chk)
                d_emit_check(f, reg, (JSStaticType)chk, ti0, tf0);
            if (kind == DR_LOC || kind == DR_LOC_CHECK) {
                if (idx >= D->nlocals) { why = "variable index"; goto drop; }
                uint32_t var = (uint32_t)D->nargs + (uint32_t)idx;
                if (kind == DR_LOC_CHECK)
                    f->emit_imm(op == OP_put_loc_check_init ? IROp::chkuninit_any : IROp::chkinit_any, var, IR_NO_REG, idx);
                if (is_put)
                    f->emit(IROp::mov_any, var, reg);
                else
                    f->emit(IROp::mov_any, reg, var);
            } else if (kind == DR_ARG) {
                if (idx >= D->nargs) { why = "argument index"; goto drop; }
                if (is_put)
                    f->emit(IROp::mov_any, (uint32_t)idx, reg);
                else
                    f->emit(IROp::mov_any, reg, (uint32_t)idx);
            } else if (kind == DR_CV) {
                if (idx >= fd->closure_var_count) { why = "closure index"; goto drop; }
                f->emit_imm(is_put ? IROp::setcv_any : IROp::getcv_any, reg, IR_NO_REG, idx);
            } else if (kind == DR_CV_CHECK) {
                if (idx >= fd->closure_var_count) { why = "closure index"; goto drop; }
                f->emit_imm(!is_put ? IROp::getcvchk_any : op == OP_put_var_ref_check ? IROp::setcvchk_any : IROp::setcvinit_any,
                            reg, IR_NO_REG, idx);
            } else {
                if (idx >= fd->closure_var_count) { why = "closure index"; goto drop; }
                uint32_t kc = f->add_const(ConstKind::atom,
                                           (uint64_t)fd->closure_var[idx].var_name | ((uint64_t)idx << 32));
                IROp gop = is_put ? (op == OP_put_var_init ? IROp::stglobinit : IROp::stglobal) :
                            op == OP_get_var_undef ? IROp::ldglobal_undef : IROp::ldglobal;
                f->emit_k(gop, reg, IR_NO_REG, kc);
            }
            if (lend != IR_NO_LABEL)
                f->bind(lend);
            break;
        }
        default: {
            IROp rop = (IROp)in->op;
            uint32_t a = d_map(in->a, ntemp0, bt, ti0, tf0), b = d_map(in->b, ntemp0, bt, ti0, tf0),
                     cc = d_map(in->c, ntemp0, bt, ti0, tf0);
            if (in->kind == DK_PLAIN && rop == IROp::ldthis && thisreg != IR_NO_REG) {
                f->emit(IROp::mov_any, a, thisreg);
                break;
            }
            if (in->kind == DK_PLAIN && (rop == IROp::evalcall_any || rop == IROp::evalapply_any)) {
                /* the scope becomes the index of its first variable */
                bool call = rop == IROp::evalcall_any;
                int sc = call ? (int)((uint32_t)in->imm >> 16) : in->imm;
                uint32_t first = (uint16_t)(fd->scopes[sc].first - ARG_SCOPE_END);
                f->emit_imm(rop, a, IR_NO_REG, call ? (int32_t)(((uint32_t)in->imm & 0xffff) | (first << 16)) : (int32_t)first);
                break;
            }
            if (in->kind == DK_PLAIN && in->k != IR_NO_REG &&
                (rop == IROp::getpriv_any || rop == IROp::putpriv_any || rop == IROp::privin_any)) {
                BOOL is_ref;
                JSVarKindEnum vk;
                JSAtom atom = (JSAtom)D->consts[in->k].payload;
                int pidx = resolve_scope_private_field1(ctx, &is_ref, &vk, fd, atom, in->imm);
                if (pidx < 0) { ret = -1; goto drop_silent; }
                if (is_ref ? pidx >= fd->closure_var_count : pidx >= D->nlocals) { why = "private name index"; goto drop; }
                if (is_ref)
                    f->emit_imm(IROp::getcv_any, privk, IR_NO_REG, pidx);
                else
                    f->emit(IROp::mov_any, privk, (uint32_t)D->nargs + (uint32_t)pidx);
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
                        f->emit_call(IROp::callm, a, privk, b, NULL, 0);
                        break;
                    case JSVarKindEnum::JS_VAR_PRIVATE_SETTER:
                        f->emit_k(IROp::throwerr, a, IR_NO_REG, terr);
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
                        f->emit_k(IROp::throwerr, a, IR_NO_REG, terr);
                        break;
                    case JSVarKindEnum::JS_VAR_PRIVATE_SETTER:
                    case JSVarKindEnum::JS_VAR_PRIVATE_GETTER_SETTER: {
                        JSAtom sn = get_private_setter_name(ctx, atom);
                        BOOL ref2;
                        JSVarKindEnum vk2;
                        int sidx;
                        if (sn == JS_ATOM_NULL) { ret = -1; goto drop_silent; }
                        sidx = resolve_scope_private_field1(ctx, &ref2, &vk2, fd, sn, in->imm);
                        ctx->FreeAtom(sn);
                        if (sidx < 0) { ret = -1; goto drop_silent; }
                        if (ref2 ? sidx >= fd->closure_var_count : sidx >= D->nlocals) { why = "private name index"; goto drop; }
                        if (ref2)
                            f->emit_imm(IROp::getcv_any, privk, IR_NO_REG, sidx);
                        else
                            f->emit(IROp::mov_any, privk, (uint32_t)D->nargs + (uint32_t)sidx);
                        f->emit(IROp::chkbrand_any, a, privk);
                        {
                            uint32_t av[1] = { b };
                            f->emit_call(IROp::callm, privt, privk, a, av, 1);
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
                f->emit_imm(rop, a, b, in->imm);
                break;
            case InstClass::RK: case InstClass::RRK:
                f->emit_k(rop, a, b, in->k);
                break;
            case InstClass::J: case InstClass::RJ: case InstClass::RRJ:
                f->emit_jump(rop, a, b, LBL(in->label));
                break;
            case InstClass::CALL: {
                uint32_t argv[1024];
                if (in->argc > 1024) { why = "too many arguments"; goto drop; }
                for (uint32_t i = 0; i < in->argc; i++)
                    argv[i] = ntemp0 + D->args[in->args_off + i];
                f->emit_call(rop, a, d_map(in->callee, ntemp0, bt, ti0, tf0), d_map(in->thisreg, ntemp0, bt, ti0, tf0),
                             argv, in->argc);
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
    ctx->Free(labels);
    if (!f->ok()) {
        if (rt->dump_ir) jspal_printf(rt->pal, "DIRERR %s kind=%d op=%s\n", f->error ? f->error : "?", fail_n >= 0 ? (int)D->insts[fail_n].kind : -1, fail_n >= 0 ? op_info(D->insts[fail_n].op).name : "-");
        js_vm_note_codegen(NULL, "ir error");
        D->ir->destroy();
        ctx->Free(D->ir);
        D->ir = NULL;
        goto dropped;
    }
    return 0;

 drop:
    js_vm_note_codegen(NULL, why ? why : "dropped");
 drop_silent:
    ctx->Free(labels);
    if (D->ir) {
        D->ir->destroy();
        ctx->Free(D->ir);
        D->ir = NULL;
    }
 dropped:
    js_codegen_free(ctx, D, false);
    fd->codegen = NULL;
    return ret;
}

/* Called while the line table slots of the stack bytecode are alive: the
   source offsets recorded in the IR become stack bytecode offsets so the
   backtrace and the line lookups work like they do for converted code. */
