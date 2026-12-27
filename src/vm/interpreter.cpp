/*
 * Register VM interpreter (any-only subset).
 *
 * A bytecode function is converted on its first call: the stack bytecode goes
 * through stack2reg(), the register code is encoded and checked by
 * verify_function(), then predecoded into fixed-size instructions. The result is
 * cached in JSFunctionBytecode::vm_code. A function the converter cannot
 * handle is marked unsupported and keeps running on the stack interpreter.
 *
 * Frame layout: regs[0, arg_count) are the arguments, then the local
 * variables, then the converted stack slots and temporaries, so closures can
 * point their variable references at the frame exactly as they do for the
 * stack interpreter. After the registers comes a staging area for call
 * arguments, then the variable reference table.
 *
 * Register ownership: `any` registers own a reference (or hold a value
 * without one). Operands are borrowed by every operation; `take_any` is the
 * only operation that moves a reference. Boolean registers hold a plain
 * boolean value. Every register starts as undefined, so the frame teardown
 * frees all of them unconditionally.
 *
 * This file is part of the quickjs.cpp unity build.
 */
#include "vm/inst.h"
#include "vm/verify.h"
#include "compiler/ir.h"
#include "compiler/ir.h"
#include "compiler/optimize.h"
#include "compiler/typeprop.h"

enum JSRegState {
    JS_VM_UNTRIED = 0,
    JS_VM_READY = 1,
    JS_VM_UNSUPPORTED = 2,
};

/* predecoded instruction */
struct RXInst {
    uint16_t op;
    uint16_t a, b, c;
    int32_t x;  /* constant, immediate, atom or jump target (instruction index) */
    int32_t y;  /* second constant: stack opcode for slow paths, closure index
                   for globals, argument count for calls */
};

/* constant loads are split by kind when predecoding */
enum {
    RX_LDK_INT = (uint16_t)IROp::count,
    RX_LDK_CPOOL,
    RX_LDK_BOOL,
    RX_LDK_ATOM,
    RX_LDK_EMPTY,
};

/* inline cache of a getf/setf site. The cache holds a reference on the shapes
   it names: a shared (hashed) shape that has more than one reference is never
   modified in place, so a hit on the shape pointer proves the property layout.
   The collector sees these references through js_vm_mark(). */
enum { JS_VM_IC_EMPTY = 0, JS_VM_IC_OWN, JS_VM_IC_PROTO, JS_VM_IC_OFF, JS_VM_IC_ADD };
struct RegIC {
    JSShape *sh;       /* receiver shape, NULL when empty or off */
    JSShape *hsh;      /* shape of the prototype that holds the property */
    uint32_t idx;      /* property index in the holder */
    uint8_t kind;
    uint8_t misses;
};

struct JSVMCode {
    RegIC *ics;
    uint32_t nics;
    RXInst *insts;
    uint32_t ninsts;
    uint16_t *args;      /* argument registers of all calls */
    uint32_t *src_pc;    /* stack bytecode offset of each instruction */
    uint32_t nregs;
    uint32_t max_argc;
    bool keep_argv;      /* builds an arguments object: the caller keeps its argument array */
};

#define RO(name) ((uint16_t)IROp::name)

#ifdef JS_VM_PROFILE
/* Profiling build only (-DJS_VM_PROFILE): sampled time per opcode (including the C
   helpers an opcode calls). Add -DJS_VM_PROFILE_COUNTS for dynamic opcode counts and
   opcode pairs (slower: the counters disturb the timings). */
#include <windows.h>
#define PROF_N 1024
static uint64_t prof_cnt[PROF_N];
static uint32_t prof_pair[PROF_N][PROF_N];
static uint64_t prof_ticks[PROF_N + 1];
static uint64_t prof_calls;
static volatile uint32_t prof_cur = PROF_N;
static uint32_t prof_prev;
static volatile int prof_stop;
static int prof_started;

static DWORD WINAPI prof_sampler(LPVOID)
{
    LARGE_INTEGER f, t, next;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&next);
    while (!prof_stop) {
        next.QuadPart += f.QuadPart / 20000; /* 50 us */
        do { QueryPerformanceCounter(&t); } while (t.QuadPart < next.QuadPart && !prof_stop);
        prof_ticks[prof_cur]++;
    }
    return 0;
}
static inline void prof_hit(uint32_t o)
{
    if (unlikely(!prof_started)) {
        prof_started = 1;
        CreateThread(NULL, 0, prof_sampler, NULL, 0, NULL);
    }
    prof_cur = o;
#ifdef JS_VM_PROFILE_COUNTS
    if (o < PROF_N) {
        prof_cnt[o]++;
        prof_pair[prof_prev][o]++;
        prof_prev = o;
    }
#endif
}
static const char *prof_name(uint32_t o)
{
    static const char *const ldk[] = { "ldk_int", "ldk_cpool", "ldk_bool", "ldk_atom", "ldk_empty" };
    if (o < (uint32_t)IROp::count)
        return op_table[o].name;
    if (o - (uint32_t)IROp::count < 5)
        return ldk[o - (uint32_t)IROp::count];
    if (o >= 1000 && o < 1010) {
        static const char *const v[] = { "[call prologue]", "[call epilogue]", "[getf slow]", "[setf slow]", "[call non-bytecode]", "[ldglobal slow]", "[prologue: args+init]", "[epilogue: free regs]", "[prologue: frame setup]", "[unused]" };
        return v[o - 1000];
    }
    return "?";
}
static void prof_dump(JSPal *pal)
{
    uint64_t tot = 0, ttot = 0;
    uint32_t i, j, k;
    prof_stop = 1;
    for (i = 0; i < PROF_N; i++) { tot += prof_cnt[i]; }
    for (i = 0; i <= PROF_N; i++) { ttot += prof_ticks[i]; }
    jspal_printf(pal, "\nprofile: %llu instructions, %llu samples (50us)\n", (unsigned long long)tot, (unsigned long long)ttot);
    jspal_printf(pal, "%-18s %12s %6s %8s %6s %8s\n", "op", "count", "%", "samples", "%t", "t/inst");
    for (k = 0; k < 30; k++) {
        uint64_t best = 0; uint32_t bi = PROF_N;
        for (i = 0; i < PROF_N; i++)
            if (prof_ticks[i] > best) { best = prof_ticks[i]; bi = i; }
        if (bi == PROF_N) break;
        jspal_printf(pal, "%-18s %12llu %5.1f%% %8llu %5.1f%% %8.2f\n", prof_name(bi), (unsigned long long)prof_cnt[bi],
                     100.0 * prof_cnt[bi] / (tot ? tot : 1), (unsigned long long)best, 100.0 * best / (ttot ? ttot : 1),
                     prof_cnt[bi] ? best * 50000.0 / prof_cnt[bi] : 0.0);
        prof_ticks[bi] = 0;
    }
    jspal_printf(pal, "\ntop opcode pairs (previous -> next):\n");
    for (k = 0; k < 30; k++) {
        uint32_t best = 0, bi = 0, bj = 0;
        for (i = 0; i < PROF_N; i++)
            for (j = 0; j < PROF_N; j++)
                if (prof_pair[i][j] > best) { best = prof_pair[i][j]; bi = i; bj = j; }
        if (!best) break;
        jspal_printf(pal, "%-18s -> %-18s %12u %5.1f%%\n", prof_name(bi), prof_name(bj), best, 100.0 * best / (tot ? tot : 1));
        prof_pair[bi][bj] = 0;
    }
    jspal_printf(pal, "calls: %llu\n", (unsigned long long)prof_calls);
}
#define PROF_HIT(o) prof_hit(o)
#define PROF_SET(o) (prof_cur = (o))
#else
#define PROF_SET(o) ((void)0)
#define PROF_HIT(o) ((void)0)
#endif


static void *js_vm_alloc_cb(void *opaque, void *ptr, size_t size)
{
    JSRuntime *rt = (JSRuntime *)opaque;
    if (size == 0) {
        if (ptr)
            rt->Free(ptr);
        return NULL;
    }
    if (!ptr)
        return rt->Malloc(size);
    return rt->Realloc(ptr, size);
}

/* handlers make every instruction of a try region an edge to the handler: the
   optimisation passes do not model it, so such functions are left unoptimised */
static bool js_vm_has_try(const IRFunc &f)
{
    for (uint32_t i = 0; i < f.ninsts; i++)
        if (f.insts[i].op == (uint16_t)IROp::settry ||
            f.insts[i].op == (uint16_t)IROp::forof_start ||
            f.insts[i].op == (uint16_t)IROp::forawait_start ||
            f.insts[i].op == (uint16_t)IROp::evalcall_any ||
            f.insts[i].op == (uint16_t)IROp::evalapply_any ||
            f.insts[i].op == (uint16_t)IROp::makeref_any ||
            f.insts[i].op == (uint16_t)IROp::forof_next ||
            f.insts[i].op == (uint16_t)IROp::arrpush ||
            f.insts[i].op == (uint16_t)IROp::arrappend ||
            f.insts[i].op == (uint16_t)IROp::applyfn ||
            f.insts[i].op == (uint16_t)IROp::susp ||
            f.insts[i].op == (uint16_t)IROp::ginit ||
            f.insts[i].op == (uint16_t)IROp::defclass_any ||
            f.insts[i].op == (uint16_t)IROp::defmethod_any ||
            f.insts[i].op == (uint16_t)IROp::putsuperval_any ||
            f.insts[i].op == (uint16_t)IROp::getsuperval_any)
            return true;
    return false;
}

static void js_vm_free_code(JSRuntime *rt, JSVMCode *rc)
{
    if (!rc)
        return;
    for (uint32_t i = 0; i < 2 * rc->nics; i++) {
        rt->FreeShapeNull(rc->ics[i].sh);
        rt->FreeShapeNull(rc->ics[i].hsh);
    }
    rt->Free(rc->ics);
    rt->Free(rc->insts);
    rt->Free(rc->args);
    rt->Free(rc->src_pc);
    rt->Free(rc);
}

/* the collector: the shapes named by the inline caches are children of the bytecode */
static void js_vm_mark(JSRuntime *rt, JSFunctionBytecode *b, JS_MarkFunc *mark_func)
{
    JSVMCode *rc = b->vm_code;
    if (!rc)
        return;
    for (uint32_t i = 0; i < 2 * rc->nics; i++) {
        if (rc->ics[i].sh)
            mark_func(rt, &rc->ics[i].sh->header);
        if (rc->ics[i].hsh)
            mark_func(rt, &rc->ics[i].hsh->header);
    }
}

static void js_vm_free(JSRuntime *rt, JSFunctionBytecode *b)
{
    js_vm_free_code(rt, b->vm_code);
    b->vm_code = NULL;
    b->vm_state = JS_VM_UNTRIED;
}

/* map the stack opcode used by the slow paths */
static int js_vm_slow_opcode(IROp op)
{
    switch (op) {
    case IROp::add_any: return OP_add;
    case IROp::sub_any: return OP_sub;
    case IROp::mul_any: return OP_mul;
    case IROp::div_any: return OP_div;
    case IROp::mod_any: return OP_mod;
    case IROp::pow_any: return OP_pow;
    case IROp::band_any: return OP_and;
    case IROp::bor_any: return OP_or;
    case IROp::bxor_any: return OP_xor;
    case IROp::shl_any: return OP_shl;
    case IROp::sar_any: return OP_sar;
    case IROp::neg_any: return OP_neg;
    case IROp::plus_any: return OP_plus;
    case IROp::inc_any: return OP_inc;
    case IROp::dec_any: return OP_dec;
    case IROp::lt_any: return OP_lt;
    case IROp::le_any: return OP_lte;
    case IROp::gt_any: return OP_gt;
    case IROp::ge_any: return OP_gte;
    default: return 0;
    }
}

struct JSVMStats {
    uint32_t ready, s2r_fail, verify_fail, predecode_fail, other_fail;
    uint32_t opt_replaced, opt_removed, opt_skipped;
    uint64_t calls_reg, calls_stack;
    uint32_t s2r_ops[512];
    uint32_t pd_ops[512];
    uint32_t codegen_ready, codegen_fallback, codegen_dropped;
    const char *last_why;
    struct { const char *why; uint32_t n; } codegen_why[48];
    int ncodegen_why;
};
static JSVMStats js_vm_stats;

/* a function the direct emitter gave up on, with the reason */
static void js_vm_note_codegen(void *, const char *why)
{
    JSVMStats &st = js_vm_stats;
    st.codegen_dropped++;
    st.last_why = why;
    for (int i = 0; i < st.ncodegen_why; i++) {
        if (st.codegen_why[i].why == why || !strcmp(st.codegen_why[i].why, why)) {
            st.codegen_why[i].n++;
            return;
        }
    }
    if (st.ncodegen_why < 48) {
        st.codegen_why[st.ncodegen_why].why = why;
        st.codegen_why[st.ncodegen_why].n = 1;
        st.ncodegen_why++;
    }
}

/* Predecode verified register code. Returns NULL if an operation is not
   implemented by this interpreter or the code is malformed. */
static JSVMCode *js_vm_predecode(JSRuntime *rt, const IRFunc &f,
                                   const uint32_t *words, uint32_t nwords)
{
    JSVMCode *rc = NULL;
    uint32_t *wordidx = NULL;
    uint32_t pos, n, ninsts = 0, nargs_total = 0, max_argc = 0;
    uint32_t nics = 0;
    Inst in;
    bool ok = false;

    wordidx = (uint32_t *)rt->Malloc(((size_t)nwords + 1) * sizeof(uint32_t));
    rc = (JSVMCode *)rt->Mallocz(sizeof(*rc));
    if (!wordidx || !rc)
        goto done;
    for (pos = 0; pos <= nwords; pos++)
        wordidx[pos] = 0xffffffffu;
    for (pos = 0; pos < nwords;) {
        n = inst_decode(words + pos, nwords - pos, &in);
        if (!n)
            goto done;
        wordidx[pos] = ninsts++;
        if (in.op == RO(getf_any) || in.op == RO(setf_any))
            nics++;
        if (op_info(in.op).cls == InstClass::CALL) {
            nargs_total += in.argc;
            if (in.argc > max_argc)
                max_argc = in.argc;
        }
        pos += n;
    }
    if (ninsts != f.ninsts || ninsts == 0)
        goto done;

    rc->insts = (RXInst *)rt->Mallocz((size_t)ninsts * sizeof(RXInst));
    rc->src_pc = (uint32_t *)rt->Malloc((size_t)ninsts * sizeof(uint32_t));
    rc->args = (uint16_t *)rt->Malloc(((size_t)nargs_total + 1) * sizeof(uint16_t));
    rc->ics = (RegIC *)rt->Mallocz(((size_t)nics * 2 + 1) * sizeof(RegIC));
    if (!rc->ics)
        goto done;
    rc->nics = nics;
    nics = 0;
    if (!rc->insts || !rc->src_pc || !rc->args)
        goto done;
    rc->ninsts = ninsts;
    rc->nregs = f.nregs;
    rc->max_argc = max_argc;

    {
        uint32_t idx = 0, argpos = 0;
        for (pos = 0; pos < nwords; idx++) {
            RXInst *x = &rc->insts[idx];
            uint64_t payload = 0;
            n = inst_decode(words + pos, nwords - pos, &in);
            if (!n)
                goto done;
            x->op = in.op;
            x->a = (uint16_t)in.a;
            x->b = (uint16_t)in.b;
            x->c = (uint16_t)in.c;
            rc->src_pc[idx] = f.insts[idx].src_pc;
            if (op_info(in.op).cls == InstClass::RK ||
                op_info(in.op).cls == InstClass::RRK) {
                if (in.k >= f.nconsts)
                    goto done;
                payload = f.consts[in.k].payload;
            }
            IROp op = (IROp)in.op;
            switch (op) {
            case IROp::nop:
            case IROp::endtry:
            case IROp::retvoid:
            case IROp::ret_any:
            case IROp::throw_any:
            case IROp::mov_any:
            case IROp::take_any:
            case IROp::ld_undef:
            case IROp::ld_uninit:
            case IROp::ld_uninit_i32:
            case IROp::ld_uninit_f64:
            case IROp::mov_i32:
            case IROp::mov_f64:
            case IROp::i32_to_f64:
            case IROp::ld_null_any:
            case IROp::box_boolean:
            case IROp::box_i32:
            case IROp::box_f64:
            case IROp::unbox_i32:
            case IROp::unbox_f64:
            case IROp::add_i32:
            case IROp::sub_i32:
            case IROp::mul_i32:
            case IROp::inc_i32: case IROp::dec_i32:
            case IROp::add_f64: case IROp::sub_f64: case IROp::mul_f64: case IROp::div_f64:
            case IROp::lt_i32: case IROp::le_i32: case IROp::gt_i32: case IROp::ge_i32:
            case IROp::eq_i32: case IROp::ne_i32:
            case IROp::lt_f64: case IROp::le_f64: case IROp::gt_f64: case IROp::ge_f64:
            case IROp::eq_f64: case IROp::ne_f64:
            case IROp::new_object:
            case IROp::getidx_any:
            case IROp::tokey_any:
            case IROp::setidx_any:
            case IROp::chk_f64arr: case IROp::chk_i32arr:
            case IROp::chk_bool: case IROp::chk_str: case IROp::chk_obj:
            case IROp::getel_f64: case IROp::getel_i32:
            case IROp::setel_f64: case IROp::setel_i32:
            case IROp::regexp_any:
            case IROp::delete_any:
            case IROp::tonum_any:
            case IROp::isundef_any:
            case IROp::isnull_any:
            case IROp::isundefnull_any:
            case IROp::typeofundef_any:
            case IROp::typeoffunc_any:
            case IROp::ldthis:
            case IROp::typeof_any:
            case IROp::lnot_any:
            case IROp::instanceof_any:
            case IROp::in_any:
            case IROp::eq_any:
            case IROp::ne_any:
            case IROp::seq_any:
            case IROp::sne_any:
            case IROp::shr_any:
            case IROp::bnot_any:
                break;
            case IROp::add_any: case IROp::sub_any: case IROp::mul_any:
            case IROp::div_any: case IROp::mod_any: case IROp::pow_any:
            case IROp::band_any: case IROp::bor_any: case IROp::bxor_any:
            case IROp::shl_any: case IROp::sar_any: case IROp::neg_any:
            case IROp::plus_any: case IROp::inc_any: case IROp::dec_any:
            case IROp::lt_any: case IROp::le_any: case IROp::gt_any:
            case IROp::ge_any:
                x->y = js_vm_slow_opcode(op);
                break;
            case IROp::ldk_any: {
                uint32_t tag = (uint32_t)(payload >> 32);
                x->x = (int32_t)(uint32_t)payload;
                switch (tag) {
                case IR_VAL_INT: x->op = RX_LDK_INT; break;
                case IR_VAL_CPOOL: x->op = RX_LDK_CPOOL; break;
                case IR_VAL_BOOL: x->op = RX_LDK_BOOL; break;
                case IR_VAL_ATOM: x->op = RX_LDK_ATOM; break;
                case IR_VAL_EMPTY_STRING: x->op = RX_LDK_EMPTY; break;
                default: goto done;
                }
                break;
            }
            case IROp::getf_any:
            case IROp::setf_any:
                x->x = (int32_t)(uint32_t)payload;
                x->y = (int32_t)nics++;
                break;
            case IROp::closure:
            case IROp::deff_any:
            case IROp::setname_any:
                x->x = (int32_t)(uint32_t)payload;
                break;
            case IROp::ldglobal:
            case IROp::ldglobal_undef:
            case IROp::stglobal:
            case IROp::stglobinit:
            case IROp::throwerr:
            case IROp::delglobal:
                x->x = (int32_t)(uint32_t)payload;
                x->y = (int32_t)(uint32_t)(payload >> 32);
                break;
            case IROp::usingdisp_any:
            case IROp::usingdispa_any:
                if (in.b + 1u >= f.nregs)
                    goto done;
                x->x = 0;
                break;
            case IROp::withhas_any:
            case IROp::withget_any:
            case IROp::withput_any:
            case IROp::withdel_any:
            case IROp::withref_any:
                x->x = (int32_t)(uint32_t)payload;
                x->y = (int32_t)(uint32_t)(payload >> 32);
                break;
            case IROp::evalcall_any:
                if (in.a + 1u + (in.imm & 0xffffu) > f.nregs)
                    goto done;
                x->x = in.imm;
                break;
            case IROp::evalapply_any:
                if (in.a + 1u >= f.nregs)
                    goto done;
                x->x = in.imm;
                break;
            case IROp::makeref_any:
            case IROp::makegref_any:
                if (in.a + 1u >= f.nregs)
                    goto done;
                x->x = (int32_t)(uint32_t)payload;
                x->y = (int32_t)(uint32_t)(payload >> 32);
                break;
            case IROp::getrefv_any:
            case IROp::putrefv_any:
                x->x = 0;
                break;
            case IROp::ldbig_any:
                x->x = in.imm;
                break;
            case IROp::usingmerge_any:
            case IROp::usingend_any:
                x->x = 0;
                break;
            case IROp::forawait_next:
            case IROp::iternext_any:
                if (in.b + 1u >= f.nregs)
                    goto done;
                x->x = 0;
                break;
            case IROp::itercall_any:
                if (in.a + 1u >= f.nregs)
                    goto done;
                x->x = in.imm;
                break;
            case IROp::getvaldone_any:
                if (in.a + 1u >= f.nregs)
                    goto done;
                x->x = 0;
                break;
            case IROp::chkiterobj:
                x->x = 0;
                break;
            case IROp::forawait_start:
            case IROp::forof_start:
            case IROp::forof_next:
                if (in.a + 1u >= f.nregs || in.b + 1u >= f.nregs)
                    goto done;
                if (op != IROp::forof_next) {
                    x->x = 0;
                    break;
                }
                goto branch_target;
            case IROp::chkcoerce_any:
            case IROp::defmeth_any:
            case IROp::defget_any:
            case IROp::defset_any:
            case IROp::setproto_any:
            case IROp::copydata_any:
            case IROp::defidx_any:
            case IROp::copyrest_any:
            case IROp::toobj_any:
            case IROp::topkey_any:
            case IROp::copyx_any:
            case IROp::chkctor:
            case IROp::ginit:
            case IROp::recv_any:
            case IROp::recv2_any:
            case IROp::retasync:
            case IROp::privin_any:
            case IROp::getsuper_any:
            case IROp::sethome_any:
            case IROp::chkbrand_any:
            case IROp::addbrand_any:
            case IROp::getpriv_any:
            case IROp::putpriv_any:
            case IROp::defpriv_any:
            case IROp::chkctorret_any:
                x->x = 0;
                break;
            case IROp::initctor_any:
                x->x = 0;
                rc->keep_argv = true;
                break;
            case IROp::privsym_any:
                x->x = (int32_t)(uint32_t)payload;
                break;
            case IROp::getsuperval_any:
                if (in.b + 2u >= f.nregs)
                    goto done;
                x->x = 0;
                break;
            case IROp::putsuperval_any:
                if (in.a + 3u >= f.nregs)
                    goto done;
                x->x = 0;
                break;
            case IROp::setnamec_any:
            case IROp::import_any:
                x->x = 0;
                break;
            case IROp::defclass_any:
            case IROp::defmethod_any: {
                /* the window below A holds 2 or 3 values (3 when computed) */
                uint32_t need = (payload >> 40) & 1 ? 3 : 2;
                if (in.a < need || in.a > f.nregs)
                    goto done;
                x->x = (int32_t)(uint32_t)payload;
                x->y = (int32_t)(uint32_t)(payload >> 32);
                break;
            }
            case IROp::arrpush:
            case IROp::arrappend:
                if (in.a + 1u >= f.nregs)
                    goto done;
                x->x = 0;
                break;
            case IROp::applyfn:
                if (in.b + 2u >= f.nregs)
                    goto done;
                x->x = in.imm;
                break;
            case IROp::tostr_any:
            case IROp::iterclose:
            case IROp::iterclose_throw:
            case IROp::forin_start:
                x->x = 0;
                break;
            case IROp::closeloc:
            case IROp::usingchk_any:
            case IROp::susp:
            case IROp::chkuninit_any:
            case IROp::chkinit_any:
            case IROp::chkinit_i32:
            case IROp::chkinit_f64:
            case IROp::addi_i32:
            case IROp::ldi_i32:
            case IROp::getcv_any:
            case IROp::setcv_any:
            case IROp::getcvchk_any:
            case IROp::setcvchk_any:
            case IROp::setcvinit_any:
                x->x = in.imm;
                break;
            case IROp::rest_any:
                x->x = in.imm;
                rc->keep_argv = true;
                break;
            case IROp::special_any:
                x->x = in.imm;
                if (in.imm == 0 || in.imm == 1)
                    rc->keep_argv = true;
                break;
            case IROp::jmp:
            case IROp::forin_next:
            case IROp::settry:
            case IROp::jtrue_boolean:
            case IROp::jfalse_boolean:
            case IROp::jlt_i32: case IROp::jle_i32: case IROp::jgt_i32: case IROp::jge_i32:
            case IROp::jeq_i32: case IROp::jne_i32:
            case IROp::jlt_f64: case IROp::jle_f64: case IROp::jgt_f64: case IROp::jge_f64:
            case IROp::jeq_f64: case IROp::jne_f64:
            case IROp::jnlt_f64: case IROp::jnle_f64: case IROp::jngt_f64: case IROp::jnge_f64:
            case IROp::jtrue_any:
            case IROp::jfalse_any:
            branch_target: {
                int64_t tw = (int64_t)pos + n + in.imm;
                if (tw < 0 || tw >= (int64_t)nwords || wordidx[tw] == 0xffffffffu)
                    goto done;
                x->x = (int32_t)wordidx[tw];
                break;
            }
            case IROp::call:
            case IROp::callm:
            case IROp::callnew:
            case IROp::callnewt:
            case IROp::arrayfrom:
            case IROp::tailcall: {
                x->a = (uint16_t)(op == IROp::tailcall ? 0 : in.a);
                x->b = (uint16_t)in.callee;
                x->c = (uint16_t)(op_has_this(in.op) ? in.thisreg : 0);
                x->x = (int32_t)argpos;
                x->y = (int32_t)in.argc;
                for (uint32_t i = 0; i < in.argc; i++)
                    rc->args[argpos++] = (uint16_t)inst_arg(in, i);
                break;
            }
            default:
                if (in.op < 512)
                    js_vm_stats.pd_ops[in.op]++;
                goto done;
            }
            pos += n;
        }
    }
    ok = true;
 done:
    if (wordidx)
        rt->Free(wordidx);
    if (!ok) {
        js_vm_free_code(rt, rc);
        return NULL;
    }
    return rc;
}

/* debug: print the register IR of each converted function (QJS_IRDUMP) */
static no_inline void js_vm_dump_ir(JSRuntime *rt, const IRFunc &f, uint32_t nargs)
{
    char line[200];
    jspal_printf(rt->pal, "--- func nregs=%u nargs=%u\n", f.nregs, nargs);
    for (uint32_t q = 0; q < f.ninsts; q++) {
        ir_dump_inst(f, q, line, sizeof line);
        jspal_printf(rt->pal, "%3u %s\n", q, line);
    }
}

/* Convert (or take the IR emitted by the compiler), verify and predecode the
   function. Sets b->vm_state. */
static void js_vm_prepare2(JSContext *ctx, JSFunctionBytecode *b, IRFunc *pre)
{
    JSRuntime *rt = ctx->rt;
    RegAllocator al = { rt, js_vm_alloc_cb };
    IRFunc f;
    struct { uint32_t nparams; bool uses_mapped_args; } res;
    uint32_t *atoms = NULL, *words = NULL, nwords = 0;
    ConstKind *kinds = NULL;
    JSVMCode *rc = NULL;

    b->vm_state = JS_VM_UNSUPPORTED;
    if (b->byte_code_len <= 0) {
        if (rt->dump_ir)
            jspal_printf(rt->pal, "--- conversion failed: no bytecode\n");
        if (pre)
            pre->destroy();
        return;
    }

    f.init(al);
    if (pre) {
        f = *pre; /* ownership moves here */
        memset(&res, 0, sizeof(res));
        res.nparams = b->arg_count;
        for (uint32_t i = 0; i < f.ninsts; i++)
            if (f.insts[i].op == (uint16_t)IROp::special_any &&
                f.insts[i].imm == (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS)
                res.uses_mapped_args = true;
        goto have_ir;
    }
    /* the code is the IR emitted by the compiler or read from serialized code */
    goto done;
    have_ir:
    if (f.nregs > 60000)
        goto done;
    if (rt->vm_opt != 2 && !js_vm_has_try(f)) {
        OptStats os;
        OptInput oi = {};
        uint8_t *captured = NULL;
        uint32_t nfixed = (uint32_t)b->arg_count + (uint32_t)b->var_count;
        if (b->vardefs && nfixed) {
            captured = (uint8_t *)rt->Mallocz(nfixed);
            if (!captured)
                goto done;
            for (uint32_t v = 0; v < nfixed; v++)
                captured[v] = b->vardefs[v].is_captured;
            if (res.uses_mapped_args)
                for (uint32_t v = 0; v < (uint32_t)b->arg_count; v++)
                    captured[v] = 1;
        }
        oi.nfixed = nfixed;
        oi.captured = captured;
        bool ok_opt = ir_copy_propagate(&f, oi, &os);
        if (captured)
            rt->Free(captured);
        if (!ok_opt)
            goto done;
        js_vm_stats.opt_replaced += os.replaced;
        js_vm_stats.opt_removed += os.removed;
        js_vm_stats.opt_skipped += os.skipped_liveness;
    }
    if (rt->vm_opt != 2 && !js_vm_has_try(f)) {
        TypeInput ti = {};
        TypeStats ts;
        uint32_t nfixed2 = (uint32_t)b->arg_count + (uint32_t)b->var_count;
        uint8_t *cap2 = NULL;
        if (b->vardefs && nfixed2) {
            cap2 = (uint8_t *)rt->Mallocz(nfixed2);
            if (!cap2)
                goto done;
            for (uint32_t v = 0; v < nfixed2; v++)
                cap2[v] = b->vardefs[v].is_captured;
            if (res.uses_mapped_args)
                for (uint32_t v = 0; v < (uint32_t)b->arg_count; v++)
                    cap2[v] = 1;
        }
        ti.nargs = (uint32_t)b->arg_count;
        ti.nfixed = nfixed2;
        ti.captured = cap2;
        uint8_t *cpf = NULL, *vtp = NULL;
        if (b->vardefs && nfixed2) {
            vtp = (uint8_t *)rt->Mallocz(nfixed2);
            if (!vtp) {
                if (cap2)
                    rt->Free(cap2);
                goto done;
            }
            for (uint32_t v = 0; v < nfixed2; v++)
                vtp[v] = (uint8_t)b->vardefs[v].var_type;
            ti.var_type = vtp;
        }
        if (b->cpool_count > 0) {
            cpf = (uint8_t *)rt->Mallocz((size_t)b->cpool_count);
            if (!cpf) {
                if (cap2)
                    rt->Free(cap2);
                if (vtp)
                    rt->Free(vtp);
                goto done;
            }
            for (int c = 0; c < b->cpool_count; c++)
                cpf[c] = JS_TAG_IS_FLOAT64(b->cpool[c].tag());
            ti.cpool_f64 = cpf;
            ti.ncpool = (uint32_t)b->cpool_count;
        }
        bool ok_ty = ir_forward_types(&f, ti, &ts);
        if (ok_ty)
            ok_ty = ir_type_locals(&f, ti, &ts);
        if (ok_ty) {
            ti.typed_locals = true;
            ok_ty = ir_forward_types(&f, ti, &ts);
        }
        if (ok_ty) {
            OptInput oi2 = {};
            oi2.typed_ok = true;
            OptStats os2;
            oi2.nfixed = nfixed2;
            oi2.captured = cap2;
            ok_ty = ir_copy_propagate(&f, oi2, &os2);
        }
        if (cpf)
            rt->Free(cpf);
        if (vtp)
            rt->Free(vtp);
        if (cap2)
            rt->Free(cap2);
        if (!ok_ty)
            goto done;
    }
    if (rt->dump_ir)
        js_vm_dump_ir(rt, f, (uint32_t)b->arg_count);
    if (!f.encode(&words, &nwords))
        goto done;

    kinds = (ConstKind *)rt->Malloc(((size_t)f.nconsts + 1) * sizeof(ConstKind));
    if (!kinds)
        goto done;
    for (uint32_t k = 0; k < f.nconsts; k++)
        kinds[k] = f.consts[k].kind;
    {
        FuncDesc d;
        memset(&d, 0, sizeof(d));
        d.code = words;
        d.ncode = nwords;
        d.reg_types = f.reg_types;
        d.nregs = f.nregs;
        d.const_kinds = kinds;
        d.nconsts = f.nconsts;
        d.nparams = res.nparams;
        VerifyResult vr = verify_function(d, al);
        if (!vr.ok()) {
                if (rt->dump_ir)
                    jspal_printf(rt->pal, "--- verify: %s at word %u\n", verify_error_name(vr.error), (unsigned)vr.pc);
                js_vm_stats.verify_fail++;
                goto done;
            }
    }
    rc = js_vm_predecode(rt, f, words, nwords);
    if (!rc) {
        js_vm_stats.predecode_fail++;
        goto done;
    }
    js_vm_stats.ready++;
    b->vm_code = rc;
    b->vm_state = JS_VM_READY;
 done:
    if (rt->dump_ir && b->vm_state != JS_VM_READY)
        jspal_printf(rt->pal, "--- conversion failed: %s (op %d, pc %u)\n", f.error ? f.error : "direct IR rejected", -1, 0u);
    if (words)
        ir_free_words(al, words);
    if (kinds)
        rt->Free(kinds);
    if (atoms)
        rt->Free(atoms);
    f.destroy();
}

static void js_vm_prepare(JSContext *ctx, JSFunctionBytecode *b)
{
    IRFunc *pre = b->ir;
    if (pre) {
        b->ir = NULL;
        js_vm_prepare2(ctx, b, pre);
        ctx->rt->Free(pre);
        if (b->vm_state == JS_VM_READY) {
            js_vm_stats.codegen_ready++;
            return;
        }
        /* rejected: use the stack bytecode */
        js_vm_stats.codegen_fallback++;
    }
    js_vm_prepare2(ctx, b, NULL);
}

static force_inline BOOL js_vm_ready(JSContext *ctx, JSFunctionBytecode *b)
{
    if (unlikely(b->vm_state == JS_VM_UNTRIED))
        js_vm_prepare(ctx, b);
    if (likely(b->vm_state == JS_VM_READY)) {
        return TRUE;
    }
    js_vm_stats.calls_stack++;
    return FALSE;
}

/* debug: print conversion and call coverage (QJS_VMSTAT) */
void JS_VMDumpStats(JSRuntime *rt)
{
    JSPal *pal = rt->GetRuntimePal();
    const JSVMStats &s = js_vm_stats;
#ifdef JS_VM_PROFILE
    prof_dump(pal);
#endif
    jspal_printf(pal, "regvm: functions ready=%u s2r_fail=%u verify_fail=%u predecode_fail=%u\n",
                 s.ready, s.s2r_fail, s.verify_fail, s.predecode_fail);
    jspal_printf(pal, "regvm: copy propagation replaced=%u removed=%u skipped=%u\n",
                 s.opt_replaced, s.opt_removed, s.opt_skipped);
    if (s.codegen_ready || s.codegen_fallback || s.codegen_dropped)
        jspal_printf(pal, "regvm: direct emission ready=%u rejected=%u dropped at compile time=%u\n",
                     s.codegen_ready, s.codegen_fallback, s.codegen_dropped);
    for (int i = 0; i < s.ncodegen_why; i++)
        jspal_printf(pal, "regvm: direct dropped: %-32s %u\n", s.codegen_why[i].why, s.codegen_why[i].n);
    jspal_printf(pal, "regvm: calls that fell back to the stack VM=%llu\n",
                 (unsigned long long)s.calls_stack);
    for (unsigned i = 0; i < 512; i++)
        if (s.pd_ops[i])
            jspal_printf(pal, "regvm: reg op not implemented %-24s %u\n",
                         op_info((uint16_t)i).name, s.pd_ops[i]);
}

/* property read with the own-property fast path of the stack interpreter */
static force_inline JSValue js_vm_get_field(JSContext *ctx, JSValueConst obj,
                                             JSAtom atom)
{
    if (likely(obj.tag() == JS_TAG_OBJECT)) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        for (;;) {
            JSProperty *pr;
            JSShapeProperty *prs = find_own_property(&pr, p, atom);
            if (prs) {
                if (unlikely(prs->flags & JS_PROP_TMASK))
                    break;
                return ctx->DupValue(pr->u.value);
            }
            if (unlikely(p->is_exotic))
                break;
            p = p->shape->proto;
            if (!p)
                return JS_UNDEFINED;
        }
    }
    return ctx->GetPropertyInternal(obj, atom, obj, 0);
}

static void js_vm_ic_reset(JSRuntime *rt, RegIC *ic)
{
    rt->FreeShapeNull(ic->sh);
    rt->FreeShapeNull(ic->hsh);
    ic->sh = ic->hsh = NULL;
    ic->kind = JS_VM_IC_EMPTY;
}

/* A site has two entries: the first one in ics[site], the second in ics[nics + site]. The
   miss counter and the OFF state live in the first. */
static void js_vm_ic_off(JSRuntime *rt, RegIC *ic, RegIC *ic2)
{
    js_vm_ic_reset(rt, ic2);
    js_vm_ic_reset(rt, ic);
    ic->kind = JS_VM_IC_OFF;
}

/* nothing to cache here: count it like a miss; a site that keeps missing is not worth caching */
static void js_vm_ic_giveup(JSRuntime *rt, RegIC *ic, RegIC *ic2)
{
    if (ic->kind != JS_VM_IC_OFF && ++ic->misses >= 16)
        js_vm_ic_off(rt, ic, ic2);
}

/* the entry to fill: the free one, else the second one is replaced; NULL when the site is off */
static RegIC *js_vm_ic_target(JSRuntime *rt, RegIC *ic, RegIC *ic2)
{
    if (ic->kind == JS_VM_IC_OFF)
        return NULL;
    if (ic->kind == JS_VM_IC_EMPTY)
        return ic;
    if (ic2->kind == JS_VM_IC_EMPTY)
        return ic2;
    js_vm_ic_reset(rt, ic2);
    if (++ic->misses >= 16) {
        js_vm_ic_off(rt, ic, ic2);
        return NULL;
    }
    return ic2;
}

/* Record where a property read found its value. Only plain data properties of
   shared shapes are cached. */
static no_inline void js_vm_ic_fill_get(JSRuntime *rt, RegIC *ic0, RegIC *ic2, JSObject *p, JSAtom atom)
{
    JSProperty *pr;
    JSShapeProperty *prs;
    JSShape *sh = p->shape;
    RegIC *ic = js_vm_ic_target(rt, ic0, ic2);
    if (!ic)
        return;
    if (!sh->is_hashed) {
        js_vm_ic_giveup(rt, ic0, ic2);
        return;
    }
    prs = find_own_property(&pr, p, atom);
    if (prs) {
        if (prs->flags & JS_PROP_TMASK) {
            js_vm_ic_giveup(rt, ic0, ic2);
            return;
        }
        ic->sh = js_dup_shape(sh);
        ic->idx = (uint32_t)(pr - p->prop);
        ic->kind = JS_VM_IC_OWN;
        return;
    }
    JSObject *h = sh->proto;
    if (p->is_exotic || !h || !h->shape->is_hashed) {
        js_vm_ic_giveup(rt, ic0, ic2);
        return;
    }
    prs = find_own_property(&pr, h, atom);
    if (!prs || (prs->flags & JS_PROP_TMASK)) {
        js_vm_ic_giveup(rt, ic0, ic2);
        return;
    }
    ic->sh = js_dup_shape(sh);
    ic->hsh = js_dup_shape(h->shape);
    ic->idx = (uint32_t)(pr - h->prop);
    ic->kind = JS_VM_IC_PROTO;
}

static no_inline void js_vm_ic_fill_set(JSRuntime *rt, RegIC *ic0, RegIC *ic2, JSObject *p, JSAtom atom)
{
    JSProperty *pr;
    JSShapeProperty *prs;
    JSShape *sh = p->shape;
    RegIC *ic = js_vm_ic_target(rt, ic0, ic2);
    if (!ic)
        return;
    prs = sh->is_hashed ? find_own_property(&pr, p, atom) : NULL;
    if (!prs || (prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) != JS_PROP_WRITABLE) {
        js_vm_ic_giveup(rt, ic0, ic2);
        return;
    }
    ic->sh = js_dup_shape(sh);
    ic->idx = (uint32_t)(pr - p->prop);
    ic->kind = JS_VM_IC_OWN;
}

/* misses stay out of the interpreter loop so its hot paths keep their registers */
static no_inline JSValue js_vm_getf_slow(JSContext *ctx, RegIC *ic, RegIC *ic2, JSValueConst o, JSAtom atom)
{
    if (o.tag() == JS_TAG_OBJECT && ic->kind != JS_VM_IC_OFF) {
        JSObject *po = JS_VALUE_GET_OBJ(o);
        if (po->shape == ic2->sh) {
            if (ic2->kind == JS_VM_IC_OWN)
                return ctx->DupValue(po->prop[ic2->idx].u.value);
            JSObject *h = po->shape->proto;
            if (ic2->kind == JS_VM_IC_PROTO && h && h->shape == ic2->hsh && !po->is_exotic)
                return ctx->DupValue(h->prop[ic2->idx].u.value);
        }
        js_vm_ic_fill_get(ctx->rt, ic, ic2, po, atom);
    }
    return js_vm_get_field(ctx, o, atom);
}

/* no prototype of p can intercept the store of a new property 'atom' */
static bool js_vm_add_clean(JSObject *p, JSAtom atom)
{
    JSProperty *pr;
    if (p->is_exotic || !p->extensible || __JS_AtomIsTaggedInt(atom))
        return false;
    for (JSObject *h = p->shape->proto; h; h = h->shape->proto) {
        if (h->is_exotic || find_own_property(&pr, h, atom))
            return false;
    }
    return true;
}

static no_inline int js_vm_setf_slow(JSContext *ctx, RegIC *ic, RegIC *ic2, JSValueConst obj, JSAtom atom, JSValueConst val)
{
    if (obj.tag() == JS_TAG_OBJECT) {
        JSProperty *pr;
        JSObject *po = JS_VALUE_GET_OBJ(obj);
        if (po->shape == ic2->sh) {
            if (ic2->kind == JS_VM_IC_OWN) {
                set_value(ctx, &po->prop[ic2->idx].u.value, ctx->DupValue(val));
                return 0;
            }
            if (ic2->kind == JS_VM_IC_ADD && js_vm_add_clean(po, atom)) {
                /* same transition add_property() makes */
                JSShape *sh = po->shape, *nsh = ic2->hsh;
                bool ok = true;
                if (nsh->prop_size != sh->prop_size) {
                    JSProperty *np = (JSProperty *)ctx->Realloc(po->prop, js_array_size(nsh->prop_size, sizeof(po->prop[0])));
                    if (np)
                        po->prop = np;
                    else
                        ok = false;
                }
                if (ok) {
                    po->shape = js_dup_shape(nsh);
                    ctx->rt->FreeShape(sh);
                    po->prop[nsh->prop_count - 1].u.value = ctx->DupValue(val);
                    return 0;
                }
            }
        }
        JSShapeProperty *prs = find_own_property(&pr, po, atom);
        if (prs && (prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) == JS_PROP_WRITABLE) {
            set_value(ctx, &pr->u.value, ctx->DupValue(val));
            if (ic->kind != JS_VM_IC_OFF)
                js_vm_ic_fill_set(ctx->rt, ic, ic2, po, atom);
            return 0;
        }
        if (!prs && ic->kind != JS_VM_IC_OFF && po->shape->is_hashed && js_vm_add_clean(po, atom)) {
            /* adding a property: remember the shape transition */
            JSShape *old = js_dup_shape(po->shape);
            int r = ctx->SetPropertyInternal(obj, atom, ctx->DupValue(val), obj, JS_PROP_THROW_STRICT);
            JSShape *nsh = po->shape;
            if (r >= 0 && nsh != old && nsh->is_hashed && nsh->prop_count == old->prop_count + 1 &&
                nsh->proto == old->proto && nsh->prop_count > 0 &&
                get_shape_prop(nsh)[nsh->prop_count - 1].atom == atom &&
                (get_shape_prop(nsh)[nsh->prop_count - 1].flags & (JS_PROP_TMASK | JS_PROP_C_W_E)) == JS_PROP_C_W_E &&
                js_vm_add_clean(po, atom)) {
                if (ic2->kind != JS_VM_IC_EMPTY) {
                    js_vm_ic_reset(ctx->rt, ic2);
                    if (++ic->misses >= 16)
                        js_vm_ic_off(ctx->rt, ic, ic2);
                }
                if (ic->kind != JS_VM_IC_OFF) {
                    ic2->sh = old;
                    ic2->hsh = js_dup_shape(nsh);
                    ic2->kind = JS_VM_IC_ADD;
                    return 0;
                }
            }
            ctx->rt->FreeShape(old);
            return r < 0 ? -1 : 0;
        }
    }
    return ctx->SetPropertyInternal(obj, atom, ctx->DupValue(val), obj, JS_PROP_THROW_STRICT) < 0 ? -1 : 0;
}

/* rare operations stay out of the interpreter loop */
static no_inline int js_vm_unbox_i32_slow(JSContext *ctx, JSValue v, JSValue *out)
{
    double d;
    if (JS_TAG_IS_FLOAT64(v.tag()) && (d = v.as_float64()) >= -2147483648.0 &&
        d <= 2147483647.0 && d == (double)(int32_t)d) {
        *out = ctx->NewInt32((int32_t)d);
        return 0;
    }
    ctx->ThrowTypeError("i32 expected");
    return -1;
}

static no_inline int js_vm_unbox_f64_slow(JSContext *ctx)
{
    ctx->ThrowTypeError("f64 expected");
    return -1;
}

static no_inline JSValue js_vm_tokey(JSContext *ctx, JSValue key, JSValue obj)
{
    switch (key.tag()) {
    case JS_TAG_INT:
    case JS_TAG_STRING:
    case JS_TAG_SYMBOL:
        return ctx->DupValue(key);
    default:
        if (JS_IsUndefined(obj) || JS_IsNull(obj))
            return ctx->ThrowTypeError("value has no property");
        return ctx->ToPropertyKey(key);
    }
}

static no_inline JSValue js_vm_typeof_is(JSContext *ctx, JSValue v, JSAtom atom)
{
    return ctx->NewBool(js_operator_typeof(ctx, v) == atom);
}

static no_inline JSValue js_vm_array_from(JSContext *ctx, JSValue *regs, const uint16_t *ap,
                                           int n, JSValue *argbuf)
{
    for (int j = 0; j < n; j++)
        argbuf[j] = ctx->DupValue(regs[ap[j]]);
    return js_create_array_free(ctx, n, argbuf); /* takes the values */
}

static no_inline JSValue js_vm_special(JSContext *ctx, int kind, int argc, JSValue *argv,
                                        JSStackFrame *sf, JSFunctionBytecode *b, JSObject *p,
                                        JSValueConst new_target)
{
    switch ((OPSpecialObjectEnum)kind) {
    case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_ARGUMENTS:
        return js_build_arguments(ctx, argc, (JSValueConst *)argv);
    case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS:
        return js_build_mapped_arguments(ctx, argc, (JSValueConst *)argv, sf,
                                         min_int(argc, b->arg_count));
    case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_THIS_FUNC:
        return ctx->DupValue(sf->cur_func);
    case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_NEW_TARGET:
        return ctx->DupValue(new_target);
    case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_HOME_OBJECT:
        return p->u.func.home_object
            ? ctx->DupValue(JS_MKPTR(JS_TAG_OBJECT, p->u.func.home_object))
            : JS_UNDEFINED;
    case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_VAR_OBJECT:
        return ctx->NewObjectProto(JS_NULL);
    case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_IMPORT_META:
        return js_import_meta(ctx);
    default:
        return ctx->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "special object");
    }
}

/* typeof on a name that may not exist: no ReferenceError */
static no_inline JSValue js_vm_ldglobal_undef(JSContext *ctx, JSFunctionBytecode *b,
                                               JSVarRef *var_ref, int idx)
{
    JSValue v = *var_ref->pvalue;
    if (unlikely(JS_IsUninitialized(v))) {
        JSClosureVar *cv = &b->closure_var[idx];
        if (cv->is_lexical)
            return ctx->ThrowReferenceErrorUninitialized(cv->var_name);
        return ctx->GetPropertyInternal(ctx->global_obj, cv->var_name, ctx->global_obj, 0);
    }
    return ctx->DupValue(v);
}

static JSValue js_vm_resume(JSContext *ctx, JSAsyncFunctionState *s)
{
    JSStackFrame *sf = &s->frame;
    JSObject *p = JS_VALUE_GET_OBJ(sf->cur_func);
    JSFunctionBytecode *b = p->u.func.function_bytecode;
    return js_vm_call(ctx, sf->cur_func, p, b, s->this_val, JS_UNDEFINED, s->argc,
                       sf->arg_buf + b->vm_code->nregs, 0, s);
}

static JSValue js_vm_call(JSContext *caller_ctx, JSValueConst func_obj,
                           JSObject *p, JSFunctionBytecode *b,
                           JSValueConst this_obj, JSValueConst new_target,
                           int argc, JSValue *argv, int steal,
                           JSAsyncFunctionState *as,
                           const uint16_t *aidx, const JSValue *aregs)
{
    JSRuntime *rt = caller_ctx->rt;
    JSContext *ctx = b->realm;
    JSVMCode *rc = b->vm_code;
    PROF_SET(1000);
    const RXInst *insts = rc->insts;
    const RXInst *ip = insts;
    const RXInst *in;
    JSStackFrame sf_s, *sf = &sf_s;
    JSVarRef **var_refs = p->u.func.var_refs;
    JSValue *regs, *argbuf, ret_val;
    size_t frame_size;
    uint32_t nregs = rc->nregs;
    uint32_t nargs = b->arg_count;
    uint32_t i;
    const RXInst *handlers[JS_VM_MAX_HANDLERS]; /* active exception handlers (settry), innermost last */
    uint32_t nhandlers = 0;

    if (as) {
        /* generator or async function: the registers live in the heap frame */
        frame_size = sizeof(JSValue) * ((size_t)rc->max_argc + 1);
        if (rt->CheckStackOverflow(JS_CALL_STACK_OVERHEAD))
            return caller_ctx->ThrowStackOverflow();
        argbuf = (JSValue *)rt->CallStackAlloc(frame_size);
        if (!argbuf)
            return caller_ctx->ThrowStackOverflow();
        sf = &as->frame;
        regs = sf->arg_buf;
        sf->cur_sp = NULL; /* running */
        sf->prev_frame = rt->current_stack_frame;
        rt->current_stack_frame = sf;
        ip = insts + as->reg_ip;
        for (nhandlers = 0; nhandlers < as->reg_nhandlers; nhandlers++)
            handlers[nhandlers] = insts + as->reg_handlers[nhandlers];
        if (as->throw_flag)
            goto exception;
        goto have_frame;
    }
    frame_size = sizeof(JSValue) * ((size_t)nregs + rc->max_argc) +
        sizeof(JSVarRef *) * b->var_ref_count;
    frame_size = (frame_size + 15) & ~(size_t)15; /* keep every frame 16-byte aligned */
    if (rt->CheckStackOverflow(JS_CALL_STACK_OVERHEAD))
        return caller_ctx->ThrowStackOverflow();
    regs = (JSValue *)rt->CallStackAlloc(frame_size);
    if (!regs)
        return caller_ctx->ThrowStackOverflow();
    argbuf = regs + nregs;
    PROF_SET(1006);

    if (aidx) {
        /* the caller names its argument registers: duplicate them straight into the frame */
        for (i = 0; i < nargs; i++)
            regs[i] = (int)i < argc ? caller_ctx->DupValue(aregs[aidx[i]]) : JS_UNDEFINED;
    } else if (steal && !rc->keep_argv) {
        /* the caller passed owned values and frees what is left in argv */
        for (i = 0; i < nargs; i++) {
            if ((int)i < argc) {
                regs[i] = argv[i];
                argv[i] = JS_UNDEFINED;
            } else {
                regs[i] = JS_UNDEFINED;
            }
        }
    } else {
        for (i = 0; i < nargs; i++)
            regs[i] = (int)i < argc ? caller_ctx->DupValue(argv[i]) : JS_UNDEFINED;
    }
    for (; i < nregs; i++)
        regs[i] = JS_UNDEFINED;

    PROF_SET(1008);
    sf->js_mode = b->js_mode;
    sf->cur_func = (JSValue)func_obj;
    sf->arg_count = (int)nargs;
    sf->arg_buf = regs;
    sf->var_buf = regs + nargs;
    sf->var_refs = (JSVarRef **)(argbuf + rc->max_argc);
    for (i = 0; i < b->var_ref_count; i++)
        sf->var_refs[i] = NULL;
    sf->cur_pc = b->byte_code_buf;
    sf->cur_sp = NULL;
    sf->prev_frame = rt->current_stack_frame;
    rt->current_stack_frame = sf;

  have_frame:
#define RA regs[in->a]
#define RB regs[in->b]
#define RC regs[in->c]
#define SETPC() (sf->cur_pc = b->byte_code_buf + rc->src_pc[in - insts] + 1)
#define NUM_OPERAND(v, d, slow)                                         \
    do {                                                                \
        if (JS_TAG_IS_FLOAT64((v).tag())) d = (v).as_float64();         \
        else if ((v).tag() == JS_TAG_INT) d = (v).as_int();             \
        else goto slow;                                                 \
    } while (0)

  resume:
    for (;;) {
        in = ip++;
        PROF_HIT(in->op);
        switch (in->op) {
        case RO(nop):
            break;
        case RO(settry):
            if (unlikely(nhandlers >= JS_VM_MAX_HANDLERS)) {
                SETPC();
                ctx->ThrowInternalError("too many nested try blocks");
                goto exception;
            }
            handlers[nhandlers++] = in;
            break;
        case RO(closeloc):
            close_lexical_var(ctx, b, sf, in->x);
            break;
        case RO(withhas_any): {
            int ret;
            SETPC();
            ret = ctx->HasProperty(RB, (JSAtom)in->x);
            if (unlikely(ret < 0))
                goto exception;
            if (ret && in->y) {
                ret = js_has_unscopable(ctx, RB, (JSAtom)in->x);
                if (unlikely(ret < 0))
                    goto exception;
                ret = !ret;
            }
            set_value(ctx, &RA, ctx->NewBool(ret));
            break;
        }
        case RO(withget_any):
        case RO(withref_any): {
            JSValue val = JS_UNDEFINED;
            int ret;
            SETPC();
            /* in Object Environment Records, GetBindingValue() calls HasProperty() */
            ret = ctx->HasProperty(RB, (JSAtom)in->x);
            if (unlikely(ret < 0))
                goto exception;
            if (!ret && in->op == RO(withget_any) && is_strict_mode(ctx)) {
                ctx->ThrowReferenceErrorNotDefined((JSAtom)in->x);
                goto exception;
            }
            if (ret) {
                val = ctx->GetProperty(RB, (JSAtom)in->x);
                if (unlikely(JS_IsException(val)))
                    goto exception;
            }
            set_value(ctx, &RA, val);
            break;
        }
        case RO(withput_any): {
            int ret;
            SETPC();
            ret = ctx->HasProperty(RA, (JSAtom)in->x);
            if (unlikely(ret < 0))
                goto exception;
            if (!ret && is_strict_mode(ctx)) {
                ctx->ThrowReferenceErrorNotDefined((JSAtom)in->x);
                goto exception;
            }
            ret = ctx->SetPropertyInternal(RA, (JSAtom)in->x, ctx->DupValue(RB), RA, JS_PROP_THROW_STRICT);
            if (unlikely(ret < 0))
                goto exception;
            break;
        }
        case RO(withdel_any): {
            int ret;
            SETPC();
            ret = ctx->DeleteProperty(RB, (JSAtom)in->x, 0);
            if (unlikely(ret < 0))
                goto exception;
            set_value(ctx, &RA, ctx->NewBool(ret));
            break;
        }
        case RO(evalcall_any): {
            int eargc = in->x & 0xffff;
            JSValue r;
            SETPC();
            if (js_same_value(ctx, RA, ctx->eval_obj)) {
                r = JS_EvalObject(ctx, JS_UNDEFINED, eargc >= 1 ? regs[in->a + 1] : JS_UNDEFINED,
                                  JS_EVAL_TYPE_DIRECT, ((uint32_t)in->x >> 16) + ARG_SCOPE_END);
            } else {
                r = ctx->Call(RA, JS_UNDEFINED, eargc, (JSValueConst *)&regs[in->a + 1]);
            }
            if (unlikely(JS_IsException(r)))
                goto exception;
            for (int j = 1; j <= eargc; j++)
                set_value(ctx, &regs[in->a + j], JS_UNDEFINED);
            set_value(ctx, &RA, r);
            break;
        }
        case RO(evalapply_any): {
            uint32_t len;
            JSValue *tab, r;
            SETPC();
            tab = build_arg_list(ctx, &len, regs[in->a + 1]);
            if (!tab)
                goto exception;
            if (js_same_value(ctx, RA, ctx->eval_obj)) {
                r = JS_EvalObject(ctx, JS_UNDEFINED, len >= 1 ? tab[0] : JS_UNDEFINED,
                                  JS_EVAL_TYPE_DIRECT, in->x + ARG_SCOPE_END);
            } else {
                r = ctx->Call(RA, JS_UNDEFINED, len, (JSValueConst *)tab);
            }
            free_arg_list(ctx, tab, len);
            if (unlikely(JS_IsException(r)))
                goto exception;
            set_value(ctx, &regs[in->a + 1], JS_UNDEFINED);
            set_value(ctx, &RA, r);
            break;
        }
        case RO(makeref_any): {
            JSVarRef *var_ref;
            JSProperty *pr;
            JSAtom atom = (JSAtom)in->x;
            uint32_t mode = (uint32_t)in->y >> 16, idx = (uint32_t)in->y & 0xffff;
            JSValue o;
            SETPC();
            o = ctx->NewObjectProto(JS_NULL);
            if (unlikely(JS_IsException(o)))
                goto exception;
            set_value(ctx, &RA, o);
            if (mode == 2) {
                var_ref = var_refs[idx];
                js_rc(var_ref)->ref_count++;
            } else {
                var_ref = get_var_ref(ctx, sf, idx, mode == 1);
                if (!var_ref)
                    goto exception;
            }
            pr = add_property(ctx, JS_VALUE_GET_OBJ(o), atom, JS_PROP_WRITABLE | JS_PROP_VARREF);
            if (!pr) {
                free_var_ref(rt, var_ref);
                goto exception;
            }
            pr->u.var_ref = var_ref;
            set_value(ctx, &regs[in->a + 1], ctx->AtomToValue(atom));
            break;
        }
        case RO(makegref_any): {
            JSValue pair[2];
            SETPC();
            if (JS_GetGlobalVarRef(ctx, (JSAtom)in->x, pair))
                goto exception;
            set_value(ctx, &RA, pair[0]);
            set_value(ctx, &regs[in->a + 1], pair[1]);
            break;
        }
        case RO(getrefv_any): {
            JSValue val;
            JSAtom atom;
            int ret;
            SETPC();
            atom = ctx->ValueToAtom(RC);
            if (atom == JS_ATOM_NULL)
                goto exception;
            if (unlikely(JS_IsUndefined(RB))) {
                ctx->ThrowReferenceErrorNotDefined(atom);
                ctx->FreeAtom(atom);
                goto exception;
            }
            ret = ctx->HasProperty(RB, atom);
            if (unlikely(ret <= 0)) {
                if (ret < 0) {
                    ctx->FreeAtom(atom);
                    goto exception;
                }
                if (is_strict_mode(ctx)) {
                    ctx->ThrowReferenceErrorNotDefined(atom);
                    ctx->FreeAtom(atom);
                    goto exception;
                }
                val = JS_UNDEFINED;
            } else {
                val = ctx->GetProperty(RB, atom);
            }
            ctx->FreeAtom(atom);
            if (unlikely(JS_IsException(val)))
                goto exception;
            set_value(ctx, &RA, val);
            break;
        }
        case RO(putrefv_any): {
            int ret;
            JSAtom atom;
            SETPC();
            atom = ctx->ValueToAtom(RB);
            if (unlikely(atom == JS_ATOM_NULL))
                goto exception;
            if (unlikely(JS_IsUndefined(RA))) {
                if (is_strict_mode(ctx)) {
                    ctx->ThrowReferenceErrorNotDefined(atom);
                    ctx->FreeAtom(atom);
                    goto exception;
                }
                set_value(ctx, &RA, ctx->DupValue(ctx->global_obj));
            }
            ret = ctx->HasProperty(RA, atom);
            if (unlikely(ret <= 0)) {
                if (unlikely(ret < 0)) {
                    ctx->FreeAtom(atom);
                    goto exception;
                }
                if (is_strict_mode(ctx)) {
                    ctx->ThrowReferenceErrorNotDefined(atom);
                    ctx->FreeAtom(atom);
                    goto exception;
                }
            }
            ret = ctx->SetPropertyInternal(RA, atom, ctx->DupValue(RC), RA, JS_PROP_THROW_STRICT);
            ctx->FreeAtom(atom);
            if (unlikely(ret < 0))
                goto exception;
            break;
        }
        case RO(ldbig_any):
            set_value(ctx, &RA, __JS_NewShortBigInt(ctx, in->x));
            break;
        case RO(usingdisp_any): {
            JSValue val = RB;
            if (!(JS_IsNull(val) || JS_IsUndefined(val) || JS_IsUninitialized(val))) {
                JSValue ret;
                SETPC();
                ret = ctx->Call(regs[in->b + 1], val, 0, NULL);
                if (JS_IsException(ret)) {
                    JSValue new_error = ctx->GetException();
                    if (!JS_IsUninitialized(RA)) {
                        JSValue se = js_new_suppressed_error(ctx, new_error, RA);
                        ctx->FreeValue(new_error);
                        ctx->FreeValue(RA);
                        RA = JS_IsException(se) ? ctx->GetException() : se;
                    } else {
                        RA = new_error;
                    }
                } else {
                    ctx->FreeValue(ret);
                }
            }
            break;
        }
        case RO(usingdispa_any): {
            JSValue val = RB;
            if (JS_IsNull(val) || JS_IsUndefined(val) || JS_IsUninitialized(val)) {
                set_value(ctx, &RA, JS_UNDEFINED);
            } else {
                JSValue ret;
                SETPC();
                ret = ctx->Call(regs[in->b + 1], val, 0, NULL);
                if (JS_IsException(ret))
                    goto exception;
                set_value(ctx, &RA, ret);
            }
            break;
        }
        case RO(usingmerge_any): {
            JSValue new_error = RB;
            RB = JS_UNDEFINED;
            if (!JS_IsUninitialized(RA)) {
                JSValue se = js_new_suppressed_error(ctx, new_error, RA);
                ctx->FreeValue(new_error);
                ctx->FreeValue(RA);
                RA = JS_IsException(se) ? ctx->GetException() : se;
            } else {
                RA = new_error;
            }
            break;
        }
        case RO(usingend_any):
            if (!JS_IsUninitialized(RA)) {
                JSValue e = RA;
                RA = JS_UNDEFINED;
                SETPC();
                ctx->Throw(e);
                goto exception;
            }
            break;
        case RO(forawait_next): {
            JSValue r;
            SETPC();
            r = ctx->Call(regs[in->b + 1], regs[in->b], 0, NULL);
            if (JS_IsException(r))
                goto exception;
            set_value(ctx, &RA, r);
            break;
        }
        case RO(iternext_any): {
            JSValue r;
            SETPC();
            r = ctx->Call(regs[in->b + 1], RB, 1, (JSValueConst *)&RA);
            if (JS_IsException(r))
                goto exception;
            set_value(ctx, &RA, r);
            break;
        }
        case RO(chkiterobj):
            if (unlikely(!JS_IsObject(RA))) {
                SETPC();
                ctx->ThrowTypeError("iterator must return an object");
                goto exception;
            }
            break;
        case RO(itercall_any): {
            JSValue method, r;
            int missing;
            SETPC();
            method = ctx->GetProperty(RB, (in->x & 1) ? JS_ATOM_throw : JS_ATOM_return);
            if (JS_IsException(method))
                goto exception;
            if (JS_IsUndefined(method) || JS_IsNull(method)) {
                ctx->FreeValue(method);
                missing = 1;
            } else {
                if (in->x & 2)
                    r = JS_CallFree(ctx, method, RB, 0, NULL);
                else
                    r = JS_CallFree(ctx, method, RB, 1, (JSValueConst *)&RA);
                if (JS_IsException(r))
                    goto exception;
                set_value(ctx, &RA, r);
                missing = 0;
            }
            set_value(ctx, &regs[in->a + 1], ctx->NewBool(missing));
            break;
        }
        case RO(getvaldone_any): {
            JSValue value;
            BOOL done;
            if (unlikely(!JS_IsObject(RA))) {
                SETPC();
                ctx->ThrowTypeError("iterator must return an object");
                goto exception;
            }
            SETPC();
            value = JS_IteratorGetCompleteValue(ctx, RA, &done);
            if (JS_IsException(value))
                goto exception;
            set_value(ctx, &RA, value);
            set_value(ctx, &regs[in->a + 1], ctx->NewBool(done));
            if (done)
                set_value(ctx, &RB, JS_UNDEFINED);
            break;
        }
        case RO(forof_start):
        case RO(forawait_start): {
            JSValue it, method;
            SETPC();
            it = ctx->GetIterator(RB, in->op == RO(forawait_start));
            if (JS_IsException(it))
                goto exception;
            set_value(ctx, &RA, it);
            method = ctx->GetProperty(regs[in->a], JS_ATOM_next);
            if (JS_IsException(method))
                goto exception;
            set_value(ctx, &regs[in->a + 1], method);
            break;
        }
        case RO(forof_next): {
            JSValue value = JS_UNDEFINED;
            int done = 1;
            if (likely(!JS_IsUndefined(regs[in->b]))) {
                SETPC();
                value = ctx->IteratorNext(regs[in->b], regs[in->b + 1], &done);
                if (JS_IsException(value))
                    done = -1;
                if (done) {
                    /* finished or failed: the iterator is not closed any more */
                    set_value(ctx, &regs[in->b], JS_UNDEFINED);
                    if (done < 0)
                        goto exception;
                    ctx->FreeValue(value);
                    value = JS_UNDEFINED;
                }
            }
            set_value(ctx, &RA, value);
            if (done)
                ip = insts + in->x;
            break;
        }
        case RO(iterclose):
            if (!JS_IsUndefined(RA)) {
                JSValue it = RA;
                int r;
                RA = JS_UNDEFINED;
                SETPC();
                r = ctx->IteratorClose(it, FALSE);
                ctx->FreeValue(it);
                if (r)
                    goto exception;
            }
            break;
        case RO(iterclose_throw):
            SETPC();
            ctx->Throw(ctx->DupValue(RB));
            if (!JS_IsUndefined(RA)) {
                JSValue it = RA;
                RA = JS_UNDEFINED;
                ctx->IteratorClose(it, TRUE);
                ctx->FreeValue(it);
            }
            goto exception;
        case RO(forin_start): {
            JSValue it;
            SETPC();
            it = build_for_in_iterator(ctx, ctx->DupValue(RB));
            if (JS_IsException(it))
                goto exception;
            set_value(ctx, &RA, it);
            break;
        }
        case RO(forin_next): {
            JSValue tmp[3];
            tmp[0] = RB;
            SETPC();
            if (js_for_in_next(ctx, tmp + 1))
                goto exception;
            if (tmp[2].as_int()) {
                ctx->FreeValue(tmp[1]);
                set_value(ctx, &RA, JS_UNDEFINED);
                ip = insts + in->x;
            } else {
                set_value(ctx, &RA, tmp[1]);
            }
            break;
        }
        case RO(endtry):
            if (nhandlers > 0)
                nhandlers--;
            break;
        case RO(mov_any): {
            JSValue v = ctx->DupValue(RB);
            set_value(ctx, &RA, v);
            break;
        }
        case RO(take_any):
            if (in->a != in->b) {
                JSValue v = RB;
                RB = JS_UNDEFINED;
                set_value(ctx, &RA, v);
            }
            break;
        case RX_LDK_INT:
            set_value(ctx, &RA, ctx->NewInt32(in->x));
            break;
        case RX_LDK_CPOOL:
            set_value(ctx, &RA, ctx->DupValue(b->cpool[in->x]));
            break;
        case RX_LDK_BOOL:
            set_value(ctx, &RA, ctx->NewBool(in->x));
            break;
        case RX_LDK_ATOM:
            set_value(ctx, &RA, ctx->AtomToValue((JSAtom)in->x));
            break;
        case RX_LDK_EMPTY:
            set_value(ctx, &RA, ctx->AtomToString(JS_ATOM_empty_string));
            break;
        case RO(ld_uninit_i32):
        case RO(ld_uninit_f64):
            RA = JS_UNINITIALIZED;
            break;
        case RO(mov_i32):
        case RO(mov_f64):
            RA = RB;
            break;
        case RO(chkinit_i32):
        case RO(chkinit_f64):
            if (unlikely(JS_IsUninitialized(RA))) {
                SETPC();
                ctx->ThrowReferenceErrorUninitialized2(b, in->x, FALSE);
                goto exception;
            }
            break;
        case RO(ld_uninit):
            set_value(ctx, &RA, JS_UNINITIALIZED);
            break;
        case RO(susp):
        case RO(ginit): {
            JSValue *mb;
            uint32_t k;
            if (unlikely(!as)) {
                SETPC();
                ctx->ThrowInternalError("suspension outside of a generator");
                goto exception;
            }
            mb = regs + nregs + as->argc;
            if (in->op == RO(susp)) {
                mb[0] = RA;
                RA = JS_UNDEFINED;
            }
            SETPC();
            as->reg_ip = (uint32_t)(ip - insts);
            as->reg_nhandlers = (uint8_t)nhandlers;
            for (k = 0; k < nhandlers; k++)
                as->reg_handlers[k] = (uint32_t)(handlers[k] - insts);
            sf->cur_sp = mb + 1;
            rt->call_stack_top = (uint8_t *)argbuf;
            rt->current_stack_frame = sf->prev_frame;
            return ctx->NewInt32(in->op == RO(ginit) ? 3 : in->x);
        }
        case RO(recv_any):
        case RO(recv2_any): {
            JSValue *mb = regs + nregs + as->argc;
            set_value(ctx, &RA, mb[0]);
            mb[0] = JS_UNDEFINED;
            if (in->op == RO(recv2_any)) {
                set_value(ctx, &RB, mb[1]);
                mb[1] = JS_UNDEFINED;
            }
            break;
        }
        case RO(retasync): {
            JSValue *mb = regs + nregs + as->argc;
            mb[0] = RA;
            RA = JS_UNDEFINED;
            ret_val = JS_UNDEFINED;
            goto done;
        }
        case RO(throwerr): {
            JSAtom atom = (JSAtom)in->x;
            SETPC();
            switch (in->y) {
            case 0: ctx->ThrowTypeErrorReadOnly(JS_PROP_THROW, atom); break;
            case 1: ctx->ThrowSyntaxErrorVarRedeclaration(atom); break;
            case 2: ctx->ThrowReferenceErrorUninitialized(atom); break;
            case 3: ctx->ThrowReferenceError("unsupported reference to 'super'"); break;
            case 4: ctx->ThrowTypeError("iterator does not have a throw method"); break;
            case 5: ctx->ThrowReferenceError("invalid assignment left-hand side"); break;
            default: ctx->ThrowInternalError("invalid throw var type %d", (int)in->y); break;
            }
            goto exception;
        }
        case RO(usingchk_any): {
            JSValue method;
            SETPC();
            if (js_op_using_check(ctx, RB, in->x, &method))
                goto exception;
            set_value(ctx, &RA, method);
            break;
        }
        case RO(delglobal): {
            int ret;
            SETPC();
            ret = JS_DeleteGlobalVar(ctx, (JSAtom)in->x);
            if (unlikely(ret < 0))
                goto exception;
            set_value(ctx, &RA, ctx->NewBool(ret));
            break;
        }
        case RO(chkuninit_any):
            if (unlikely(!JS_IsUninitialized(RA))) {
                SETPC();
                ctx->ThrowReferenceError("'this' can be initialized only once");
                goto exception;
            }
            break;
        case RO(privin_any): {
            JSValue ops[2] = { ctx->DupValue(RB), ctx->DupValue(RC) };
            SETPC();
            if (js_operator_private_in(ctx, ops + 2)) {
                ctx->FreeValue(ops[0]);
                ctx->FreeValue(ops[1]);
                goto exception;
            }
            set_value(ctx, &RA, ops[0]);
            break;
        }
        case RO(chkinit_any):
            if (unlikely(JS_IsUninitialized(RA))) {
                SETPC();
                ((b->vardefs && b->vardefs[b->arg_count + in->x].var_name == JS_ATOM_this) ? caller_ctx : ctx)->ThrowReferenceErrorUninitialized2(b, in->x, FALSE);
                goto exception;
            }
            break;
        case RO(ld_undef):
            set_value(ctx, &RA, JS_UNDEFINED);
            break;
        case RO(ld_null_any):
            set_value(ctx, &RA, JS_NULL);
            break;
        case RO(box_boolean):
            set_value(ctx, &RA, RB); /* a boolean register holds a plain value */
            break;
        case RO(box_i32):
        case RO(box_f64):
            set_value(ctx, &RA, RB); /* typed registers hold plain values */
            break;
        case RO(unbox_i32): {
            JSValue v = RB;
            if (unlikely(v.tag() != JS_TAG_INT)) {
                SETPC();
                if (js_vm_unbox_i32_slow(ctx, v, &v))
                    goto exception;
            }
            RA = v;
            break;
        }
        case RO(unbox_f64): {
            JSValue v = RB;
            if (unlikely(!JS_TAG_IS_FLOAT64(v.tag()))) {
                if (likely(v.tag() == JS_TAG_INT)) {
                    v = __JS_NewFloat64(ctx, (double)v.as_int());
                } else {
                    SETPC();
                    js_vm_unbox_f64_slow(ctx);
                    goto exception;
                }
            }
            RA = v;
            break;
        }
        case RO(i32_to_f64):
            RA = __JS_NewFloat64(ctx, (double)RB.as_int());
            break;
        case RO(ldi_i32):
            RA = ctx->NewInt32(in->x);
            break;
        case RO(add_i32):
            RA = ctx->NewInt32((int32_t)((uint32_t)RB.as_int() + (uint32_t)RC.as_int()));
            break;
        case RO(sub_i32):
            RA = ctx->NewInt32((int32_t)((uint32_t)RB.as_int() - (uint32_t)RC.as_int()));
            break;
        case RO(mul_i32):
            RA = ctx->NewInt32((int32_t)((uint32_t)RB.as_int() * (uint32_t)RC.as_int()));
            break;
        case RO(addi_i32):
            RA = ctx->NewInt32((int32_t)((uint32_t)RB.as_int() + (uint32_t)in->x));
            break;
        case RO(inc_i32): {
            int32_t v = RB.as_int();
            if (unlikely(v == INT32_MAX)) {
                SETPC();
                js_vm_unbox_i32_slow(ctx, __JS_NewFloat64(ctx, 2147483648.0), &RA);
                goto exception;
            }
            RA = ctx->NewInt32(v + 1);
            break;
        }
        case RO(dec_i32): {
            int32_t v = RB.as_int();
            if (unlikely(v == INT32_MIN)) {
                SETPC();
                js_vm_unbox_i32_slow(ctx, __JS_NewFloat64(ctx, -2147483649.0), &RA);
                goto exception;
            }
            RA = ctx->NewInt32(v - 1);
            break;
        }
#define REG_F64_BIN(name, expr) \
        case RO(name): { double fb = RB.as_float64(), fc = RC.as_float64(); \
            RA = __JS_NewFloat64(ctx, expr); break; }
        REG_F64_BIN(add_f64, fb + fc)
        REG_F64_BIN(sub_f64, fb - fc)
        REG_F64_BIN(mul_f64, fb * fc)
        REG_F64_BIN(div_f64, fb / fc)
#undef REG_F64_BIN
#define REG_CMP(name, ty, op) \
        case RO(name): RA = ctx->NewBool(RB.ty() op RC.ty()); break;
        REG_CMP(lt_i32, as_int, <) REG_CMP(le_i32, as_int, <=) REG_CMP(gt_i32, as_int, >)
        REG_CMP(ge_i32, as_int, >=) REG_CMP(eq_i32, as_int, ==) REG_CMP(ne_i32, as_int, !=)
        REG_CMP(lt_f64, as_float64, <) REG_CMP(le_f64, as_float64, <=)
        REG_CMP(gt_f64, as_float64, >) REG_CMP(ge_f64, as_float64, >=)
        REG_CMP(eq_f64, as_float64, ==) REG_CMP(ne_f64, as_float64, !=)
#undef REG_CMP
#define REG_JCMP(name, cond) \
        case RO(name): \
            if (cond) { \
                ip = insts + in->x; \
                if (unlikely(ip <= in && js_poll_interrupts(ctx))) { SETPC(); goto exception; } \
            } \
            break;
        REG_JCMP(jlt_i32, RA.as_int() < RB.as_int()) REG_JCMP(jle_i32, RA.as_int() <= RB.as_int())
        REG_JCMP(jgt_i32, RA.as_int() > RB.as_int()) REG_JCMP(jge_i32, RA.as_int() >= RB.as_int())
        REG_JCMP(jeq_i32, RA.as_int() == RB.as_int()) REG_JCMP(jne_i32, RA.as_int() != RB.as_int())
        REG_JCMP(jlt_f64, RA.as_float64() < RB.as_float64())
        REG_JCMP(jle_f64, RA.as_float64() <= RB.as_float64())
        REG_JCMP(jgt_f64, RA.as_float64() > RB.as_float64())
        REG_JCMP(jge_f64, RA.as_float64() >= RB.as_float64())
        REG_JCMP(jeq_f64, RA.as_float64() == RB.as_float64())
        REG_JCMP(jne_f64, RA.as_float64() != RB.as_float64())
        REG_JCMP(jnlt_f64, !(RA.as_float64() < RB.as_float64()))
        REG_JCMP(jnle_f64, !(RA.as_float64() <= RB.as_float64()))
        REG_JCMP(jngt_f64, !(RA.as_float64() > RB.as_float64()))
        REG_JCMP(jnge_f64, !(RA.as_float64() >= RB.as_float64()))
#undef REG_JCMP
        case RO(new_object): {
            JSValue v = ctx->NewObject();
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(ctx, &RA, v);
            break;
        }
        case RO(closure): {
            JSValue v;
            SETPC();
            v = js_closure(ctx, ctx->DupValue(b->cpool[in->x]), var_refs, sf, FALSE);
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(ctx, &RA, v);
            break;
        }
        case RO(typeofundef_any):
            RA = js_vm_typeof_is(ctx, RB, JS_ATOM_undefined);
            break;
        case RO(typeoffunc_any):
            RA = js_vm_typeof_is(ctx, RB, JS_ATOM_function);
            break;
        case RO(arrayfrom): {
            SETPC();
            JSValue v = js_vm_array_from(ctx, regs, rc->args + in->x, in->y, argbuf);
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(ctx, &RA, v);
            break;
        }
        case RO(rest_any): {
            int first = min_int(in->x, argc);
            SETPC();
            JSValue v = js_create_array(ctx, argc - first, (JSValueConst *)(argv + first));
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(ctx, &RA, v);
            break;
        }
        case RO(special_any): {
            SETPC();
            JSValue v = js_vm_special(ctx, in->x, argc, argv, sf, b, p, new_target);
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(ctx, &RA, v);
            break;
        }
        case RO(ldthis): {
            JSValue v;
            uint32_t tag = this_obj.tag();
            if (!(b->js_mode & JS_MODE_STRICT) && tag != JS_TAG_OBJECT) {
                if (tag == JS_TAG_NULL || tag == JS_TAG_UNDEFINED) {
                    v = ctx->DupValue(ctx->global_obj);
                } else {
                    SETPC();
                    v = ctx->ToObject(this_obj);
                    if (JS_IsException(v))
                        goto exception;
                }
            } else {
                v = ctx->DupValue(this_obj);
            }
            set_value(ctx, &RA, v);
            break;
        }

        /* ---- control flow ---- */
        case RO(jmp):
            ip = insts + in->x;
            if (unlikely(ip <= in && js_poll_interrupts(ctx))) {
                SETPC();
                goto exception;
            }
            break;
        case RO(jtrue_boolean):
        case RO(jfalse_boolean): {
            int res = RA.as_int();
            if (in->op == RO(jfalse_boolean))
                res = !res;
            if (res) {
                ip = insts + in->x;
                if (unlikely(ip <= in && js_poll_interrupts(ctx))) {
                    SETPC();
                    goto exception;
                }
            }
            break;
        }
        case RO(jtrue_any):
        case RO(jfalse_any): {
            JSValue v = RA;
            int res;
            if ((uint32_t)v.tag() <= JS_TAG_UNDEFINED)
                res = v.as_int();
            else
                res = ctx->ToBool(v);
            if (in->op == RO(jfalse_any))
                res = !res;
            if (res) {
                ip = insts + in->x;
                if (unlikely(ip <= in && js_poll_interrupts(ctx))) {
                    SETPC();
                    goto exception;
                }
            }
            break;
        }
        case RO(retvoid):
            ret_val = JS_UNDEFINED;
            goto done;
        case RO(ret_any):
            ret_val = RA; /* the frame is torn down next */
            RA = JS_UNDEFINED;
            goto done;
        case RO(throw_any):
            SETPC();
            ctx->Throw(ctx->DupValue(RA));
            goto exception;

        /* ---- closure variables and globals ---- */
        case RO(getcv_any): {
            JSValue v = ctx->DupValue(*var_refs[in->x]->pvalue);
            set_value(ctx, &RA, v);
            break;
        }
        case RO(setcv_any):
            set_value(ctx, var_refs[in->x]->pvalue, ctx->DupValue(RA));
            break;
        case RO(getcvchk_any): {
            JSValue v = *var_refs[in->x]->pvalue;
            if (unlikely(JS_IsUninitialized(v))) {
                SETPC();
                ctx->ThrowReferenceErrorUninitialized2(b, in->x, TRUE);
                goto exception;
            }
            set_value(ctx, &RA, ctx->DupValue(v));
            break;
        }
        case RO(setcvchk_any):
        case RO(setcvinit_any):
            if (unlikely(JS_IsUninitialized(*var_refs[in->x]->pvalue) != (in->op == RO(setcvinit_any)))) {
                SETPC();
                ctx->ThrowReferenceErrorUninitialized2(b, in->x, TRUE);
                goto exception;
            }
            set_value(ctx, var_refs[in->x]->pvalue, ctx->DupValue(RA));
            break;
        case RO(defclass_any): {
            JSValue *sp = &regs[in->a];
            SETPC();
            if (js_op_define_class(ctx, sp, (JSAtom)in->x, in->y & 255, var_refs, sf, (in->y >> 8) & 1) < 0)
                goto exception;
            break;
        }
        case RO(defmethod_any): {
            JSValue *sp = &regs[in->a];
            JSValue getter = JS_UNDEFINED, setter = JS_UNDEFINED, value = JS_UNDEFINED;
            int is_computed = (in->y >> 8) & 1, op_flags = in->y & 255, flags, ret;
            JSAtom atom;
            SETPC();
            if (is_computed) {
                atom = ctx->ValueToAtom(sp[-2]);
                if (unlikely(atom == JS_ATOM_NULL))
                    goto exception;
            } else {
                atom = (JSAtom)in->x;
            }
            flags = JS_PROP_HAS_CONFIGURABLE | JS_PROP_CONFIGURABLE | JS_PROP_HAS_ENUMERABLE | JS_PROP_THROW;
            if (op_flags & 4)
                flags |= JS_PROP_ENUMERABLE;
            op_flags &= 3;
            if (op_flags == 0) {
                value = sp[-1];
                flags |= JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE | JS_PROP_WRITABLE;
            } else if (op_flags == 1) {
                getter = sp[-1];
                flags |= JS_PROP_HAS_GET;
            } else {
                setter = sp[-1];
                flags |= JS_PROP_HAS_SET;
            }
            ret = js_method_set_properties(ctx, sp[-1], atom, flags, sp[-2 - is_computed]);
            if (ret >= 0)
                ret = ctx->DefineProperty(sp[-2 - is_computed], atom, value, getter, setter, flags);
            set_value(ctx, &sp[-1], JS_UNDEFINED);
            if (is_computed) {
                ctx->FreeAtom(atom);
                set_value(ctx, &sp[-2], JS_UNDEFINED);
            }
            if (unlikely(ret < 0))
                goto exception;
            break;
        }
        case RO(chkctor):
            if (JS_IsUndefined(new_target)) {
                SETPC();
                ctx->ThrowTypeError("class constructors must be invoked with 'new'");
                goto exception;
            }
            break;
        case RO(initctor_any): {
            JSValue super, ret;
            SETPC();
            if (JS_IsUndefined(new_target)) {
                ctx->ThrowTypeError("class constructors must be invoked with 'new'");
                goto exception;
            }
            super = ctx->GetPrototype(func_obj);
            if (JS_IsException(super))
                goto exception;
            ret = ctx->CallConstructor2(super, new_target, argc, (JSValueConst *)argv);
            ctx->FreeValue(super);
            if (JS_IsException(ret))
                goto exception;
            set_value(ctx, &RA, ret);
            break;
        }
        case RO(getsuper_any): {
            SETPC();
            JSValue proto = ctx->GetPrototype(RB);
            if (JS_IsException(proto))
                goto exception;
            set_value(ctx, &RA, proto);
            break;
        }
        case RO(sethome_any):
            js_method_set_home_object(ctx, RA, RB);
            break;
        case RO(chkbrand_any): {
            SETPC();
            int ret = JS_CheckBrand(ctx, RA, RB);
            if (ret < 0)
                goto exception;
            if (!ret) {
                ctx->ThrowTypeError("invalid brand on object");
                goto exception;
            }
            break;
        }
        case RO(addbrand_any):
            SETPC();
            if (JS_AddBrand(ctx, RA, RB) < 0)
                goto exception;
            break;
        case RO(getpriv_any): {
            SETPC();
            JSValue v = JS_GetPrivateField(ctx, RB, RC);
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(ctx, &RA, v);
            break;
        }
        case RO(putpriv_any):
            SETPC();
            if (JS_SetPrivateField(ctx, RA, RC, ctx->DupValue(RB)) < 0)
                goto exception;
            break;
        case RO(defpriv_any):
            SETPC();
            if (JS_DefinePrivateField(ctx, RA, RB, ctx->DupValue(RC)) < 0)
                goto exception;
            break;
        case RO(getsuperval_any): {
            JSValue val;
            JSAtom atom;
            SETPC();
            atom = ctx->ValueToAtom(regs[in->b + 2]);
            if (unlikely(atom == JS_ATOM_NULL))
                goto exception;
            val = ctx->GetPropertyInternal(regs[in->b + 1], atom, regs[in->b], FALSE);
            ctx->FreeAtom(atom);
            if (unlikely(JS_IsException(val)))
                goto exception;
            set_value(ctx, &RA, val);
            break;
        }
        case RO(setnamec_any):
            SETPC();
            if (JS_DefineObjectNameComputed(ctx, RA, RB, JS_PROP_CONFIGURABLE) < 0)
                goto exception;
            break;
        case RO(import_any): {
            JSValue val;
            SETPC();
            val = js_dynamic_import(ctx, RB, RC);
            if (JS_IsException(val))
                goto exception;
            set_value(ctx, &RA, val);
            break;
        }
        case RO(putsuperval_any): {
            int ret;
            JSAtom atom;
            SETPC();
            if (regs[in->a + 1].tag() != JS_TAG_OBJECT) {
                ctx->ThrowTypeErrorNotAnObject();
                goto exception;
            }
            atom = ctx->ValueToAtom(regs[in->a + 2]);
            if (unlikely(atom == JS_ATOM_NULL))
                goto exception;
            ret = ctx->SetPropertyInternal(regs[in->a + 1], atom, ctx->DupValue(regs[in->a + 3]),
                                           RA, JS_PROP_THROW_STRICT);
            ctx->FreeAtom(atom);
            if (ret < 0)
                goto exception;
            break;
        }
        case RO(chkctorret_any):
            if (!JS_IsObject(RB)) {
                if (!JS_IsUndefined(RB)) {
                    SETPC();
                    caller_ctx->ThrowTypeError("derived class constructor must return an object or undefined");
                    goto exception;
                }
                set_value(ctx, &RA, JS_TRUE);
            } else {
                set_value(ctx, &RA, JS_FALSE);
            }
            break;
        case RO(privsym_any): {
            SETPC();
            JSValue v = JS_NewSymbolFromAtom(ctx, (JSAtom)in->x, JS_ATOM_TYPE_PRIVATE);
            if (JS_IsException(v))
                goto exception;
            set_value(ctx, &RA, v);
            break;
        }
        case RO(toobj_any): {
            JSValue v;
            if (RB.tag() == JS_TAG_OBJECT) {
                v = ctx->DupValue(RB);
            } else {
                SETPC();
                v = ctx->ToObject(RB);
                if (JS_IsException(v))
                    goto exception;
            }
            set_value(ctx, &RA, v);
            break;
        }
        case RO(topkey_any): {
            JSValue v;
            uint32_t tg = RB.tag();
            if (tg == JS_TAG_INT || tg == JS_TAG_STRING || tg == JS_TAG_SYMBOL) {
                v = ctx->DupValue(RB);
            } else {
                SETPC();
                v = ctx->ToPropertyKey(RB);
                if (JS_IsException(v))
                    goto exception;
            }
            set_value(ctx, &RA, v);
            break;
        }
        case RO(copyx_any):
            SETPC();
            if (JS_CopyDataProperties(ctx, RA, RB, RC, 0))
                goto exception;
            break;
        case RO(ldglobal_undef): {
            JSValue v = js_vm_ldglobal_undef(ctx, b, var_refs[in->y], in->y);
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(ctx, &RA, v);
            break;
        }
        case RO(ldglobal): {
            JSValue v = *var_refs[in->y]->pvalue;
            if (unlikely(JS_IsUninitialized(v))) {
                JSClosureVar *cv = &b->closure_var[in->y];
                if (cv->is_lexical) {
                    ctx->ThrowReferenceErrorUninitialized(cv->var_name);
                    goto exception;
                }
                SETPC();
                v = ctx->GetPropertyInternal(ctx->global_obj, cv->var_name,
                                             ctx->global_obj, 1);
                if (JS_IsException(v))
                    goto exception;
            } else {
                v = ctx->DupValue(v);
            }
            set_value(ctx, &RA, v);
            break;
        }
        case RO(stglobinit):
        case RO(stglobal): {
            JSVarRef *var_ref = var_refs[in->y];
            if (unlikely(JS_IsUninitialized(*var_ref->pvalue) || var_ref->is_const)) {
                JSClosureVar *cv = &b->closure_var[in->y];
                int ret;
                if (var_ref->is_lexical) {
                    if (in->op == (uint16_t)IROp::stglobinit) {
                        set_value(ctx, var_ref->pvalue, ctx->DupValue(RA));
                        break;
                    }
                    if (JS_IsUninitialized(*var_ref->pvalue))
                        ctx->ThrowReferenceErrorUninitialized(cv->var_name);
                    else
                        ctx->ThrowTypeErrorReadOnly(JS_PROP_THROW, cv->var_name);
                    goto exception;
                }
                SETPC();
                ret = ctx->HasProperty(ctx->global_obj, cv->var_name);
                if (ret < 0)
                    goto exception;
                if (ret == 0 && is_strict_mode(ctx)) {
                    ctx->ThrowReferenceErrorNotDefined(cv->var_name);
                    goto exception;
                }
                ret = ctx->SetPropertyInternal(ctx->global_obj, cv->var_name,
                                               ctx->DupValue(RA), ctx->global_obj,
                                               JS_PROP_THROW_STRICT);
                if (ret < 0)
                    goto exception;
            } else {
                set_value(ctx, var_ref->pvalue, ctx->DupValue(RA));
            }
            break;
        }

        /* ---- properties ---- */
        case RO(getf_any): {
            JSValue v, o = RB;
            RegIC *ic = &rc->ics[in->y];
            if (likely(o.tag() == JS_TAG_OBJECT)) {
                JSObject *po = JS_VALUE_GET_OBJ(o);
                if (likely(po->shape == ic->sh)) {
                    if (ic->kind == JS_VM_IC_OWN) {
                        set_value(ctx, &RA, ctx->DupValue(po->prop[ic->idx].u.value));
                        break;
                    }
                    JSObject *h = po->shape->proto;
                    if (likely(ic->kind == JS_VM_IC_PROTO && h && h->shape == ic->hsh &&
                               !po->is_exotic)) {
                        set_value(ctx, &RA, ctx->DupValue(h->prop[ic->idx].u.value));
                        break;
                    }
                }
            }
            SETPC();
            PROF_SET(1002);
            v = js_vm_getf_slow(ctx, ic, ic + rc->nics, o, (JSAtom)in->x);
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(ctx, &RA, v);
            break;
        }
        case RO(setf_any): {
            JSValue obj = RA;
            RegIC *ic = &rc->ics[in->y];
            if (likely(obj.tag() == JS_TAG_OBJECT)) {
                JSObject *po = JS_VALUE_GET_OBJ(obj);
                if (likely(po->shape == ic->sh)) {
                    set_value(ctx, &po->prop[ic->idx].u.value, ctx->DupValue(RB));
                    break;
                }
            }
            SETPC();
            PROF_SET(1003);
            if (js_vm_setf_slow(ctx, ic, ic + rc->nics, obj, (JSAtom)in->x, RB) < 0)
                goto exception;
            break;
        }
        case RO(tokey_any): {
            SETPC();
            JSValue v = js_vm_tokey(ctx, RB, RC);
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(ctx, &RA, v);
            break;
        }
        case RO(getidx_any): {
            JSValue obj = RB, prop = RC, v;
            if (likely(obj.tag() == JS_TAG_OBJECT && prop.tag() == JS_TAG_INT)) {
                JSObject *p2 = JS_VALUE_GET_OBJ(obj);
                uint32_t idx = prop.as_int();
                if (likely(p2->class_id == JS_CLASS_ARRAY && idx < p2->u.array.count)) {
                    v = ctx->DupValue(p2->u.array.u.values[idx]);
                    set_value(ctx, &RA, v);
                    break;
                }
                if (p2->class_id == JS_CLASS_FLOAT64_ARRAY && idx < (uint32_t)p2->u.array.count) {
                    set_value(ctx, &RA, __JS_NewFloat64(ctx, p2->u.array.u.double_ptr[idx]));
                    break;
                }
                if (p2->class_id == JS_CLASS_INT32_ARRAY && idx < (uint32_t)p2->u.array.count) {
                    set_value(ctx, &RA, ctx->NewInt32(p2->u.array.u.int32_ptr[idx]));
                    break;
                }
            }
            SETPC();
            v = JS_GetPropertyValue(ctx, obj, ctx->DupValue(prop));
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(ctx, &RA, v);
            break;
        }
        case RO(setidx_any): {
            JSValue obj = RA, prop = RB, val = RC;
            if (likely(obj.tag() == JS_TAG_OBJECT && prop.tag() == JS_TAG_INT)) {
                JSObject *p2 = JS_VALUE_GET_OBJ(obj);
                uint32_t idx = prop.as_int();
                if (likely(p2->class_id == JS_CLASS_ARRAY && idx < (uint32_t)p2->u.array.count)) {
                    set_value(ctx, &p2->u.array.u.values[idx], ctx->DupValue(val));
                    break;
                }
                if (p2->class_id == JS_CLASS_FLOAT64_ARRAY && idx < (uint32_t)p2->u.array.count &&
                    (val.tag() == JS_TAG_INT || JS_TAG_IS_FLOAT64(val.tag())) &&
                    !p2->u.typed_array->immutable) {
                    p2->u.array.u.double_ptr[idx] = val.tag() == JS_TAG_INT ? (double)val.as_int()
                                                                           : val.as_float64();
                    break;
                }
                if (p2->class_id == JS_CLASS_INT32_ARRAY && idx < (uint32_t)p2->u.array.count &&
                    val.tag() == JS_TAG_INT && !p2->u.typed_array->immutable) {
                    p2->u.array.u.int32_ptr[idx] = val.as_int();
                    break;
                }
            }
            SETPC();
            if (JS_SetPropertyValue(ctx, obj, ctx->DupValue(prop), ctx->DupValue(val),
                                    JS_PROP_THROW_STRICT) < 0)
                goto exception;
            break;
        }
        case RO(chk_f64arr):
        case RO(chk_i32arr):
        case RO(chk_bool):
        case RO(chk_str):
        case RO(chk_obj): {
            JSStaticType st = in->op == RO(chk_f64arr) ? JSStaticType::JS_TYPE_F64ARR :
                in->op == RO(chk_i32arr) ? JSStaticType::JS_TYPE_I32ARR :
                in->op == RO(chk_bool) ? JSStaticType::JS_TYPE_BOOL :
                in->op == RO(chk_str) ? JSStaticType::JS_TYPE_STRING : JSStaticType::JS_TYPE_OBJECT;
            const char *msg = js_check_static_type(RA, st);
            if (unlikely(msg)) {
                SETPC();
                ctx->ThrowTypeError("%s", msg);
                goto exception;
            }
            break;
        }
        case RO(getel_f64):
        case RO(getel_i32): {
            JSValue obj = RB;
            int cls = in->op == RO(getel_f64) ? JS_CLASS_FLOAT64_ARRAY : JS_CLASS_INT32_ARRAY;
            JSObject *p2;
            uint32_t idx;
            if (unlikely(obj.tag() != JS_TAG_OBJECT ||
                         JS_VALUE_GET_OBJ(obj)->class_id != cls)) {
                SETPC();
                ctx->ThrowTypeError("typed array access on a wrong type");
                goto exception;
            }
            p2 = JS_VALUE_GET_OBJ(obj);
            idx = RC.as_int();
            if (unlikely(idx >= (uint32_t)p2->u.array.count)) {
                SETPC();
                ctx->ThrowRangeError("array index out of bounds");
                goto exception;
            }
            if (cls == JS_CLASS_FLOAT64_ARRAY)
                RA = __JS_NewFloat64(ctx, p2->u.array.u.double_ptr[idx]);
            else
                RA = ctx->NewInt32(p2->u.array.u.int32_ptr[idx]);
            break;
        }
        case RO(setel_f64):
        case RO(setel_i32): {
            JSValue obj = RA;
            int cls = in->op == RO(setel_f64) ? JS_CLASS_FLOAT64_ARRAY : JS_CLASS_INT32_ARRAY;
            JSObject *p2;
            uint32_t idx;
            if (unlikely(obj.tag() != JS_TAG_OBJECT ||
                         JS_VALUE_GET_OBJ(obj)->class_id != cls)) {
                SETPC();
                ctx->ThrowTypeError("typed array store on a wrong type");
                goto exception;
            }
            p2 = JS_VALUE_GET_OBJ(obj);
            idx = RB.as_int();
            if (unlikely(idx >= (uint32_t)p2->u.array.count)) {
                SETPC();
                ctx->ThrowRangeError("array index out of bounds");
                goto exception;
            }
            if (unlikely(p2->u.typed_array->immutable)) {
                SETPC();
                ctx->ThrowTypeError("ArrayBuffer is immutable");
                goto exception;
            }
            if (cls == JS_CLASS_FLOAT64_ARRAY)
                p2->u.array.u.double_ptr[idx] = RC.as_float64();
            else
                p2->u.array.u.int32_ptr[idx] = RC.as_int();
            break;
        }
        case RO(chkcoerce_any):
            if (unlikely(RA.tag() == JS_TAG_UNDEFINED || RA.tag() == JS_TAG_NULL)) {
                SETPC();
                ctx->ThrowTypeError("cannot destructure '%s' as it is %s.",
                                    "value", RA.tag() == JS_TAG_NULL ? "null" : "undefined");
                goto exception;
            }
            break;
        case RO(defmeth_any):
        case RO(defget_any):
        case RO(defset_any): {
            JSValue getter = JS_UNDEFINED, setter = JS_UNDEFINED, value = JS_UNDEFINED;
            int flags = JS_PROP_HAS_CONFIGURABLE | JS_PROP_CONFIGURABLE |
                JS_PROP_HAS_ENUMERABLE | JS_PROP_ENUMERABLE | JS_PROP_THROW, ret;
            JSAtom atom;
            SETPC();
            atom = ctx->ValueToAtom(RB);
            if (atom == JS_ATOM_NULL)
                goto exception;
            if (in->op == (uint16_t)IROp::defmeth_any) {
                value = RC;
                flags |= JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE | JS_PROP_WRITABLE;
            } else if (in->op == (uint16_t)IROp::defget_any) {
                getter = RC;
                flags |= JS_PROP_HAS_GET;
            } else {
                setter = RC;
                flags |= JS_PROP_HAS_SET;
            }
            ret = js_method_set_properties(ctx, RC, atom, flags, RA);
            if (ret >= 0)
                ret = ctx->DefineProperty(RA, atom, value, getter, setter, flags);
            ctx->FreeAtom(atom);
            if (ret < 0)
                goto exception;
            break;
        }
        case RO(setproto_any):
            SETPC();
            if (JS_IsObject(RB) || JS_IsNull(RB)) {
                if (JS_SetPrototypeInternal(ctx, RA, RB, TRUE) < 0)
                    goto exception;
            }
            break;
        case RO(copydata_any):
            SETPC();
            if (JS_CopyDataProperties(ctx, RA, RB, JS_UNDEFINED, 0))
                goto exception;
            break;
        case RO(defidx_any): {
            JSAtom atom;
            SETPC();
            atom = ctx->ValueToAtom(RB);
            if (atom == JS_ATOM_NULL)
                goto exception;
            if (ctx->DefinePropertyValue(RA, atom, ctx->DupValue(RC), JS_PROP_C_W_E | JS_PROP_THROW) < 0) {
                ctx->FreeAtom(atom);
                goto exception;
            }
            ctx->FreeAtom(atom);
            break;
        }
        case RO(copyrest_any): {
            JSValue o;
            SETPC();
            o = ctx->NewObject();
            if (JS_IsException(o))
                goto exception;
            if (JS_CopyDataProperties(ctx, o, RB, RC, 0)) {
                ctx->FreeValue(o);
                goto exception;
            }
            set_value(ctx, &RA, o);
            break;
        }
        case RO(deff_any):
            SETPC();
            if (ctx->DefinePropertyValue(RA, (JSAtom)in->x, ctx->DupValue(RB),
                                         JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                goto exception;
            break;
        case RO(setname_any):
            SETPC();
            if (JS_DefineObjectName(ctx, RA, (JSAtom)in->x, JS_PROP_CONFIGURABLE) < 0)
                goto exception;
            break;
        case RO(regexp_any): {
            JSValue v;
            SETPC();
            v = JS_NewRegexp(ctx, ctx->DupValue(RB), ctx->DupValue(RC));
            if (JS_IsException(v))
                goto exception;
            set_value(ctx, &RA, v);
            break;
        }

        /* ---- calls ---- */
        case RO(call):
        case RO(callm):
        case RO(callnew):
        case RO(callnewt):
        case RO(tailcall): {
            const uint16_t *ap = rc->args + in->x;
            int call_argc = in->y;
            JSValue r;
            SETPC();
            if (in->op == RO(call) || in->op == RO(callm) || in->op == RO(tailcall)) {
                JSValue fv = RB;
                if (likely(fv.tag() == JS_TAG_OBJECT)) {
                    JSObject *fp = JS_VALUE_GET_OBJ(fv);
                    if (likely(fp->class_id == JS_CLASS_BYTECODE_FUNCTION)) {
                        JSFunctionBytecode *fb = fp->u.func.function_bytecode;
                        if (likely(fb->vm_state == JS_VM_READY && fb->func_kind == JS_FUNC_NORMAL &&
                                   !fb->vm_code->keep_argv)) {
                            if (js_poll_interrupts(ctx)) {
                                r = JS_EXCEPTION;
                            } else {
                                /* the callee copies its arguments from our registers */
                                r = js_vm_call(ctx, fv, fp, fb,
                                                in->op == RO(callm) ? RC : JS_UNDEFINED,
                                                JS_UNDEFINED, call_argc, NULL, 0, NULL, ap, regs);
                            }
                            goto call_ret;
                        }
                    } else if (fp->class_id == JS_CLASS_C_FUNCTION) {
                        /* a native function borrows its arguments: no copy of the references */
                        for (int j = 0; j < call_argc; j++)
                            argbuf[j] = regs[ap[j]];
                        PROF_SET(1004);
                        r = js_call_c_function(ctx, fv, in->op == RO(callm) ? RC : JS_UNDEFINED,
                                               call_argc, (JSValueConst *)argbuf, 0);
                        goto call_ret;
                    }
                }
            }
            for (int j = 0; j < call_argc; j++)
                argbuf[j] = ctx->DupValue(regs[ap[j]]);
            PROF_SET(1004);
            switch ((IROp)in->op) {
            case IROp::callm:
                r = JS_CallInternal(ctx, RB, RC, JS_UNDEFINED, call_argc, argbuf, 0);
                break;
            case IROp::callnew:
                r = JS_CallConstructorInternal(ctx, RB, RB, call_argc, argbuf, 0);
                break;
            case IROp::callnewt:
                r = JS_CallConstructorInternal(ctx, RB, RC, call_argc, argbuf, 0);
                break;
            default:
                r = JS_CallInternal(ctx, RB, JS_UNDEFINED, JS_UNDEFINED,
                                    call_argc, argbuf, 0);
                break;
            }
            for (int j = 0; j < call_argc; j++)
                ctx->FreeValue(argbuf[j]);
            call_ret:
            if (unlikely(JS_IsException(r)))
                goto exception;
            if (in->op == RO(tailcall)) {
                ret_val = r;
                goto done;
            }
            set_value(ctx, &RA, r);
            break;
        }

        /* ---- arithmetic ---- */
        case RO(add_any): {
            JSValue op1 = RB, op2 = RC, r;
            if (likely(JSValue::both_int(op1, op2))) {
                int64_t s = (int64_t)op1.as_int() + op2.as_int();
                r = ((int)s != s) ? __JS_NewFloat64(ctx, (double)s) : ctx->NewInt32((int)s);
            } else if (JS_TAG_IS_FLOAT64(op1.tag()) || JS_TAG_IS_FLOAT64(op2.tag())) {
                double d1, d2;
                NUM_OPERAND(op1, d1, add_slow);
                NUM_OPERAND(op2, d2, add_slow);
                r = __JS_NewFloat64(ctx, d1 + d2);
            } else if (JS_IsString(op1) && JS_IsString(op2)) {
                SETPC();
                r = JS_ConcatString(ctx, ctx->DupValue(op1), ctx->DupValue(op2));
                if (JS_IsException(r))
                    goto exception;
            } else {
                goto add_slow;
            }
            set_value(ctx, &RA, r);
            break;
        }
        add_slow: {
            JSValue tmp[2];
            tmp[0] = ctx->DupValue(RB);
            tmp[1] = ctx->DupValue(RC);
            SETPC();
            if (js_add_slow(ctx, tmp + 2))
                goto exception;
            set_value(ctx, &RA, tmp[0]);
            break;
        }
        case RO(sub_any): {
            JSValue op1 = RB, op2 = RC, r;
            if (likely(JSValue::both_int(op1, op2))) {
                int64_t s = (int64_t)op1.as_int() - op2.as_int();
                r = ((int)s != s) ? __JS_NewFloat64(ctx, (double)s) : ctx->NewInt32((int)s);
            } else {
                double d1, d2;
                NUM_OPERAND(op1, d1, arith_slow);
                NUM_OPERAND(op2, d2, arith_slow);
                r = __JS_NewFloat64(ctx, d1 - d2);
            }
            set_value(ctx, &RA, r);
            break;
        }
        case RO(mul_any): {
            JSValue op1 = RB, op2 = RC, r;
            double d;
            if (likely(JSValue::both_int(op1, op2))) {
                int32_t v1 = op1.as_int(), v2 = op2.as_int();
                int64_t s = (int64_t)v1 * v2;
                if (unlikely((int)s != s)) {
                    d = (double)s;
                    goto mul_fp;
                }
                if (unlikely(s == 0 && (v1 | v2) < 0)) {
                    d = -0.0;
                    goto mul_fp;
                }
                r = ctx->NewInt32((int)s);
            } else {
                double d1, d2;
                NUM_OPERAND(op1, d1, arith_slow);
                NUM_OPERAND(op2, d2, arith_slow);
                d = d1 * d2;
            mul_fp:
                r = __JS_NewFloat64(ctx, d);
            }
            set_value(ctx, &RA, r);
            break;
        }
        case RO(div_any): {
            JSValue op1 = RB, op2 = RC;
            if (likely(JSValue::both_int(op1, op2))) {
                JSValue r = ctx->NewFloat64((double)op1.as_int() / (double)op2.as_int());
                set_value(ctx, &RA, r);
                break;
            }
            goto arith_slow;
        }
        case RO(mod_any): {
            JSValue op1 = RB, op2 = RC;
            if (likely(JSValue::both_int(op1, op2))) {
                int v1 = op1.as_int(), v2 = op2.as_int();
                if (likely(v1 >= 0 && v2 > 0)) {
                    set_value(ctx, &RA, ctx->NewInt32(v1 % v2));
                    break;
                }
            }
            goto arith_slow;
        }
        case RO(pow_any):
        arith_slow: {
            JSValue tmp[2];
            tmp[0] = ctx->DupValue(RB);
            tmp[1] = ctx->DupValue(RC);
            SETPC();
            if (js_binary_arith_slow(ctx, tmp + 2, (OPCodeEnum)in->y))
                goto exception;
            set_value(ctx, &RA, tmp[0]);
            break;
        }
        case RO(band_any):
        case RO(bor_any):
        case RO(bxor_any):
        case RO(shl_any):
        case RO(sar_any): {
            JSValue op1 = RB, op2 = RC;
            if (likely(JSValue::both_int(op1, op2))) {
                int32_t v1 = op1.as_int(), v2 = op2.as_int();
                int32_t r;
                switch (in->op) {
                case RO(band_any): r = v1 & v2; break;
                case RO(bor_any): r = v1 | v2; break;
                case RO(bxor_any): r = v1 ^ v2; break;
                case RO(shl_any): r = (int32_t)((uint32_t)v1 << (v2 & 0x1f)); break;
                default: r = v1 >> (v2 & 0x1f); break;
                }
                set_value(ctx, &RA, ctx->NewInt32(r));
            } else {
                JSValue tmp[2];
                tmp[0] = ctx->DupValue(op1);
                tmp[1] = ctx->DupValue(op2);
                SETPC();
                if (js_binary_logic_slow(ctx, tmp + 2, (OPCodeEnum)in->y))
                    goto exception;
                set_value(ctx, &RA, tmp[0]);
            }
            break;
        }
        case RO(shr_any): {
            JSValue op1 = RB, op2 = RC;
            if (likely(JSValue::both_int(op1, op2))) {
                uint32_t v2 = (uint32_t)op2.as_int() & 0x1f;
                set_value(ctx, &RA, ctx->NewUint32((uint32_t)op1.as_int() >> v2));
            } else {
                JSValue tmp[2];
                tmp[0] = ctx->DupValue(op1);
                tmp[1] = ctx->DupValue(op2);
                SETPC();
                if (js_shr_slow(ctx, tmp + 2))
                    goto exception;
                set_value(ctx, &RA, tmp[0]);
            }
            break;
        }
        case RO(neg_any): {
            JSValue op1 = RB;
            uint32_t tag = op1.tag();
            double d;
            if (tag == JS_TAG_INT || tag == JS_TAG_BOOL || tag == JS_TAG_NULL) {
                int val = op1.as_int();
                if (unlikely(val == 0)) {
                    d = -0.0;
                    goto neg_fp;
                }
                if (unlikely(val == INT32_MIN)) {
                    d = -(double)val;
                    goto neg_fp;
                }
                set_value(ctx, &RA, ctx->NewInt32(-val));
            } else if (JS_TAG_IS_FLOAT64(tag)) {
                d = -op1.as_float64();
            neg_fp:
                set_value(ctx, &RA, __JS_NewFloat64(ctx, d));
            } else {
                goto unary_slow;
            }
            break;
        }
        case RO(plus_any): {
            JSValue op1 = RB;
            uint32_t tag = op1.tag();
            if (tag == JS_TAG_INT || JS_TAG_IS_FLOAT64(tag))
                set_value(ctx, &RA, op1);
            else if (tag == JS_TAG_NULL || tag == JS_TAG_BOOL)
                set_value(ctx, &RA, ctx->NewInt32(op1.as_int()));
            else
                goto unary_slow;
            break;
        }
        case RO(inc_any): {
            JSValue op1 = RB;
            if (likely(op1.tag() == JS_TAG_INT && op1.as_int() != INT32_MAX)) {
                set_value(ctx, &RA, ctx->NewInt32(op1.as_int() + 1));
                break;
            }
            goto unary_slow;
        }
        case RO(dec_any): {
            JSValue op1 = RB;
            if (likely(op1.tag() == JS_TAG_INT && op1.as_int() != INT32_MIN)) {
                set_value(ctx, &RA, ctx->NewInt32(op1.as_int() - 1));
                break;
            }
            goto unary_slow;
        }
        unary_slow: {
            JSValue tmp[1];
            tmp[0] = ctx->DupValue(RB);
            SETPC();
            if (js_unary_arith_slow(ctx, tmp + 1, (OPCodeEnum)in->y))
                goto exception;
            set_value(ctx, &RA, tmp[0]);
            break;
        }
        case RO(bnot_any): {
            JSValue op1 = RB;
            if (likely(op1.tag() == JS_TAG_INT)) {
                set_value(ctx, &RA, ctx->NewInt32(~op1.as_int()));
            } else {
                JSValue tmp[1];
                tmp[0] = ctx->DupValue(op1);
                SETPC();
                if (js_not_slow(ctx, tmp + 1))
                    goto exception;
                set_value(ctx, &RA, tmp[0]);
            }
            break;
        }
        case RO(tonum_any): {
            JSValue op1 = RB, v;
            uint32_t tag = op1.tag();
            if (tag == JS_TAG_INT || JS_TAG_IS_FLOAT64(tag)) {
                v = op1;
            } else {
                SETPC();
                v = JS_ToNumericFree(ctx, ctx->DupValue(op1));
                if (JS_IsException(v))
                    goto exception;
            }
            set_value(ctx, &RA, v);
            break;
        }
        case RO(arrpush): {
            JSValue iv = regs[in->a + 1];
            if (unlikely(iv.tag() != JS_TAG_INT)) {
                SETPC();
                ctx->ThrowInternalError("invalid index for append");
                goto exception;
            }
            if (ctx->DefinePropertyValueUint32(RA, (uint32_t)iv.as_int(), ctx->DupValue(RB), JS_PROP_C_W_E) < 0) {
                SETPC();
                goto exception;
            }
            regs[in->a + 1] = ctx->NewInt32(iv.as_int() + 1);
            break;
        }
        case RO(arrappend): {
            JSValue tmp[3];
            tmp[0] = RA; tmp[1] = regs[in->a + 1]; tmp[2] = RB;
            SETPC();
            if (js_append_enumerate(ctx, tmp + 3))
                goto exception;
            regs[in->a + 1] = tmp[1];
            break;
        }
        case RO(applyfn): {
            JSValue r;
            SETPC();
            r = js_function_apply(ctx, regs[in->b], 2, (JSValueConst *)&regs[in->b + 1], in->x);
            if (unlikely(JS_IsException(r)))
                goto exception;
            set_value(ctx, &RA, r);
            break;
        }
        case RO(tostr_any): {
            JSValue v;
            SETPC();
            v = ctx->ToString(RB);
            if (JS_IsException(v))
                goto exception;
            set_value(ctx, &RA, v);
            break;
        }
        case RO(typeof_any): {
            JSAtom atom = js_operator_typeof(ctx, RB);
            set_value(ctx, &RA, ctx->AtomToString(atom));
            break;
        }

        /* ---- comparisons: the destination is a boolean register ---- */
        case RO(lt_any):
        case RO(le_any):
        case RO(gt_any):
        case RO(ge_any): {
            JSValue op1 = RB, op2 = RC;
            if (likely(JSValue::both_int(op1, op2))) {
                int32_t v1 = op1.as_int(), v2 = op2.as_int();
                int res;
                switch (in->op) {
                case RO(lt_any): res = v1 < v2; break;
                case RO(le_any): res = v1 <= v2; break;
                case RO(gt_any): res = v1 > v2; break;
                default: res = v1 >= v2; break;
                }
                RA = ctx->NewBool(res);
            } else if (JS_TAG_IS_FLOAT64(op1.tag()) || JS_TAG_IS_FLOAT64(op2.tag())) {
                double d1, d2;
                int res;
                NUM_OPERAND(op1, d1, rel_slow);
                NUM_OPERAND(op2, d2, rel_slow);
                switch (in->op) {
                case RO(lt_any): res = d1 < d2; break;
                case RO(le_any): res = d1 <= d2; break;
                case RO(gt_any): res = d1 > d2; break;
                default: res = d1 >= d2; break;
                }
                RA = ctx->NewBool(res);
            } else {
                goto rel_slow;
            }
            break;
        }
        rel_slow: {
            JSValue tmp[2];
            tmp[0] = ctx->DupValue(RB);
            tmp[1] = ctx->DupValue(RC);
            SETPC();
            if (js_relational_slow(ctx, tmp + 2, (OPCodeEnum)in->y))
                goto exception;
            RA = tmp[0];
            break;
        }
        case RO(eq_any):
        case RO(ne_any): {
            JSValue op1 = RB, op2 = RC;
            int inv = in->op == RO(ne_any);
            if (likely(JSValue::both_int(op1, op2))) {
                RA = ctx->NewBool((op1.as_int() == op2.as_int()) ^ inv);
            } else if (op1.tag() == JS_TAG_STRING && op2.tag() == JS_TAG_STRING) {
                RA = ctx->NewBool(js_string_eq(ctx, JS_VALUE_GET_STRING(op1),
                                               JS_VALUE_GET_STRING(op2)) ^ inv);
            } else {
                JSValue tmp[2];
                tmp[0] = ctx->DupValue(op1);
                tmp[1] = ctx->DupValue(op2);
                SETPC();
                if (js_eq_slow(ctx, tmp + 2, inv))
                    goto exception;
                RA = tmp[0];
            }
            break;
        }
        case RO(seq_any):
        case RO(sne_any): {
            JSValue op1 = RB, op2 = RC;
            int inv = in->op == RO(sne_any);
            int res;
            if (likely(JSValue::both_int(op1, op2))) {
                res = op1.as_int() == op2.as_int();
            } else if (op1.tag() == JS_TAG_OBJECT) {
                res = op2.tag() == JS_TAG_OBJECT &&
                    JS_VALUE_GET_OBJ(op1) == JS_VALUE_GET_OBJ(op2);
            } else {
                SETPC();
                res = js_strict_eq(ctx, op1, op2);
            }
            RA = ctx->NewBool(res ^ inv);
            break;
        }
        case RO(lnot_any): {
            JSValue v = RB;
            int res;
            if ((uint32_t)v.tag() <= JS_TAG_UNDEFINED)
                res = v.as_int() != 0;
            else
                res = ctx->ToBool(v);
            RA = ctx->NewBool(!res);
            break;
        }
        case RO(isundef_any):
            RA = ctx->NewBool(RB.tag() == JS_TAG_UNDEFINED);
            break;
        case RO(isnull_any):
            RA = ctx->NewBool(RB.tag() == JS_TAG_NULL);
            break;
        case RO(isundefnull_any):
            RA = ctx->NewBool(RB.tag() == JS_TAG_UNDEFINED || RB.tag() == JS_TAG_NULL);
            break;
        case RO(instanceof_any):
        case RO(in_any):
        case RO(delete_any): {
            JSValue tmp[2];
            int ret;
            tmp[0] = ctx->DupValue(RB);
            tmp[1] = ctx->DupValue(RC);
            SETPC();
            if (in->op == RO(instanceof_any))
                ret = js_operator_instanceof(ctx, tmp + 2);
            else if (in->op == RO(in_any))
                ret = js_operator_in(ctx, tmp + 2);
            else
                ret = js_operator_delete(ctx, tmp + 2);
            if (unlikely(ret)) {
                ctx->FreeValue(tmp[0]);
                ctx->FreeValue(tmp[1]);
                goto exception;
            }
            RA = tmp[0];
            break;
        }
        default:
            ctx->ThrowInternalError("invalid register opcode");
            goto exception;
        }
    }

 exception:
    if (is_backtrace_needed(ctx, rt->current_exception)) {
        sf->cur_pc = b->byte_code_buf + rc->src_pc[ip - 1 - insts] + 1;
        build_backtrace(ctx, rt->current_exception, NULL, 0, 0, 0);
    }
    if (nhandlers > 0 && !rt->current_exception_is_uncatchable) {
        const RXInst *h = handlers[--nhandlers];
        JSValue e = rt->current_exception;
        rt->current_exception = JS_UNINITIALIZED;
        set_value(ctx, &regs[h->a], e);
        ip = insts + h->x;
        goto resume;
    }
    ret_val = JS_EXCEPTION;
 done:
    PROF_SET(1001);
    if (as) {
        /* the driver closes the variables and frees the frame */
        sf->cur_sp = regs + nregs + as->argc + 1;
        rt->call_stack_top = (uint8_t *)argbuf;
        rt->current_stack_frame = sf->prev_frame;
        return ret_val;
    }
    if (unlikely(b->var_ref_count != 0))
        close_var_refs(rt, b, sf);
    PROF_SET(1007);
    for (i = 0; i < nregs; i++)
        ctx->FreeValue(regs[i]);
    rt->call_stack_top = (uint8_t *)regs;
    rt->current_stack_frame = sf->prev_frame;
    return ret_val;
#undef RA
#undef RB
#undef RC
#undef SETPC
#undef NUM_OPERAND
}
