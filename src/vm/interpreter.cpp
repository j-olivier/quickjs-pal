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
    JSShape *shape;       /* receiver shape, NULL when empty or off */
    JSShape *hsh;      /* shape of the prototype that holds the property */
    uint32_t index;      /* property index in the holder */
    uint8_t kind;
    uint8_t misses;
};

struct JSVMCode {
    RegIC *ics;
    uint32_t nics;
    RXInst *instructions;
    uint32_t ninsts;
    uint16_t *arguments;      /* argument registers of all calls */
    uint32_t *sourceProgramCounter;    /* stack bytecode offset of each instruction */
    uint32_t registerCount;
    uint32_t maximumArgumentCount;
    bool keepArgumentValues;      /* builds an arguments object: the caller keeps its argument array */
};

#define RO(name) ((uint16_t)IROp::name)

#ifdef JS_VM_PROFILE
/* Profiling build only (-DJS_VM_PROFILE): sampled time per opcode (including the C
   helpers an opcode calls). Add -DJS_VM_PROFILE_COUNTS for dynamic opcode counts and
   opcode pairs (slower: the counters disturb the timings). */
#include <windows.h>
#define PROF_N 1024
static uint64_t profCount[PROF_N];
static uint32_t profPair[PROF_N][PROF_N];
static uint64_t profTicks[PROF_N + 1];
static uint64_t profCalls;
static volatile uint32_t profCurrent = PROF_N;
static uint32_t profPrevious;
static volatile int profStop;
static int profStarted;

static DWORD WINAPI profSampler(LPVOID)
{
    LARGE_INTEGER f, t, next;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&next);
    while (!profStop) {
        next.QuadPart += f.QuadPart / 20000; /* 50 us */
        do { QueryPerformanceCounter(&t); } while (t.QuadPart < next.QuadPart && !profStop);
        profTicks[profCurrent]++;
    }
    return 0;
}
static inline void profHit(uint32_t o)
{
    if (unlikely(!profStarted)) {
        profStarted = 1;
        CreateThread(NULL, 0, profSampler, NULL, 0, NULL);
    }
    profCurrent = o;
#ifdef JS_VM_PROFILE_COUNTS
    if (o < PROF_N) {
        profCount[o]++;
        profPair[profPrevious][o]++;
        profPrevious = o;
    }
#endif
}
static const char *profName(uint32_t o)
{
    static const char *const ldk[] = { "ldk_int", "ldk_cpool", "ldk_bool", "ldk_atom", "ldk_empty" };
    if (o < (uint32_t)IROp::count)
        return operationTable[o].name;
    if (o - (uint32_t)IROp::count < 5)
        return ldk[o - (uint32_t)IROp::count];
    if (o >= 1000 && o < 1010) {
        static const char *const v[] = { "[call prologue]", "[call epilogue]", "[getf slow]", "[setf slow]", "[call non-bytecode]", "[ldglobal slow]", "[prologue: args+init]", "[epilogue: free regs]", "[prologue: frame setup]", "[unused]" };
        return v[o - 1000];
    }
    return "?";
}
static void profDump(JSPal *pal)
{
    uint64_t tot = 0, ttot = 0;
    uint32_t i, j, k;
    profStop = 1;
    for (i = 0; i < PROF_N; i++) { tot += profCount[i]; }
    for (i = 0; i <= PROF_N; i++) { ttot += profTicks[i]; }
    jspal_printf(pal, "\nprofile: %llu instructions, %llu samples (50us)\n", (unsigned long long)tot, (unsigned long long)ttot);
    jspal_printf(pal, "%-18s %12s %6s %8s %6s %8s\n", "op", "count", "%", "samples", "%t", "t/inst");
    for (k = 0; k < 30; k++) {
        uint64_t best = 0; uint32_t bi = PROF_N;
        for (i = 0; i < PROF_N; i++)
            if (profTicks[i] > best) { best = profTicks[i]; bi = i; }
        if (bi == PROF_N) break;
        jspal_printf(pal, "%-18s %12llu %5.1f%% %8llu %5.1f%% %8.2f\n", profName(bi), (unsigned long long)profCount[bi],
                     100.0 * profCount[bi] / (tot ? tot : 1), (unsigned long long)best, 100.0 * best / (ttot ? ttot : 1),
                     profCount[bi] ? best * 50000.0 / profCount[bi] : 0.0);
        profTicks[bi] = 0;
    }
    jspal_printf(pal, "\ntop opcode pairs (previous -> next):\n");
    for (k = 0; k < 30; k++) {
        uint32_t best = 0, bi = 0, bj = 0;
        for (i = 0; i < PROF_N; i++)
            for (j = 0; j < PROF_N; j++)
                if (profPair[i][j] > best) { best = profPair[i][j]; bi = i; bj = j; }
        if (!best) break;
        jspal_printf(pal, "%-18s -> %-18s %12u %5.1f%%\n", profName(bi), profName(bj), best, 100.0 * best / (tot ? tot : 1));
        profPair[bi][bj] = 0;
    }
    jspal_printf(pal, "calls: %llu\n", (unsigned long long)profCalls);
}
#define PROF_HIT(o) profHit(o)
#define PROF_SET(o) (profCurrent = (o))
#else
#define PROF_SET(o) ((void)0)
#define PROF_HIT(o) ((void)0)
#endif


static void *jsVmAllocateCallback(void *opaque, void *pointer, size_t size)
{
    JSRuntime *runtime = (JSRuntime *)opaque;
    if (size == 0) {
        if (pointer)
            runtime->Free(pointer);
        return NULL;
    }
    if (!pointer)
        return runtime->Malloc(size);
    return runtime->Realloc(pointer, size);
}

/* handlers make every instruction of a try region an edge to the handler: the
   optimisation passes do not model it, so such functions are left unoptimised */
static bool jsVmHasTry(const IRFunc &f)
{
    for (uint32_t i = 0; i < f.ninsts; i++)
        if (f.instructions[i].op == (uint16_t)IROp::settry ||
            f.instructions[i].op == (uint16_t)IROp::forof_start ||
            f.instructions[i].op == (uint16_t)IROp::forawait_start ||
            f.instructions[i].op == (uint16_t)IROp::evalcall_any ||
            f.instructions[i].op == (uint16_t)IROp::evalapply_any ||
            f.instructions[i].op == (uint16_t)IROp::makeref_any ||
            f.instructions[i].op == (uint16_t)IROp::forof_next ||
            f.instructions[i].op == (uint16_t)IROp::arrpush ||
            f.instructions[i].op == (uint16_t)IROp::arrappend ||
            f.instructions[i].op == (uint16_t)IROp::applyfn ||
            f.instructions[i].op == (uint16_t)IROp::susp ||
            f.instructions[i].op == (uint16_t)IROp::ginit ||
            f.instructions[i].op == (uint16_t)IROp::defclass_any ||
            f.instructions[i].op == (uint16_t)IROp::defmethod_any ||
            f.instructions[i].op == (uint16_t)IROp::putsuperval_any ||
            f.instructions[i].op == (uint16_t)IROp::getsuperval_any)
            return true;
    return false;
}

static void jsVmFreeCode(JSRuntime *runtime, JSVMCode *registerCode)
{
    if (!registerCode)
        return;
    for (uint32_t i = 0; i < 2 * registerCode->nics; i++) {
        runtime->FreeShapeNull(registerCode->ics[i].shape);
        runtime->FreeShapeNull(registerCode->ics[i].hsh);
    }
    runtime->Free(registerCode->ics);
    runtime->Free(registerCode->instructions);
    runtime->Free(registerCode->arguments);
    runtime->Free(registerCode->sourceProgramCounter);
    runtime->Free(registerCode);
}

/* the collector: the shapes named by the inline caches are children of the bytecode */
static void jsVmMark(JSRuntime *runtime, JSFunctionBytecode *b, JS_MarkFunc *markFunction)
{
    JSVMCode *registerCode = b->vmCode;
    if (!registerCode)
        return;
    for (uint32_t i = 0; i < 2 * registerCode->nics; i++) {
        if (registerCode->ics[i].shape)
            markFunction(runtime, &registerCode->ics[i].shape->header);
        if (registerCode->ics[i].hsh)
            markFunction(runtime, &registerCode->ics[i].hsh->header);
    }
}

static void jsVmFree(JSRuntime *runtime, JSFunctionBytecode *b)
{
    jsVmFreeCode(runtime, b->vmCode);
    b->vmCode = NULL;
    b->vmState = JS_VM_UNTRIED;
}

/* map the stack opcode used by the slow paths */
static int jsVmSlowOpcode(IROp op)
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
    uint32_t ready, s2rFail, verifyFail, predecodeFail, otherFail;
    uint32_t optReplaced, optRemoved, optSkipped;
    uint64_t callsRegister, callsStack;
    uint32_t s2rOperations[512];
    uint32_t plainDateOperations[512];
    uint32_t codegenReady, codegenFallback, codegenDropped;
    const char *lastWhy;
    struct { const char *why; uint32_t n; } codegenWhy[48];
    int ncodegenWhy;
};
static JSVMStats jsVmStats;

/* a function the direct emitter gave up on, with the reason */
static void jsVmNoteCodegen(void *, const char *why)
{
    JSVMStats &st = jsVmStats;
    st.codegenDropped++;
    st.lastWhy = why;
    for (int i = 0; i < st.ncodegenWhy; i++) {
        if (st.codegenWhy[i].why == why || !strcmp(st.codegenWhy[i].why, why)) {
            st.codegenWhy[i].n++;
            return;
        }
    }
    if (st.ncodegenWhy < 48) {
        st.codegenWhy[st.ncodegenWhy].why = why;
        st.codegenWhy[st.ncodegenWhy].n = 1;
        st.ncodegenWhy++;
    }
}

/* Predecode verified register code. Returns NULL if an operation is not
   implemented by this interpreter or the code is malformed. */
static JSVMCode *jsVmPredecode(JSRuntime *runtime, const IRFunc &f,
                                   const uint32_t *words, uint32_t nwords)
{
    JSVMCode *registerCode = NULL;
    uint32_t *wordidx = NULL;
    uint32_t position, n, ninsts = 0, parameterCountTotal = 0, maximumArgumentCount = 0;
    uint32_t nics = 0;
    Inst in;
    bool ok = false;

    wordidx = (uint32_t *)runtime->Malloc(((size_t)nwords + 1) * sizeof(uint32_t));
    registerCode = (JSVMCode *)runtime->Mallocz(sizeof(*registerCode));
    if (!wordidx || !registerCode)
        goto done;
    for (position = 0; position <= nwords; position++)
        wordidx[position] = 0xffffffffu;
    for (position = 0; position < nwords;) {
        n = instructionDecode(words + position, nwords - position, &in);
        if (!n)
            goto done;
        wordidx[position] = ninsts++;
        if (in.op == RO(getf_any) || in.op == RO(setf_any))
            nics++;
        if (op_info(in.op).cls == InstClass::CALL) {
            parameterCountTotal += in.argumentCount;
            if (in.argumentCount > maximumArgumentCount)
                maximumArgumentCount = in.argumentCount;
        }
        position += n;
    }
    if (ninsts != f.ninsts || ninsts == 0)
        goto done;

    registerCode->instructions = (RXInst *)runtime->Mallocz((size_t)ninsts * sizeof(RXInst));
    registerCode->sourceProgramCounter = (uint32_t *)runtime->Malloc((size_t)ninsts * sizeof(uint32_t));
    registerCode->arguments = (uint16_t *)runtime->Malloc(((size_t)parameterCountTotal + 1) * sizeof(uint16_t));
    registerCode->ics = (RegIC *)runtime->Mallocz(((size_t)nics * 2 + 1) * sizeof(RegIC));
    if (!registerCode->ics)
        goto done;
    registerCode->nics = nics;
    nics = 0;
    if (!registerCode->instructions || !registerCode->sourceProgramCounter || !registerCode->arguments)
        goto done;
    registerCode->ninsts = ninsts;
    registerCode->registerCount = f.registerCount;
    registerCode->maximumArgumentCount = maximumArgumentCount;

    {
        uint32_t index = 0, argpos = 0;
        for (position = 0; position < nwords; index++) {
            RXInst *x = &registerCode->instructions[index];
            uint64_t payload = 0;
            n = instructionDecode(words + position, nwords - position, &in);
            if (!n)
                goto done;
            x->op = in.op;
            x->a = (uint16_t)in.a;
            x->b = (uint16_t)in.b;
            x->c = (uint16_t)in.c;
            registerCode->sourceProgramCounter[index] = f.instructions[index].sourceProgramCounter;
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
                x->y = jsVmSlowOpcode(op);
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
                if (in.b + 1u >= f.registerCount)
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
                if (in.a + 1u + (in.imm & 0xffffu) > f.registerCount)
                    goto done;
                x->x = in.imm;
                break;
            case IROp::evalapply_any:
                if (in.a + 1u >= f.registerCount)
                    goto done;
                x->x = in.imm;
                break;
            case IROp::makeref_any:
            case IROp::makegref_any:
                if (in.a + 1u >= f.registerCount)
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
                if (in.b + 1u >= f.registerCount)
                    goto done;
                x->x = 0;
                break;
            case IROp::itercall_any:
                if (in.a + 1u >= f.registerCount)
                    goto done;
                x->x = in.imm;
                break;
            case IROp::getvaldone_any:
                if (in.a + 1u >= f.registerCount)
                    goto done;
                x->x = 0;
                break;
            case IROp::chkiterobj:
                x->x = 0;
                break;
            case IROp::forawait_start:
            case IROp::forof_start:
            case IROp::forof_next:
                if (in.a + 1u >= f.registerCount || in.b + 1u >= f.registerCount)
                    goto done;
                if (op != IROp::forof_next) {
                    x->x = 0;
                    break;
                }
                goto branchTarget;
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
                registerCode->keepArgumentValues = true;
                break;
            case IROp::privsym_any:
                x->x = (int32_t)(uint32_t)payload;
                break;
            case IROp::getsuperval_any:
                if (in.b + 2u >= f.registerCount)
                    goto done;
                x->x = 0;
                break;
            case IROp::putsuperval_any:
                if (in.a + 3u >= f.registerCount)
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
                if (in.a < need || in.a > f.registerCount)
                    goto done;
                x->x = (int32_t)(uint32_t)payload;
                x->y = (int32_t)(uint32_t)(payload >> 32);
                break;
            }
            case IROp::arrpush:
            case IROp::arrappend:
                if (in.a + 1u >= f.registerCount)
                    goto done;
                x->x = 0;
                break;
            case IROp::applyfn:
                if (in.b + 2u >= f.registerCount)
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
                registerCode->keepArgumentValues = true;
                break;
            case IROp::special_any:
                x->x = in.imm;
                if (in.imm == 0 || in.imm == 1)
                    registerCode->keepArgumentValues = true;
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
            branchTarget: {
                int64_t tw = (int64_t)position + n + in.imm;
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
                x->c = (uint16_t)(operationHasThis(in.op) ? in.thisreg : 0);
                x->x = (int32_t)argpos;
                x->y = (int32_t)in.argumentCount;
                for (uint32_t i = 0; i < in.argumentCount; i++)
                    registerCode->arguments[argpos++] = (uint16_t)instructionArgument(in, i);
                break;
            }
            default:
                if (in.op < 512)
                    jsVmStats.plainDateOperations[in.op]++;
                goto done;
            }
            position += n;
        }
    }
    ok = true;
 done:
    if (wordidx)
        runtime->Free(wordidx);
    if (!ok) {
        jsVmFreeCode(runtime, registerCode);
        return NULL;
    }
    return registerCode;
}

/* debug: print the register IR of each converted function (QJS_IRDUMP) */
static noInline void jsVmDumpIr(JSRuntime *runtime, const IRFunc &f, uint32_t parameterCount)
{
    char line[200];
    jspal_printf(runtime->pal, "--- func nregs=%u nargs=%u\n", f.registerCount, parameterCount);
    for (uint32_t q = 0; q < f.ninsts; q++) {
        irDumpInstruction(f, q, line, sizeof line);
        jspal_printf(runtime->pal, "%3u %s\n", q, line);
    }
}

/* Convert (or take the IR emitted by the compiler), verify and predecode the
   function. Sets b->vm_state. */
static void jsVmPrepare2(JSContext *context, JSFunctionBytecode *b, IRFunc *pre)
{
    JSRuntime *runtime = context->runtime;
    RegAllocator al = { runtime, jsVmAllocateCallback };
    IRFunc f;
    struct { uint32_t nparams; bool usesMappedArguments; } result;
    uint32_t *atoms = NULL, *words = NULL, nwords = 0;
    ConstKind *kinds = NULL;
    JSVMCode *registerCode = NULL;

    b->vmState = JS_VM_UNSUPPORTED;
    if (b->byteCodeLength <= 0) {
        if (runtime->dumpIr)
            jspal_printf(runtime->pal, "--- conversion failed: no bytecode\n");
        if (pre)
            pre->destroy();
        return;
    }

    f.initialize(al);
    if (pre) {
        f = *pre; /* ownership moves here */
        memset(&result, 0, sizeof(result));
        result.nparams = b->arg_count;
        for (uint32_t i = 0; i < f.ninsts; i++)
            if (f.instructions[i].op == (uint16_t)IROp::special_any &&
                f.instructions[i].imm == (int32_t)OPSpecialObjectEnum::OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS)
                result.usesMappedArguments = true;
        goto haveIr;
    }
    /* the code is the IR emitted by the compiler or read from serialized code */
    goto done;
    haveIr:
    if (f.registerCount > 60000)
        goto done;
    if (runtime->vmOpt != 2 && !jsVmHasTry(f)) {
        OptStats os;
        OptInput oi = {};
        uint8_t *captured = NULL;
        uint32_t nfixed = (uint32_t)b->arg_count + (uint32_t)b->variableCount;
        if (b->vardefs && nfixed) {
            captured = (uint8_t *)runtime->Mallocz(nfixed);
            if (!captured)
                goto done;
            for (uint32_t v = 0; v < nfixed; v++)
                captured[v] = b->vardefs[v].isCaptured;
            if (result.usesMappedArguments)
                for (uint32_t v = 0; v < (uint32_t)b->arg_count; v++)
                    captured[v] = 1;
        }
        oi.nfixed = nfixed;
        oi.captured = captured;
        bool okOpt = irCopyPropagate(&f, oi, &os);
        if (captured)
            runtime->Free(captured);
        if (!okOpt)
            goto done;
        jsVmStats.optReplaced += os.replaced;
        jsVmStats.optRemoved += os.removed;
        jsVmStats.optSkipped += os.skippedLiveness;
    }
    if (runtime->vmOpt != 2 && !jsVmHasTry(f)) {
        TypeInput ti = {};
        TypeStats ts;
        uint32_t nfixed2 = (uint32_t)b->arg_count + (uint32_t)b->variableCount;
        uint8_t *cap2 = NULL;
        if (b->vardefs && nfixed2) {
            cap2 = (uint8_t *)runtime->Mallocz(nfixed2);
            if (!cap2)
                goto done;
            for (uint32_t v = 0; v < nfixed2; v++)
                cap2[v] = b->vardefs[v].isCaptured;
            if (result.usesMappedArguments)
                for (uint32_t v = 0; v < (uint32_t)b->arg_count; v++)
                    cap2[v] = 1;
        }
        ti.parameterCount = (uint32_t)b->arg_count;
        ti.nfixed = nfixed2;
        ti.captured = cap2;
        uint8_t *cpf = NULL, *vtp = NULL;
        if (b->vardefs && nfixed2) {
            vtp = (uint8_t *)runtime->Mallocz(nfixed2);
            if (!vtp) {
                if (cap2)
                    runtime->Free(cap2);
                goto done;
            }
            for (uint32_t v = 0; v < nfixed2; v++)
                vtp[v] = (uint8_t)b->vardefs[v].var_type;
            ti.var_type = vtp;
        }
        if (b->constantPoolCount > 0) {
            cpf = (uint8_t *)runtime->Mallocz((size_t)b->constantPoolCount);
            if (!cpf) {
                if (cap2)
                    runtime->Free(cap2);
                if (vtp)
                    runtime->Free(vtp);
                goto done;
            }
            for (int c = 0; c < b->constantPoolCount; c++)
                cpf[c] = JS_TAG_IS_FLOAT64(b->constantPool[c].tag());
            ti.constantPoolF64 = cpf;
            ti.ncpool = (uint32_t)b->constantPoolCount;
        }
        bool okTy = irForwardTypes(&f, ti, &ts);
        if (okTy)
            okTy = irTypeLocals(&f, ti, &ts);
        if (okTy) {
            ti.typedLocals = true;
            okTy = irForwardTypes(&f, ti, &ts);
        }
        if (okTy) {
            OptInput oi2 = {};
            oi2.typedOk = true;
            OptStats os2;
            oi2.nfixed = nfixed2;
            oi2.captured = cap2;
            okTy = irCopyPropagate(&f, oi2, &os2);
        }
        if (cpf)
            runtime->Free(cpf);
        if (vtp)
            runtime->Free(vtp);
        if (cap2)
            runtime->Free(cap2);
        if (!okTy)
            goto done;
    }
    if (runtime->dumpIr)
        jsVmDumpIr(runtime, f, (uint32_t)b->arg_count);
    if (!f.encode(&words, &nwords))
        goto done;

    kinds = (ConstKind *)runtime->Malloc(((size_t)f.nconsts + 1) * sizeof(ConstKind));
    if (!kinds)
        goto done;
    for (uint32_t k = 0; k < f.nconsts; k++)
        kinds[k] = f.consts[k].kind;
    {
        FuncDesc d;
        memset(&d, 0, sizeof(d));
        d.code = words;
        d.ncode = nwords;
        d.registerTypes = f.registerTypes;
        d.registerCount = f.registerCount;
        d.constKinds = kinds;
        d.nconsts = f.nconsts;
        d.nparams = result.nparams;
        VerifyResult vr = verifyFunction(d, al);
        if (!vr.ok()) {
                if (runtime->dumpIr)
                    jspal_printf(runtime->pal, "--- verify: %s at word %u\n", verifyErrorName(vr.error), (unsigned)vr.programCounter);
                jsVmStats.verifyFail++;
                goto done;
            }
    }
    registerCode = jsVmPredecode(runtime, f, words, nwords);
    if (!registerCode) {
        jsVmStats.predecodeFail++;
        goto done;
    }
    jsVmStats.ready++;
    b->vmCode = registerCode;
    b->vmState = JS_VM_READY;
 done:
    if (runtime->dumpIr && b->vmState != JS_VM_READY)
        jspal_printf(runtime->pal, "--- conversion failed: %s (op %d, pc %u)\n", f.error ? f.error : "direct IR rejected", -1, 0u);
    if (words)
        irFreeWords(al, words);
    if (kinds)
        runtime->Free(kinds);
    if (atoms)
        runtime->Free(atoms);
    f.destroy();
}

static void jsVmPrepare(JSContext *context, JSFunctionBytecode *b)
{
    IRFunc *pre = b->ir;
    if (pre) {
        b->ir = NULL;
        jsVmPrepare2(context, b, pre);
        context->runtime->Free(pre);
        if (b->vmState == JS_VM_READY) {
            jsVmStats.codegenReady++;
            return;
        }
        /* rejected: use the stack bytecode */
        jsVmStats.codegenFallback++;
    }
    jsVmPrepare2(context, b, NULL);
}

static forceInline BOOL jsVmReady(JSContext *context, JSFunctionBytecode *b)
{
    if (unlikely(b->vmState == JS_VM_UNTRIED))
        jsVmPrepare(context, b);
    if (likely(b->vmState == JS_VM_READY)) {
        return TRUE;
    }
    jsVmStats.callsStack++;
    return FALSE;
}

/* debug: print conversion and call coverage (QJS_VMSTAT) */
void JS_VMDumpStats(JSRuntime *runtime)
{
    JSPal *pal = runtime->GetRuntimePal();
    const JSVMStats &s = jsVmStats;
#ifdef JS_VM_PROFILE
    profDump(pal);
#endif
    jspal_printf(pal, "regvm: functions ready=%u s2r_fail=%u verify_fail=%u predecode_fail=%u\n",
                 s.ready, s.s2rFail, s.verifyFail, s.predecodeFail);
    jspal_printf(pal, "regvm: copy propagation replaced=%u removed=%u skipped=%u\n",
                 s.optReplaced, s.optRemoved, s.optSkipped);
    if (s.codegenReady || s.codegenFallback || s.codegenDropped)
        jspal_printf(pal, "regvm: direct emission ready=%u rejected=%u dropped at compile time=%u\n",
                     s.codegenReady, s.codegenFallback, s.codegenDropped);
    for (int i = 0; i < s.ncodegenWhy; i++)
        jspal_printf(pal, "regvm: direct dropped: %-32s %u\n", s.codegenWhy[i].why, s.codegenWhy[i].n);
    jspal_printf(pal, "regvm: calls that fell back to the stack VM=%llu\n",
                 (unsigned long long)s.callsStack);
    for (unsigned i = 0; i < 512; i++)
        if (s.plainDateOperations[i])
            jspal_printf(pal, "regvm: reg op not implemented %-24s %u\n",
                         op_info((uint16_t)i).name, s.plainDateOperations[i]);
}

/* property read with the own-property fast path of the stack interpreter */
static forceInline JSValue jsVmGetField(JSContext *context, JSValueConst object,
                                             JSAtom atom)
{
    if (likely(object.tag() == JS_TAG_OBJECT)) {
        JSObject *p = JS_VALUE_GET_OBJ(object);
        for (;;) {
            JSProperty *propertySlot;
            JSShapeProperty *shapeProperty = findOwnProperty(&propertySlot, p, atom);
            if (shapeProperty) {
                if (unlikely(shapeProperty->flags & JS_PROP_TMASK))
                    break;
                return context->DupValue(propertySlot->u.value);
            }
            if (unlikely(p->isExotic))
                break;
            p = p->shape->prototype;
            if (!p)
                return JS_UNDEFINED;
        }
    }
    return context->GetPropertyInternal(object, atom, object, 0);
}

static void jsVmInlineCacheReset(JSRuntime *runtime, RegIC *inlineCache)
{
    runtime->FreeShapeNull(inlineCache->shape);
    runtime->FreeShapeNull(inlineCache->hsh);
    inlineCache->shape = inlineCache->hsh = NULL;
    inlineCache->kind = JS_VM_IC_EMPTY;
}

/* A site has two entries: the first one in ics[site], the second in ics[nics + site]. The
   miss counter and the OFF state live in the first. */
static void jsVmInlineCacheOff(JSRuntime *runtime, RegIC *inlineCache, RegIC *ic2)
{
    jsVmInlineCacheReset(runtime, ic2);
    jsVmInlineCacheReset(runtime, inlineCache);
    inlineCache->kind = JS_VM_IC_OFF;
}

/* nothing to cache here: count it like a miss; a site that keeps missing is not worth caching */
static void jsVmInlineCacheGiveup(JSRuntime *runtime, RegIC *inlineCache, RegIC *ic2)
{
    if (inlineCache->kind != JS_VM_IC_OFF && ++inlineCache->misses >= 16)
        jsVmInlineCacheOff(runtime, inlineCache, ic2);
}

/* the entry to fill: the free one, else the second one is replaced; NULL when the site is off */
static RegIC *jsVmInlineCacheTarget(JSRuntime *runtime, RegIC *inlineCache, RegIC *ic2)
{
    if (inlineCache->kind == JS_VM_IC_OFF)
        return NULL;
    if (inlineCache->kind == JS_VM_IC_EMPTY)
        return inlineCache;
    if (ic2->kind == JS_VM_IC_EMPTY)
        return ic2;
    jsVmInlineCacheReset(runtime, ic2);
    if (++inlineCache->misses >= 16) {
        jsVmInlineCacheOff(runtime, inlineCache, ic2);
        return NULL;
    }
    return ic2;
}

/* Record where a property read found its value. Only plain data properties of
   shared shapes are cached. */
static noInline void jsVmInlineCacheFillGet(JSRuntime *runtime, RegIC *ic0, RegIC *ic2, JSObject *p, JSAtom atom)
{
    JSProperty *propertySlot;
    JSShapeProperty *shapeProperty;
    JSShape *shape = p->shape;
    RegIC *inlineCache = jsVmInlineCacheTarget(runtime, ic0, ic2);
    if (!inlineCache)
        return;
    if (!shape->isHashed) {
        jsVmInlineCacheGiveup(runtime, ic0, ic2);
        return;
    }
    shapeProperty = findOwnProperty(&propertySlot, p, atom);
    if (shapeProperty) {
        if (shapeProperty->flags & JS_PROP_TMASK) {
            jsVmInlineCacheGiveup(runtime, ic0, ic2);
            return;
        }
        inlineCache->shape = jsDuplicateShape(shape);
        inlineCache->index = (uint32_t)(propertySlot - p->property);
        inlineCache->kind = JS_VM_IC_OWN;
        return;
    }
    JSObject *h = shape->prototype;
    if (p->isExotic || !h || !h->shape->isHashed) {
        jsVmInlineCacheGiveup(runtime, ic0, ic2);
        return;
    }
    shapeProperty = findOwnProperty(&propertySlot, h, atom);
    if (!shapeProperty || (shapeProperty->flags & JS_PROP_TMASK)) {
        jsVmInlineCacheGiveup(runtime, ic0, ic2);
        return;
    }
    inlineCache->shape = jsDuplicateShape(shape);
    inlineCache->hsh = jsDuplicateShape(h->shape);
    inlineCache->index = (uint32_t)(propertySlot - h->property);
    inlineCache->kind = JS_VM_IC_PROTO;
}

static noInline void jsVmInlineCacheFillSet(JSRuntime *runtime, RegIC *ic0, RegIC *ic2, JSObject *p, JSAtom atom)
{
    JSProperty *propertySlot;
    JSShapeProperty *shapeProperty;
    JSShape *shape = p->shape;
    RegIC *inlineCache = jsVmInlineCacheTarget(runtime, ic0, ic2);
    if (!inlineCache)
        return;
    shapeProperty = shape->isHashed ? findOwnProperty(&propertySlot, p, atom) : NULL;
    if (!shapeProperty || (shapeProperty->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) != JS_PROP_WRITABLE) {
        jsVmInlineCacheGiveup(runtime, ic0, ic2);
        return;
    }
    inlineCache->shape = jsDuplicateShape(shape);
    inlineCache->index = (uint32_t)(propertySlot - p->property);
    inlineCache->kind = JS_VM_IC_OWN;
}

/* misses stay out of the interpreter loop so its hot paths keep their registers */
static noInline JSValue jsVmGetfSlow(JSContext *context, RegIC *inlineCache, RegIC *ic2, JSValueConst o, JSAtom atom)
{
    if (o.tag() == JS_TAG_OBJECT && inlineCache->kind != JS_VM_IC_OFF) {
        JSObject *po = JS_VALUE_GET_OBJ(o);
        if (po->shape == ic2->shape) {
            if (ic2->kind == JS_VM_IC_OWN)
                return context->DupValue(po->property[ic2->index].u.value);
            JSObject *h = po->shape->prototype;
            if (ic2->kind == JS_VM_IC_PROTO && h && h->shape == ic2->hsh && !po->isExotic)
                return context->DupValue(h->property[ic2->index].u.value);
        }
        jsVmInlineCacheFillGet(context->runtime, inlineCache, ic2, po, atom);
    }
    return jsVmGetField(context, o, atom);
}

/* no prototype of p can intercept the store of a new property 'atom' */
static bool jsVmAddClean(JSObject *p, JSAtom atom)
{
    JSProperty *propertySlot;
    if (p->isExotic || !p->extensible || __JS_AtomIsTaggedInt(atom))
        return false;
    for (JSObject *h = p->shape->prototype; h; h = h->shape->prototype) {
        if (h->isExotic || findOwnProperty(&propertySlot, h, atom))
            return false;
    }
    return true;
}

static noInline int jsVmSetfSlow(JSContext *context, RegIC *inlineCache, RegIC *ic2, JSValueConst object, JSAtom atom, JSValueConst value)
{
    if (object.tag() == JS_TAG_OBJECT) {
        JSProperty *propertySlot;
        JSObject *po = JS_VALUE_GET_OBJ(object);
        if (po->shape == ic2->shape) {
            if (ic2->kind == JS_VM_IC_OWN) {
                set_value(context, &po->property[ic2->index].u.value, context->DupValue(value));
                return 0;
            }
            if (ic2->kind == JS_VM_IC_ADD && jsVmAddClean(po, atom)) {
                /* same transition add_property() makes */
                JSShape *shape = po->shape, *nsh = ic2->hsh;
                bool ok = true;
                if (nsh->propertySize != shape->propertySize) {
                    JSProperty *np = (JSProperty *)context->Realloc(po->property, jsArraySize(nsh->propertySize, sizeof(po->property[0])));
                    if (np)
                        po->property = np;
                    else
                        ok = false;
                }
                if (ok) {
                    po->shape = jsDuplicateShape(nsh);
                    context->runtime->FreeShape(shape);
                    po->property[nsh->prop_count - 1].u.value = context->DupValue(value);
                    return 0;
                }
            }
        }
        JSShapeProperty *shapeProperty = findOwnProperty(&propertySlot, po, atom);
        if (shapeProperty && (shapeProperty->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH)) == JS_PROP_WRITABLE) {
            set_value(context, &propertySlot->u.value, context->DupValue(value));
            if (inlineCache->kind != JS_VM_IC_OFF)
                jsVmInlineCacheFillSet(context->runtime, inlineCache, ic2, po, atom);
            return 0;
        }
        if (!shapeProperty && inlineCache->kind != JS_VM_IC_OFF && po->shape->isHashed && jsVmAddClean(po, atom)) {
            /* adding a property: remember the shape transition */
            JSShape *old = jsDuplicateShape(po->shape);
            int r = context->SetPropertyInternal(object, atom, context->DupValue(value), object, JS_PROP_THROW_STRICT);
            JSShape *nsh = po->shape;
            if (r >= 0 && nsh != old && nsh->isHashed && nsh->prop_count == old->prop_count + 1 &&
                nsh->prototype == old->prototype && nsh->prop_count > 0 &&
                getShapeProperty(nsh)[nsh->prop_count - 1].atom == atom &&
                (getShapeProperty(nsh)[nsh->prop_count - 1].flags & (JS_PROP_TMASK | JS_PROP_C_W_E)) == JS_PROP_C_W_E &&
                jsVmAddClean(po, atom)) {
                if (ic2->kind != JS_VM_IC_EMPTY) {
                    jsVmInlineCacheReset(context->runtime, ic2);
                    if (++inlineCache->misses >= 16)
                        jsVmInlineCacheOff(context->runtime, inlineCache, ic2);
                }
                if (inlineCache->kind != JS_VM_IC_OFF) {
                    ic2->shape = old;
                    ic2->hsh = jsDuplicateShape(nsh);
                    ic2->kind = JS_VM_IC_ADD;
                    return 0;
                }
            }
            context->runtime->FreeShape(old);
            return r < 0 ? -1 : 0;
        }
    }
    return context->SetPropertyInternal(object, atom, context->DupValue(value), object, JS_PROP_THROW_STRICT) < 0 ? -1 : 0;
}

/* rare operations stay out of the interpreter loop */
static noInline int jsVmUnboxI32Slow(JSContext *context, JSValue v, JSValue *out)
{
    double d;
    if (JS_TAG_IS_FLOAT64(v.tag()) && (d = v.asFloat64()) >= -2147483648.0 &&
        d <= 2147483647.0 && d == (double)(int32_t)d) {
        *out = context->NewInt32((int32_t)d);
        return 0;
    }
    context->ThrowTypeError("i32 expected");
    return -1;
}

static noInline int jsVmUnboxF64Slow(JSContext *context)
{
    context->ThrowTypeError("f64 expected");
    return -1;
}

static noInline JSValue jsVmTokey(JSContext *context, JSValue key, JSValue object)
{
    switch (key.tag()) {
    case JS_TAG_INT:
    case JS_TAG_STRING:
    case JS_TAG_SYMBOL:
        return context->DupValue(key);
    default:
        if (JS_IsUndefined(object) || JS_IsNull(object))
            return context->ThrowTypeError("value has no property");
        return context->ToPropertyKey(key);
    }
}

static noInline JSValue jsVmTypeofIs(JSContext *context, JSValue v, JSAtom atom)
{
    return context->NewBool(jsOperatorTypeof(context, v) == atom);
}

static noInline JSValue jsVmArrayFrom(JSContext *context, JSValue *registers, const uint16_t *ap,
                                           int n, JSValue *argbuf)
{
    for (int j = 0; j < n; j++)
        argbuf[j] = context->DupValue(registers[ap[j]]);
    return jsCreateArrayFree(context, n, argbuf); /* takes the values */
}

static noInline JSValue jsVmSpecial(JSContext *context, int kind, int argumentCount, JSValue *argumentValues,
                                        JSStackFrame *frame, JSFunctionBytecode *b, JSObject *p,
                                        JSValueConst new_target)
{
    switch ((OPSpecialObjectEnum)kind) {
    case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_ARGUMENTS:
        return jsBuildArguments(context, argumentCount, (JSValueConst *)argumentValues);
    case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS:
        return jsBuildMappedArguments(context, argumentCount, (JSValueConst *)argumentValues, frame,
                                         minimumInt(argumentCount, b->arg_count));
    case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_THIS_FUNC:
        return context->DupValue(frame->currentFunction);
    case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_NEW_TARGET:
        return context->DupValue(new_target);
    case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_HOME_OBJECT:
        return p->u.func.home_object
            ? context->DupValue(JS_MKPTR(JS_TAG_OBJECT, p->u.func.home_object))
            : JS_UNDEFINED;
    case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_VAR_OBJECT:
        return context->NewObjectProto(JS_NULL);
    case OPSpecialObjectEnum::OP_SPECIAL_OBJECT_IMPORT_META:
        return jsImportMeta(context);
    default:
        return context->ThrowFatalError(JS_FATAL_ERROR_INTERNAL, "special object");
    }
}

/* typeof on a name that may not exist: no ReferenceError */
static noInline JSValue jsVmLdglobalUndef(JSContext *context, JSFunctionBytecode *b,
                                               JSVarRef *variableReference, int index)
{
    JSValue v = *variableReference->pvalue;
    if (unlikely(JS_IsUninitialized(v))) {
        JSClosureVar *closureVariableEntry = &b->closureVariable[index];
        if (closureVariableEntry->isLexical)
            return context->ThrowReferenceErrorUninitialized(closureVariableEntry->var_name);
        return context->GetPropertyInternal(context->globalObject, closureVariableEntry->var_name, context->globalObject, 0);
    }
    return context->DupValue(v);
}

static JSValue jsVmResume(JSContext *context, JSAsyncFunctionState *s)
{
    JSStackFrame *frame = &s->frame;
    JSObject *p = JS_VALUE_GET_OBJ(frame->currentFunction);
    JSFunctionBytecode *b = p->u.func.functionBytecode;
    return jsVmCall(context, frame->currentFunction, p, b, s->thisValue, JS_UNDEFINED, s->argumentCount,
                       frame->argumentBuffer + b->vmCode->registerCount, 0, s);
}

static JSValue jsVmCall(JSContext *callerContext, JSValueConst functionObject,
                           JSObject *p, JSFunctionBytecode *b,
                           JSValueConst this_obj, JSValueConst new_target,
                           int argumentCount, JSValue *argumentValues, int steal,
                           JSAsyncFunctionState *as,
                           const uint16_t *aidx, const JSValue *aregs)
{
    JSRuntime *runtime = callerContext->runtime;
    JSContext *context = b->realm;
    JSVMCode *registerCode = b->vmCode;
    PROF_SET(1000);
    const RXInst *instructions = registerCode->instructions;
    const RXInst *ip = instructions;
    const RXInst *in;
    JSStackFrame frameS, *frame = &frameS;
    JSVarRef **variableReferences = p->u.func.variableReferences;
    JSValue *registers, *argbuf, ret_val;
    size_t frameSize;
    uint32_t registerCount = registerCode->registerCount;
    uint32_t parameterCount = b->arg_count;
    uint32_t i;
    const RXInst *handlers[JS_VM_MAX_HANDLERS]; /* active exception handlers (settry), innermost last */
    uint32_t nhandlers = 0;

    if (as) {
        /* generator or async function: the registers live in the heap frame */
        frameSize = sizeof(JSValue) * ((size_t)registerCode->maximumArgumentCount + 1);
        if (runtime->CheckStackOverflow(JS_CALL_STACK_OVERHEAD))
            return callerContext->ThrowStackOverflow();
        argbuf = (JSValue *)runtime->CallStackAlloc(frameSize);
        if (!argbuf)
            return callerContext->ThrowStackOverflow();
        frame = &as->frame;
        registers = frame->argumentBuffer;
        frame->currentStackPointer = NULL; /* running */
        frame->previousFrame = runtime->currentStackFrame;
        runtime->currentStackFrame = frame;
        ip = instructions + as->registerIp;
        for (nhandlers = 0; nhandlers < as->registerHandlerCount; nhandlers++)
            handlers[nhandlers] = instructions + as->registerHandlers[nhandlers];
        if (as->throwFlag)
            goto exception;
        goto haveFrame;
    }
    frameSize = sizeof(JSValue) * ((size_t)registerCount + registerCode->maximumArgumentCount) +
        sizeof(JSVarRef *) * b->variableReferenceCount;
    frameSize = (frameSize + 15) & ~(size_t)15; /* keep every frame 16-byte aligned */
    if (runtime->CheckStackOverflow(JS_CALL_STACK_OVERHEAD))
        return callerContext->ThrowStackOverflow();
    registers = (JSValue *)runtime->CallStackAlloc(frameSize);
    if (!registers)
        return callerContext->ThrowStackOverflow();
    argbuf = registers + registerCount;
    PROF_SET(1006);

    if (aidx) {
        /* the caller names its argument registers: duplicate them straight into the frame */
        for (i = 0; i < parameterCount; i++)
            registers[i] = (int)i < argumentCount ? callerContext->DupValue(aregs[aidx[i]]) : JS_UNDEFINED;
    } else if (steal && !registerCode->keepArgumentValues) {
        /* the caller passed owned values and frees what is left in argv */
        for (i = 0; i < parameterCount; i++) {
            if ((int)i < argumentCount) {
                registers[i] = argumentValues[i];
                argumentValues[i] = JS_UNDEFINED;
            } else {
                registers[i] = JS_UNDEFINED;
            }
        }
    } else {
        for (i = 0; i < parameterCount; i++)
            registers[i] = (int)i < argumentCount ? callerContext->DupValue(argumentValues[i]) : JS_UNDEFINED;
    }
    for (; i < registerCount; i++)
        registers[i] = JS_UNDEFINED;

    PROF_SET(1008);
    frame->jsMode = b->jsMode;
    frame->currentFunction = (JSValue)functionObject;
    frame->arg_count = (int)parameterCount;
    frame->argumentBuffer = registers;
    frame->variableBuffer = registers + parameterCount;
    frame->variableReferences = (JSVarRef **)(argbuf + registerCode->maximumArgumentCount);
    for (i = 0; i < b->variableReferenceCount; i++)
        frame->variableReferences[i] = NULL;
    frame->currentProgramCounter = b->byteCodeBuffer;
    frame->currentStackPointer = NULL;
    frame->previousFrame = runtime->currentStackFrame;
    runtime->currentStackFrame = frame;

  haveFrame:
#define RA registers[in->a]
#define RB registers[in->b]
#define RC registers[in->c]
#define SETPC() (frame->currentProgramCounter = b->byteCodeBuffer + registerCode->sourceProgramCounter[in - instructions] + 1)
#define NUM_OPERAND(v, d, slow)                                         \
    do {                                                                \
        if (JS_TAG_IS_FLOAT64((v).tag())) d = (v).asFloat64();         \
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
                context->ThrowInternalError("too many nested try blocks");
                goto exception;
            }
            handlers[nhandlers++] = in;
            break;
        case RO(closeloc):
            closeLexicalVariable(context, b, frame, in->x);
            break;
        case RO(withhas_any): {
            int returnValue;
            SETPC();
            returnValue = context->HasProperty(RB, (JSAtom)in->x);
            if (unlikely(returnValue < 0))
                goto exception;
            if (returnValue && in->y) {
                returnValue = jsHasUnscopable(context, RB, (JSAtom)in->x);
                if (unlikely(returnValue < 0))
                    goto exception;
                returnValue = !returnValue;
            }
            set_value(context, &RA, context->NewBool(returnValue));
            break;
        }
        case RO(withget_any):
        case RO(withref_any): {
            JSValue value = JS_UNDEFINED;
            int returnValue;
            SETPC();
            /* in Object Environment Records, GetBindingValue() calls HasProperty() */
            returnValue = context->HasProperty(RB, (JSAtom)in->x);
            if (unlikely(returnValue < 0))
                goto exception;
            if (!returnValue && in->op == RO(withget_any) && isStrictMode(context)) {
                context->ThrowReferenceErrorNotDefined((JSAtom)in->x);
                goto exception;
            }
            if (returnValue) {
                value = context->GetProperty(RB, (JSAtom)in->x);
                if (unlikely(JS_IsException(value)))
                    goto exception;
            }
            set_value(context, &RA, value);
            break;
        }
        case RO(withput_any): {
            int returnValue;
            SETPC();
            returnValue = context->HasProperty(RA, (JSAtom)in->x);
            if (unlikely(returnValue < 0))
                goto exception;
            if (!returnValue && isStrictMode(context)) {
                context->ThrowReferenceErrorNotDefined((JSAtom)in->x);
                goto exception;
            }
            returnValue = context->SetPropertyInternal(RA, (JSAtom)in->x, context->DupValue(RB), RA, JS_PROP_THROW_STRICT);
            if (unlikely(returnValue < 0))
                goto exception;
            break;
        }
        case RO(withdel_any): {
            int returnValue;
            SETPC();
            returnValue = context->DeleteProperty(RB, (JSAtom)in->x, 0);
            if (unlikely(returnValue < 0))
                goto exception;
            set_value(context, &RA, context->NewBool(returnValue));
            break;
        }
        case RO(evalcall_any): {
            int eargc = in->x & 0xffff;
            JSValue r;
            SETPC();
            if (jsSameValue(context, RA, context->evalObject)) {
                r = JS_EvalObject(context, JS_UNDEFINED, eargc >= 1 ? registers[in->a + 1] : JS_UNDEFINED,
                                  JS_EVAL_TYPE_DIRECT, ((uint32_t)in->x >> 16) + ARG_SCOPE_END);
            } else {
                r = context->Call(RA, JS_UNDEFINED, eargc, (JSValueConst *)&registers[in->a + 1]);
            }
            if (unlikely(JS_IsException(r)))
                goto exception;
            for (int j = 1; j <= eargc; j++)
                set_value(context, &registers[in->a + j], JS_UNDEFINED);
            set_value(context, &RA, r);
            break;
        }
        case RO(evalapply_any): {
            uint32_t length;
            JSValue *tab, r;
            SETPC();
            tab = buildArgumentList(context, &length, registers[in->a + 1]);
            if (!tab)
                goto exception;
            if (jsSameValue(context, RA, context->evalObject)) {
                r = JS_EvalObject(context, JS_UNDEFINED, length >= 1 ? tab[0] : JS_UNDEFINED,
                                  JS_EVAL_TYPE_DIRECT, in->x + ARG_SCOPE_END);
            } else {
                r = context->Call(RA, JS_UNDEFINED, length, (JSValueConst *)tab);
            }
            freeArgumentList(context, tab, length);
            if (unlikely(JS_IsException(r)))
                goto exception;
            set_value(context, &registers[in->a + 1], JS_UNDEFINED);
            set_value(context, &RA, r);
            break;
        }
        case RO(makeref_any): {
            JSVarRef *variableReference;
            JSProperty *propertySlot;
            JSAtom atom = (JSAtom)in->x;
            uint32_t mode = (uint32_t)in->y >> 16, index = (uint32_t)in->y & 0xffff;
            JSValue o;
            SETPC();
            o = context->NewObjectProto(JS_NULL);
            if (unlikely(JS_IsException(o)))
                goto exception;
            set_value(context, &RA, o);
            if (mode == 2) {
                variableReference = variableReferences[index];
                jsRegisterCode(variableReference)->ref_count++;
            } else {
                variableReference = getVariableReference(context, frame, index, mode == 1);
                if (!variableReference)
                    goto exception;
            }
            propertySlot = addProperty(context, JS_VALUE_GET_OBJ(o), atom, JS_PROP_WRITABLE | JS_PROP_VARREF);
            if (!propertySlot) {
                freeVariableReference(runtime, variableReference);
                goto exception;
            }
            propertySlot->u.variableReference = variableReference;
            set_value(context, &registers[in->a + 1], context->AtomToValue(atom));
            break;
        }
        case RO(makegref_any): {
            JSValue pair[2];
            SETPC();
            if (JS_GetGlobalVarRef(context, (JSAtom)in->x, pair))
                goto exception;
            set_value(context, &RA, pair[0]);
            set_value(context, &registers[in->a + 1], pair[1]);
            break;
        }
        case RO(getrefv_any): {
            JSValue value;
            JSAtom atom;
            int returnValue;
            SETPC();
            atom = context->ValueToAtom(RC);
            if (atom == JS_ATOM_NULL)
                goto exception;
            if (unlikely(JS_IsUndefined(RB))) {
                context->ThrowReferenceErrorNotDefined(atom);
                context->FreeAtom(atom);
                goto exception;
            }
            returnValue = context->HasProperty(RB, atom);
            if (unlikely(returnValue <= 0)) {
                if (returnValue < 0) {
                    context->FreeAtom(atom);
                    goto exception;
                }
                if (isStrictMode(context)) {
                    context->ThrowReferenceErrorNotDefined(atom);
                    context->FreeAtom(atom);
                    goto exception;
                }
                value = JS_UNDEFINED;
            } else {
                value = context->GetProperty(RB, atom);
            }
            context->FreeAtom(atom);
            if (unlikely(JS_IsException(value)))
                goto exception;
            set_value(context, &RA, value);
            break;
        }
        case RO(putrefv_any): {
            int returnValue;
            JSAtom atom;
            SETPC();
            atom = context->ValueToAtom(RB);
            if (unlikely(atom == JS_ATOM_NULL))
                goto exception;
            if (unlikely(JS_IsUndefined(RA))) {
                if (isStrictMode(context)) {
                    context->ThrowReferenceErrorNotDefined(atom);
                    context->FreeAtom(atom);
                    goto exception;
                }
                set_value(context, &RA, context->DupValue(context->globalObject));
            }
            returnValue = context->HasProperty(RA, atom);
            if (unlikely(returnValue <= 0)) {
                if (unlikely(returnValue < 0)) {
                    context->FreeAtom(atom);
                    goto exception;
                }
                if (isStrictMode(context)) {
                    context->ThrowReferenceErrorNotDefined(atom);
                    context->FreeAtom(atom);
                    goto exception;
                }
            }
            returnValue = context->SetPropertyInternal(RA, atom, context->DupValue(RC), RA, JS_PROP_THROW_STRICT);
            context->FreeAtom(atom);
            if (unlikely(returnValue < 0))
                goto exception;
            break;
        }
        case RO(ldbig_any):
            set_value(context, &RA, __JS_NewShortBigInt(context, in->x));
            break;
        case RO(usingdisp_any): {
            JSValue value = RB;
            if (!(JS_IsNull(value) || JS_IsUndefined(value) || JS_IsUninitialized(value))) {
                JSValue returnValue;
                SETPC();
                returnValue = context->Call(registers[in->b + 1], value, 0, NULL);
                if (JS_IsException(returnValue)) {
                    JSValue newError = context->GetException();
                    if (!JS_IsUninitialized(RA)) {
                        JSValue se = jsNewSuppressedError(context, newError, RA);
                        context->FreeValue(newError);
                        context->FreeValue(RA);
                        RA = JS_IsException(se) ? context->GetException() : se;
                    } else {
                        RA = newError;
                    }
                } else {
                    context->FreeValue(returnValue);
                }
            }
            break;
        }
        case RO(usingdispa_any): {
            JSValue value = RB;
            if (JS_IsNull(value) || JS_IsUndefined(value) || JS_IsUninitialized(value)) {
                set_value(context, &RA, JS_UNDEFINED);
            } else {
                JSValue returnValue;
                SETPC();
                returnValue = context->Call(registers[in->b + 1], value, 0, NULL);
                if (JS_IsException(returnValue))
                    goto exception;
                set_value(context, &RA, returnValue);
            }
            break;
        }
        case RO(usingmerge_any): {
            JSValue newError = RB;
            RB = JS_UNDEFINED;
            if (!JS_IsUninitialized(RA)) {
                JSValue se = jsNewSuppressedError(context, newError, RA);
                context->FreeValue(newError);
                context->FreeValue(RA);
                RA = JS_IsException(se) ? context->GetException() : se;
            } else {
                RA = newError;
            }
            break;
        }
        case RO(usingend_any):
            if (!JS_IsUninitialized(RA)) {
                JSValue e = RA;
                RA = JS_UNDEFINED;
                SETPC();
                context->Throw(e);
                goto exception;
            }
            break;
        case RO(forawait_next): {
            JSValue r;
            SETPC();
            r = context->Call(registers[in->b + 1], registers[in->b], 0, NULL);
            if (JS_IsException(r))
                goto exception;
            set_value(context, &RA, r);
            break;
        }
        case RO(iternext_any): {
            JSValue r;
            SETPC();
            r = context->Call(registers[in->b + 1], RB, 1, (JSValueConst *)&RA);
            if (JS_IsException(r))
                goto exception;
            set_value(context, &RA, r);
            break;
        }
        case RO(chkiterobj):
            if (unlikely(!JS_IsObject(RA))) {
                SETPC();
                context->ThrowTypeError("iterator must return an object");
                goto exception;
            }
            break;
        case RO(itercall_any): {
            JSValue method, r;
            int missing;
            SETPC();
            method = context->GetProperty(RB, (in->x & 1) ? JS_ATOM_throw : JS_ATOM_return);
            if (JS_IsException(method))
                goto exception;
            if (JS_IsUndefined(method) || JS_IsNull(method)) {
                context->FreeValue(method);
                missing = 1;
            } else {
                if (in->x & 2)
                    r = JS_CallFree(context, method, RB, 0, NULL);
                else
                    r = JS_CallFree(context, method, RB, 1, (JSValueConst *)&RA);
                if (JS_IsException(r))
                    goto exception;
                set_value(context, &RA, r);
                missing = 0;
            }
            set_value(context, &registers[in->a + 1], context->NewBool(missing));
            break;
        }
        case RO(getvaldone_any): {
            JSValue value;
            BOOL done;
            if (unlikely(!JS_IsObject(RA))) {
                SETPC();
                context->ThrowTypeError("iterator must return an object");
                goto exception;
            }
            SETPC();
            value = JS_IteratorGetCompleteValue(context, RA, &done);
            if (JS_IsException(value))
                goto exception;
            set_value(context, &RA, value);
            set_value(context, &registers[in->a + 1], context->NewBool(done));
            if (done)
                set_value(context, &RB, JS_UNDEFINED);
            break;
        }
        case RO(forof_start):
        case RO(forawait_start): {
            JSValue it, method;
            SETPC();
            it = context->GetIterator(RB, in->op == RO(forawait_start));
            if (JS_IsException(it))
                goto exception;
            set_value(context, &RA, it);
            method = context->GetProperty(registers[in->a], JS_ATOM_next);
            if (JS_IsException(method))
                goto exception;
            set_value(context, &registers[in->a + 1], method);
            break;
        }
        case RO(forof_next): {
            JSValue value = JS_UNDEFINED;
            int done = 1;
            if (likely(!JS_IsUndefined(registers[in->b]))) {
                SETPC();
                value = context->IteratorNext(registers[in->b], registers[in->b + 1], &done);
                if (JS_IsException(value))
                    done = -1;
                if (done) {
                    /* finished or failed: the iterator is not closed any more */
                    set_value(context, &registers[in->b], JS_UNDEFINED);
                    if (done < 0)
                        goto exception;
                    context->FreeValue(value);
                    value = JS_UNDEFINED;
                }
            }
            set_value(context, &RA, value);
            if (done)
                ip = instructions + in->x;
            break;
        }
        case RO(iterclose):
            if (!JS_IsUndefined(RA)) {
                JSValue it = RA;
                int r;
                RA = JS_UNDEFINED;
                SETPC();
                r = context->IteratorClose(it, FALSE);
                context->FreeValue(it);
                if (r)
                    goto exception;
            }
            break;
        case RO(iterclose_throw):
            SETPC();
            context->Throw(context->DupValue(RB));
            if (!JS_IsUndefined(RA)) {
                JSValue it = RA;
                RA = JS_UNDEFINED;
                context->IteratorClose(it, TRUE);
                context->FreeValue(it);
            }
            goto exception;
        case RO(forin_start): {
            JSValue it;
            SETPC();
            it = buildForInIterator(context, context->DupValue(RB));
            if (JS_IsException(it))
                goto exception;
            set_value(context, &RA, it);
            break;
        }
        case RO(forin_next): {
            JSValue temporary[3];
            temporary[0] = RB;
            SETPC();
            if (jsForInNext(context, temporary + 1))
                goto exception;
            if (temporary[2].as_int()) {
                context->FreeValue(temporary[1]);
                set_value(context, &RA, JS_UNDEFINED);
                ip = instructions + in->x;
            } else {
                set_value(context, &RA, temporary[1]);
            }
            break;
        }
        case RO(endtry):
            if (nhandlers > 0)
                nhandlers--;
            break;
        case RO(mov_any): {
            JSValue v = context->DupValue(RB);
            set_value(context, &RA, v);
            break;
        }
        case RO(take_any):
            if (in->a != in->b) {
                JSValue v = RB;
                RB = JS_UNDEFINED;
                set_value(context, &RA, v);
            }
            break;
        case RX_LDK_INT:
            set_value(context, &RA, context->NewInt32(in->x));
            break;
        case RX_LDK_CPOOL:
            set_value(context, &RA, context->DupValue(b->constantPool[in->x]));
            break;
        case RX_LDK_BOOL:
            set_value(context, &RA, context->NewBool(in->x));
            break;
        case RX_LDK_ATOM:
            set_value(context, &RA, context->AtomToValue((JSAtom)in->x));
            break;
        case RX_LDK_EMPTY:
            set_value(context, &RA, context->AtomToString(JS_ATOM_empty_string));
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
                context->ThrowReferenceErrorUninitialized2(b, in->x, FALSE);
                goto exception;
            }
            break;
        case RO(ld_uninit):
            set_value(context, &RA, JS_UNINITIALIZED);
            break;
        case RO(susp):
        case RO(ginit): {
            JSValue *mb;
            uint32_t k;
            if (unlikely(!as)) {
                SETPC();
                context->ThrowInternalError("suspension outside of a generator");
                goto exception;
            }
            mb = registers + registerCount + as->argumentCount;
            if (in->op == RO(susp)) {
                mb[0] = RA;
                RA = JS_UNDEFINED;
            }
            SETPC();
            as->registerIp = (uint32_t)(ip - instructions);
            as->registerHandlerCount = (uint8_t)nhandlers;
            for (k = 0; k < nhandlers; k++)
                as->registerHandlers[k] = (uint32_t)(handlers[k] - instructions);
            frame->currentStackPointer = mb + 1;
            runtime->callStackTop = (uint8_t *)argbuf;
            runtime->currentStackFrame = frame->previousFrame;
            return context->NewInt32(in->op == RO(ginit) ? 3 : in->x);
        }
        case RO(recv_any):
        case RO(recv2_any): {
            JSValue *mb = registers + registerCount + as->argumentCount;
            set_value(context, &RA, mb[0]);
            mb[0] = JS_UNDEFINED;
            if (in->op == RO(recv2_any)) {
                set_value(context, &RB, mb[1]);
                mb[1] = JS_UNDEFINED;
            }
            break;
        }
        case RO(retasync): {
            JSValue *mb = registers + registerCount + as->argumentCount;
            mb[0] = RA;
            RA = JS_UNDEFINED;
            ret_val = JS_UNDEFINED;
            goto done;
        }
        case RO(throwerr): {
            JSAtom atom = (JSAtom)in->x;
            SETPC();
            switch (in->y) {
            case 0: context->ThrowTypeErrorReadOnly(JS_PROP_THROW, atom); break;
            case 1: context->ThrowSyntaxErrorVarRedeclaration(atom); break;
            case 2: context->ThrowReferenceErrorUninitialized(atom); break;
            case 3: context->ThrowReferenceError("unsupported reference to 'super'"); break;
            case 4: context->ThrowTypeError("iterator does not have a throw method"); break;
            case 5: context->ThrowReferenceError("invalid assignment left-hand side"); break;
            default: context->ThrowInternalError("invalid throw var type %d", (int)in->y); break;
            }
            goto exception;
        }
        case RO(usingchk_any): {
            JSValue method;
            SETPC();
            if (jsOperationUsingCheck(context, RB, in->x, &method))
                goto exception;
            set_value(context, &RA, method);
            break;
        }
        case RO(delglobal): {
            int returnValue;
            SETPC();
            returnValue = JS_DeleteGlobalVar(context, (JSAtom)in->x);
            if (unlikely(returnValue < 0))
                goto exception;
            set_value(context, &RA, context->NewBool(returnValue));
            break;
        }
        case RO(chkuninit_any):
            if (unlikely(!JS_IsUninitialized(RA))) {
                SETPC();
                context->ThrowReferenceError("'this' can be initialized only once");
                goto exception;
            }
            break;
        case RO(privin_any): {
            JSValue ops[2] = { context->DupValue(RB), context->DupValue(RC) };
            SETPC();
            if (jsOperatorPrivateIn(context, ops + 2)) {
                context->FreeValue(ops[0]);
                context->FreeValue(ops[1]);
                goto exception;
            }
            set_value(context, &RA, ops[0]);
            break;
        }
        case RO(chkinit_any):
            if (unlikely(JS_IsUninitialized(RA))) {
                SETPC();
                ((b->vardefs && b->vardefs[b->arg_count + in->x].var_name == JS_ATOM_this) ? callerContext : context)->ThrowReferenceErrorUninitialized2(b, in->x, FALSE);
                goto exception;
            }
            break;
        case RO(ld_undef):
            set_value(context, &RA, JS_UNDEFINED);
            break;
        case RO(ld_null_any):
            set_value(context, &RA, JS_NULL);
            break;
        case RO(box_boolean):
            set_value(context, &RA, RB); /* a boolean register holds a plain value */
            break;
        case RO(box_i32):
        case RO(box_f64):
            set_value(context, &RA, RB); /* typed registers hold plain values */
            break;
        case RO(unbox_i32): {
            JSValue v = RB;
            if (unlikely(v.tag() != JS_TAG_INT)) {
                SETPC();
                if (jsVmUnboxI32Slow(context, v, &v))
                    goto exception;
            }
            RA = v;
            break;
        }
        case RO(unbox_f64): {
            JSValue v = RB;
            if (unlikely(!JS_TAG_IS_FLOAT64(v.tag()))) {
                if (likely(v.tag() == JS_TAG_INT)) {
                    v = __JS_NewFloat64(context, (double)v.as_int());
                } else {
                    SETPC();
                    jsVmUnboxF64Slow(context);
                    goto exception;
                }
            }
            RA = v;
            break;
        }
        case RO(i32_to_f64):
            RA = __JS_NewFloat64(context, (double)RB.as_int());
            break;
        case RO(ldi_i32):
            RA = context->NewInt32(in->x);
            break;
        case RO(add_i32):
            RA = context->NewInt32((int32_t)((uint32_t)RB.as_int() + (uint32_t)RC.as_int()));
            break;
        case RO(sub_i32):
            RA = context->NewInt32((int32_t)((uint32_t)RB.as_int() - (uint32_t)RC.as_int()));
            break;
        case RO(mul_i32):
            RA = context->NewInt32((int32_t)((uint32_t)RB.as_int() * (uint32_t)RC.as_int()));
            break;
        case RO(addi_i32):
            RA = context->NewInt32((int32_t)((uint32_t)RB.as_int() + (uint32_t)in->x));
            break;
        case RO(inc_i32): {
            int32_t v = RB.as_int();
            if (unlikely(v == INT32_MAX)) {
                SETPC();
                jsVmUnboxI32Slow(context, __JS_NewFloat64(context, 2147483648.0), &RA);
                goto exception;
            }
            RA = context->NewInt32(v + 1);
            break;
        }
        case RO(dec_i32): {
            int32_t v = RB.as_int();
            if (unlikely(v == INT32_MIN)) {
                SETPC();
                jsVmUnboxI32Slow(context, __JS_NewFloat64(context, -2147483649.0), &RA);
                goto exception;
            }
            RA = context->NewInt32(v - 1);
            break;
        }
#define REG_F64_BIN(name, expression) \
        case RO(name): { double fb = RB.asFloat64(), fc = RC.asFloat64(); \
            RA = __JS_NewFloat64(context, expression); break; }
        REG_F64_BIN(add_f64, fb + fc)
        REG_F64_BIN(sub_f64, fb - fc)
        REG_F64_BIN(mul_f64, fb * fc)
        REG_F64_BIN(div_f64, fb / fc)
#undef REG_F64_BIN
#define REG_CMP(name, ty, op) \
        case RO(name): RA = context->NewBool(RB.ty() op RC.ty()); break;
        REG_CMP(lt_i32, as_int, <) REG_CMP(le_i32, as_int, <=) REG_CMP(gt_i32, as_int, >)
        REG_CMP(ge_i32, as_int, >=) REG_CMP(eq_i32, as_int, ==) REG_CMP(ne_i32, as_int, !=)
        REG_CMP(lt_f64, asFloat64, <) REG_CMP(le_f64, asFloat64, <=)
        REG_CMP(gt_f64, asFloat64, >) REG_CMP(ge_f64, asFloat64, >=)
        REG_CMP(eq_f64, asFloat64, ==) REG_CMP(ne_f64, asFloat64, !=)
#undef REG_CMP
#define REG_JCMP(name, condition) \
        case RO(name): \
            if (condition) { \
                ip = instructions + in->x; \
                if (unlikely(ip <= in && jsPollInterrupts(context))) { SETPC(); goto exception; } \
            } \
            break;
        REG_JCMP(jlt_i32, RA.as_int() < RB.as_int()) REG_JCMP(jle_i32, RA.as_int() <= RB.as_int())
        REG_JCMP(jgt_i32, RA.as_int() > RB.as_int()) REG_JCMP(jge_i32, RA.as_int() >= RB.as_int())
        REG_JCMP(jeq_i32, RA.as_int() == RB.as_int()) REG_JCMP(jne_i32, RA.as_int() != RB.as_int())
        REG_JCMP(jlt_f64, RA.asFloat64() < RB.asFloat64())
        REG_JCMP(jle_f64, RA.asFloat64() <= RB.asFloat64())
        REG_JCMP(jgt_f64, RA.asFloat64() > RB.asFloat64())
        REG_JCMP(jge_f64, RA.asFloat64() >= RB.asFloat64())
        REG_JCMP(jeq_f64, RA.asFloat64() == RB.asFloat64())
        REG_JCMP(jne_f64, RA.asFloat64() != RB.asFloat64())
        REG_JCMP(jnlt_f64, !(RA.asFloat64() < RB.asFloat64()))
        REG_JCMP(jnle_f64, !(RA.asFloat64() <= RB.asFloat64()))
        REG_JCMP(jngt_f64, !(RA.asFloat64() > RB.asFloat64()))
        REG_JCMP(jnge_f64, !(RA.asFloat64() >= RB.asFloat64()))
#undef REG_JCMP
        case RO(new_object): {
            JSValue v = context->NewObject();
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(context, &RA, v);
            break;
        }
        case RO(closure): {
            JSValue v;
            SETPC();
            v = jsClosure(context, context->DupValue(b->constantPool[in->x]), variableReferences, frame, FALSE);
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(context, &RA, v);
            break;
        }
        case RO(typeofundef_any):
            RA = jsVmTypeofIs(context, RB, JS_ATOM_undefined);
            break;
        case RO(typeoffunc_any):
            RA = jsVmTypeofIs(context, RB, JS_ATOM_function);
            break;
        case RO(arrayfrom): {
            SETPC();
            JSValue v = jsVmArrayFrom(context, registers, registerCode->arguments + in->x, in->y, argbuf);
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(context, &RA, v);
            break;
        }
        case RO(rest_any): {
            int first = minimumInt(in->x, argumentCount);
            SETPC();
            JSValue v = jsCreateArray(context, argumentCount - first, (JSValueConst *)(argumentValues + first));
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(context, &RA, v);
            break;
        }
        case RO(special_any): {
            SETPC();
            JSValue v = jsVmSpecial(context, in->x, argumentCount, argumentValues, frame, b, p, new_target);
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(context, &RA, v);
            break;
        }
        case RO(ldthis): {
            JSValue v;
            uint32_t tag = this_obj.tag();
            if (!(b->jsMode & JS_MODE_STRICT) && tag != JS_TAG_OBJECT) {
                if (tag == JS_TAG_NULL || tag == JS_TAG_UNDEFINED) {
                    v = context->DupValue(context->globalObject);
                } else {
                    SETPC();
                    v = context->ToObject(this_obj);
                    if (JS_IsException(v))
                        goto exception;
                }
            } else {
                v = context->DupValue(this_obj);
            }
            set_value(context, &RA, v);
            break;
        }

        /* ---- control flow ---- */
        case RO(jmp):
            ip = instructions + in->x;
            if (unlikely(ip <= in && jsPollInterrupts(context))) {
                SETPC();
                goto exception;
            }
            break;
        case RO(jtrue_boolean):
        case RO(jfalse_boolean): {
            int result = RA.as_int();
            if (in->op == RO(jfalse_boolean))
                result = !result;
            if (result) {
                ip = instructions + in->x;
                if (unlikely(ip <= in && jsPollInterrupts(context))) {
                    SETPC();
                    goto exception;
                }
            }
            break;
        }
        case RO(jtrue_any):
        case RO(jfalse_any): {
            JSValue v = RA;
            int result;
            if ((uint32_t)v.tag() <= JS_TAG_UNDEFINED)
                result = v.as_int();
            else
                result = context->ToBool(v);
            if (in->op == RO(jfalse_any))
                result = !result;
            if (result) {
                ip = instructions + in->x;
                if (unlikely(ip <= in && jsPollInterrupts(context))) {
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
            context->Throw(context->DupValue(RA));
            goto exception;

        /* ---- closure variables and globals ---- */
        case RO(getcv_any): {
            JSValue v = context->DupValue(*variableReferences[in->x]->pvalue);
            set_value(context, &RA, v);
            break;
        }
        case RO(setcv_any):
            set_value(context, variableReferences[in->x]->pvalue, context->DupValue(RA));
            break;
        case RO(getcvchk_any): {
            JSValue v = *variableReferences[in->x]->pvalue;
            if (unlikely(JS_IsUninitialized(v))) {
                SETPC();
                context->ThrowReferenceErrorUninitialized2(b, in->x, TRUE);
                goto exception;
            }
            set_value(context, &RA, context->DupValue(v));
            break;
        }
        case RO(setcvchk_any):
        case RO(setcvinit_any):
            if (unlikely(JS_IsUninitialized(*variableReferences[in->x]->pvalue) != (in->op == RO(setcvinit_any)))) {
                SETPC();
                context->ThrowReferenceErrorUninitialized2(b, in->x, TRUE);
                goto exception;
            }
            set_value(context, variableReferences[in->x]->pvalue, context->DupValue(RA));
            break;
        case RO(defclass_any): {
            JSValue *stackPointer = &registers[in->a];
            SETPC();
            if (jsOperationDefineClass(context, stackPointer, (JSAtom)in->x, in->y & 255, variableReferences, frame, (in->y >> 8) & 1) < 0)
                goto exception;
            break;
        }
        case RO(defmethod_any): {
            JSValue *stackPointer = &registers[in->a];
            JSValue getter = JS_UNDEFINED, setter = JS_UNDEFINED, value = JS_UNDEFINED;
            int isComputed = (in->y >> 8) & 1, operationFlags = in->y & 255, flags, returnValue;
            JSAtom atom;
            SETPC();
            if (isComputed) {
                atom = context->ValueToAtom(stackPointer[-2]);
                if (unlikely(atom == JS_ATOM_NULL))
                    goto exception;
            } else {
                atom = (JSAtom)in->x;
            }
            flags = JS_PROP_HAS_CONFIGURABLE | JS_PROP_CONFIGURABLE | JS_PROP_HAS_ENUMERABLE | JS_PROP_THROW;
            if (operationFlags & 4)
                flags |= JS_PROP_ENUMERABLE;
            operationFlags &= 3;
            if (operationFlags == 0) {
                value = stackPointer[-1];
                flags |= JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE | JS_PROP_WRITABLE;
            } else if (operationFlags == 1) {
                getter = stackPointer[-1];
                flags |= JS_PROP_HAS_GET;
            } else {
                setter = stackPointer[-1];
                flags |= JS_PROP_HAS_SET;
            }
            returnValue = jsMethodSetProperties(context, stackPointer[-1], atom, flags, stackPointer[-2 - isComputed]);
            if (returnValue >= 0)
                returnValue = context->DefineProperty(stackPointer[-2 - isComputed], atom, value, getter, setter, flags);
            set_value(context, &stackPointer[-1], JS_UNDEFINED);
            if (isComputed) {
                context->FreeAtom(atom);
                set_value(context, &stackPointer[-2], JS_UNDEFINED);
            }
            if (unlikely(returnValue < 0))
                goto exception;
            break;
        }
        case RO(chkctor):
            if (JS_IsUndefined(new_target)) {
                SETPC();
                context->ThrowTypeError("class constructors must be invoked with 'new'");
                goto exception;
            }
            break;
        case RO(initctor_any): {
            JSValue super, returnValue;
            SETPC();
            if (JS_IsUndefined(new_target)) {
                context->ThrowTypeError("class constructors must be invoked with 'new'");
                goto exception;
            }
            super = context->GetPrototype(functionObject);
            if (JS_IsException(super))
                goto exception;
            returnValue = context->CallConstructor2(super, new_target, argumentCount, (JSValueConst *)argumentValues);
            context->FreeValue(super);
            if (JS_IsException(returnValue))
                goto exception;
            set_value(context, &RA, returnValue);
            break;
        }
        case RO(getsuper_any): {
            SETPC();
            JSValue prototype = context->GetPrototype(RB);
            if (JS_IsException(prototype))
                goto exception;
            set_value(context, &RA, prototype);
            break;
        }
        case RO(sethome_any):
            jsMethodSetHomeObject(context, RA, RB);
            break;
        case RO(chkbrand_any): {
            SETPC();
            int returnValue = JS_CheckBrand(context, RA, RB);
            if (returnValue < 0)
                goto exception;
            if (!returnValue) {
                context->ThrowTypeError("invalid brand on object");
                goto exception;
            }
            break;
        }
        case RO(addbrand_any):
            SETPC();
            if (JS_AddBrand(context, RA, RB) < 0)
                goto exception;
            break;
        case RO(getpriv_any): {
            SETPC();
            JSValue v = JS_GetPrivateField(context, RB, RC);
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(context, &RA, v);
            break;
        }
        case RO(putpriv_any):
            SETPC();
            if (JS_SetPrivateField(context, RA, RC, context->DupValue(RB)) < 0)
                goto exception;
            break;
        case RO(defpriv_any):
            SETPC();
            if (JS_DefinePrivateField(context, RA, RB, context->DupValue(RC)) < 0)
                goto exception;
            break;
        case RO(getsuperval_any): {
            JSValue value;
            JSAtom atom;
            SETPC();
            atom = context->ValueToAtom(registers[in->b + 2]);
            if (unlikely(atom == JS_ATOM_NULL))
                goto exception;
            value = context->GetPropertyInternal(registers[in->b + 1], atom, registers[in->b], FALSE);
            context->FreeAtom(atom);
            if (unlikely(JS_IsException(value)))
                goto exception;
            set_value(context, &RA, value);
            break;
        }
        case RO(setnamec_any):
            SETPC();
            if (JS_DefineObjectNameComputed(context, RA, RB, JS_PROP_CONFIGURABLE) < 0)
                goto exception;
            break;
        case RO(import_any): {
            JSValue value;
            SETPC();
            value = jsDynamicImport(context, RB, RC);
            if (JS_IsException(value))
                goto exception;
            set_value(context, &RA, value);
            break;
        }
        case RO(putsuperval_any): {
            int returnValue;
            JSAtom atom;
            SETPC();
            if (registers[in->a + 1].tag() != JS_TAG_OBJECT) {
                context->ThrowTypeErrorNotAnObject();
                goto exception;
            }
            atom = context->ValueToAtom(registers[in->a + 2]);
            if (unlikely(atom == JS_ATOM_NULL))
                goto exception;
            returnValue = context->SetPropertyInternal(registers[in->a + 1], atom, context->DupValue(registers[in->a + 3]),
                                           RA, JS_PROP_THROW_STRICT);
            context->FreeAtom(atom);
            if (returnValue < 0)
                goto exception;
            break;
        }
        case RO(chkctorret_any):
            if (!JS_IsObject(RB)) {
                if (!JS_IsUndefined(RB)) {
                    SETPC();
                    callerContext->ThrowTypeError("derived class constructor must return an object or undefined");
                    goto exception;
                }
                set_value(context, &RA, JS_TRUE);
            } else {
                set_value(context, &RA, JS_FALSE);
            }
            break;
        case RO(privsym_any): {
            SETPC();
            JSValue v = JS_NewSymbolFromAtom(context, (JSAtom)in->x, JS_ATOM_TYPE_PRIVATE);
            if (JS_IsException(v))
                goto exception;
            set_value(context, &RA, v);
            break;
        }
        case RO(toobj_any): {
            JSValue v;
            if (RB.tag() == JS_TAG_OBJECT) {
                v = context->DupValue(RB);
            } else {
                SETPC();
                v = context->ToObject(RB);
                if (JS_IsException(v))
                    goto exception;
            }
            set_value(context, &RA, v);
            break;
        }
        case RO(topkey_any): {
            JSValue v;
            uint32_t tg = RB.tag();
            if (tg == JS_TAG_INT || tg == JS_TAG_STRING || tg == JS_TAG_SYMBOL) {
                v = context->DupValue(RB);
            } else {
                SETPC();
                v = context->ToPropertyKey(RB);
                if (JS_IsException(v))
                    goto exception;
            }
            set_value(context, &RA, v);
            break;
        }
        case RO(copyx_any):
            SETPC();
            if (JS_CopyDataProperties(context, RA, RB, RC, 0))
                goto exception;
            break;
        case RO(ldglobal_undef): {
            JSValue v = jsVmLdglobalUndef(context, b, variableReferences[in->y], in->y);
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(context, &RA, v);
            break;
        }
        case RO(ldglobal): {
            JSValue v = *variableReferences[in->y]->pvalue;
            if (unlikely(JS_IsUninitialized(v))) {
                JSClosureVar *closureVariableEntry = &b->closureVariable[in->y];
                if (closureVariableEntry->isLexical) {
                    context->ThrowReferenceErrorUninitialized(closureVariableEntry->var_name);
                    goto exception;
                }
                SETPC();
                v = context->GetPropertyInternal(context->globalObject, closureVariableEntry->var_name,
                                             context->globalObject, 1);
                if (JS_IsException(v))
                    goto exception;
            } else {
                v = context->DupValue(v);
            }
            set_value(context, &RA, v);
            break;
        }
        case RO(stglobinit):
        case RO(stglobal): {
            JSVarRef *variableReference = variableReferences[in->y];
            if (unlikely(JS_IsUninitialized(*variableReference->pvalue) || variableReference->is_const)) {
                JSClosureVar *closureVariableEntry = &b->closureVariable[in->y];
                int returnValue;
                if (variableReference->isLexical) {
                    if (in->op == (uint16_t)IROp::stglobinit) {
                        set_value(context, variableReference->pvalue, context->DupValue(RA));
                        break;
                    }
                    if (JS_IsUninitialized(*variableReference->pvalue))
                        context->ThrowReferenceErrorUninitialized(closureVariableEntry->var_name);
                    else
                        context->ThrowTypeErrorReadOnly(JS_PROP_THROW, closureVariableEntry->var_name);
                    goto exception;
                }
                SETPC();
                returnValue = context->HasProperty(context->globalObject, closureVariableEntry->var_name);
                if (returnValue < 0)
                    goto exception;
                if (returnValue == 0 && isStrictMode(context)) {
                    context->ThrowReferenceErrorNotDefined(closureVariableEntry->var_name);
                    goto exception;
                }
                returnValue = context->SetPropertyInternal(context->globalObject, closureVariableEntry->var_name,
                                               context->DupValue(RA), context->globalObject,
                                               JS_PROP_THROW_STRICT);
                if (returnValue < 0)
                    goto exception;
            } else {
                set_value(context, variableReference->pvalue, context->DupValue(RA));
            }
            break;
        }

        /* ---- properties ---- */
        case RO(getf_any): {
            JSValue v, o = RB;
            RegIC *inlineCache = &registerCode->ics[in->y];
            if (likely(o.tag() == JS_TAG_OBJECT)) {
                JSObject *po = JS_VALUE_GET_OBJ(o);
                if (likely(po->shape == inlineCache->shape)) {
                    if (inlineCache->kind == JS_VM_IC_OWN) {
                        set_value(context, &RA, context->DupValue(po->property[inlineCache->index].u.value));
                        break;
                    }
                    JSObject *h = po->shape->prototype;
                    if (likely(inlineCache->kind == JS_VM_IC_PROTO && h && h->shape == inlineCache->hsh &&
                               !po->isExotic)) {
                        set_value(context, &RA, context->DupValue(h->property[inlineCache->index].u.value));
                        break;
                    }
                }
            }
            SETPC();
            PROF_SET(1002);
            v = jsVmGetfSlow(context, inlineCache, inlineCache + registerCode->nics, o, (JSAtom)in->x);
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(context, &RA, v);
            break;
        }
        case RO(setf_any): {
            JSValue object = RA;
            RegIC *inlineCache = &registerCode->ics[in->y];
            if (likely(object.tag() == JS_TAG_OBJECT)) {
                JSObject *po = JS_VALUE_GET_OBJ(object);
                if (likely(po->shape == inlineCache->shape)) {
                    set_value(context, &po->property[inlineCache->index].u.value, context->DupValue(RB));
                    break;
                }
            }
            SETPC();
            PROF_SET(1003);
            if (jsVmSetfSlow(context, inlineCache, inlineCache + registerCode->nics, object, (JSAtom)in->x, RB) < 0)
                goto exception;
            break;
        }
        case RO(tokey_any): {
            SETPC();
            JSValue v = jsVmTokey(context, RB, RC);
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(context, &RA, v);
            break;
        }
        case RO(getidx_any): {
            JSValue object = RB, property = RC, v;
            if (likely(object.tag() == JS_TAG_OBJECT && property.tag() == JS_TAG_INT)) {
                JSObject *p2 = JS_VALUE_GET_OBJ(object);
                uint32_t index = property.as_int();
                if (likely(p2->class_id == JS_CLASS_ARRAY && index < p2->u.array.count)) {
                    v = context->DupValue(p2->u.array.u.values[index]);
                    set_value(context, &RA, v);
                    break;
                }
                if (p2->class_id == JS_CLASS_FLOAT64_ARRAY && index < (uint32_t)p2->u.array.count) {
                    set_value(context, &RA, __JS_NewFloat64(context, p2->u.array.u.doublePointer[index]));
                    break;
                }
                if (p2->class_id == JS_CLASS_INT32_ARRAY && index < (uint32_t)p2->u.array.count) {
                    set_value(context, &RA, context->NewInt32(p2->u.array.u.int32Pointer[index]));
                    break;
                }
            }
            SETPC();
            v = JS_GetPropertyValue(context, object, context->DupValue(property));
            if (unlikely(JS_IsException(v)))
                goto exception;
            set_value(context, &RA, v);
            break;
        }
        case RO(setidx_any): {
            JSValue object = RA, property = RB, value = RC;
            if (likely(object.tag() == JS_TAG_OBJECT && property.tag() == JS_TAG_INT)) {
                JSObject *p2 = JS_VALUE_GET_OBJ(object);
                uint32_t index = property.as_int();
                if (likely(p2->class_id == JS_CLASS_ARRAY && index < (uint32_t)p2->u.array.count)) {
                    set_value(context, &p2->u.array.u.values[index], context->DupValue(value));
                    break;
                }
                if (p2->class_id == JS_CLASS_FLOAT64_ARRAY && index < (uint32_t)p2->u.array.count &&
                    (value.tag() == JS_TAG_INT || JS_TAG_IS_FLOAT64(value.tag())) &&
                    !p2->u.typedArray->immutable) {
                    p2->u.array.u.doublePointer[index] = value.tag() == JS_TAG_INT ? (double)value.as_int()
                                                                           : value.asFloat64();
                    break;
                }
                if (p2->class_id == JS_CLASS_INT32_ARRAY && index < (uint32_t)p2->u.array.count &&
                    value.tag() == JS_TAG_INT && !p2->u.typedArray->immutable) {
                    p2->u.array.u.int32Pointer[index] = value.as_int();
                    break;
                }
            }
            SETPC();
            if (JS_SetPropertyValue(context, object, context->DupValue(property), context->DupValue(value),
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
            const char *msg = jsCheckStaticType(RA, st);
            if (unlikely(msg)) {
                SETPC();
                context->ThrowTypeError("%s", msg);
                goto exception;
            }
            break;
        }
        case RO(getel_f64):
        case RO(getel_i32): {
            JSValue object = RB;
            int cls = in->op == RO(getel_f64) ? JS_CLASS_FLOAT64_ARRAY : JS_CLASS_INT32_ARRAY;
            JSObject *p2;
            uint32_t index;
            if (unlikely(object.tag() != JS_TAG_OBJECT ||
                         JS_VALUE_GET_OBJ(object)->class_id != cls)) {
                SETPC();
                context->ThrowTypeError("typed array access on a wrong type");
                goto exception;
            }
            p2 = JS_VALUE_GET_OBJ(object);
            index = RC.as_int();
            if (unlikely(index >= (uint32_t)p2->u.array.count)) {
                SETPC();
                context->ThrowRangeError("array index out of bounds");
                goto exception;
            }
            if (cls == JS_CLASS_FLOAT64_ARRAY)
                RA = __JS_NewFloat64(context, p2->u.array.u.doublePointer[index]);
            else
                RA = context->NewInt32(p2->u.array.u.int32Pointer[index]);
            break;
        }
        case RO(setel_f64):
        case RO(setel_i32): {
            JSValue object = RA;
            int cls = in->op == RO(setel_f64) ? JS_CLASS_FLOAT64_ARRAY : JS_CLASS_INT32_ARRAY;
            JSObject *p2;
            uint32_t index;
            if (unlikely(object.tag() != JS_TAG_OBJECT ||
                         JS_VALUE_GET_OBJ(object)->class_id != cls)) {
                SETPC();
                context->ThrowTypeError("typed array store on a wrong type");
                goto exception;
            }
            p2 = JS_VALUE_GET_OBJ(object);
            index = RB.as_int();
            if (unlikely(index >= (uint32_t)p2->u.array.count)) {
                SETPC();
                context->ThrowRangeError("array index out of bounds");
                goto exception;
            }
            if (unlikely(p2->u.typedArray->immutable)) {
                SETPC();
                context->ThrowTypeError("ArrayBuffer is immutable");
                goto exception;
            }
            if (cls == JS_CLASS_FLOAT64_ARRAY)
                p2->u.array.u.doublePointer[index] = RC.asFloat64();
            else
                p2->u.array.u.int32Pointer[index] = RC.as_int();
            break;
        }
        case RO(chkcoerce_any):
            if (unlikely(RA.tag() == JS_TAG_UNDEFINED || RA.tag() == JS_TAG_NULL)) {
                SETPC();
                context->ThrowTypeError("cannot destructure '%s' as it is %s.",
                                    "value", RA.tag() == JS_TAG_NULL ? "null" : "undefined");
                goto exception;
            }
            break;
        case RO(defmeth_any):
        case RO(defget_any):
        case RO(defset_any): {
            JSValue getter = JS_UNDEFINED, setter = JS_UNDEFINED, value = JS_UNDEFINED;
            int flags = JS_PROP_HAS_CONFIGURABLE | JS_PROP_CONFIGURABLE |
                JS_PROP_HAS_ENUMERABLE | JS_PROP_ENUMERABLE | JS_PROP_THROW, returnValue;
            JSAtom atom;
            SETPC();
            atom = context->ValueToAtom(RB);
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
            returnValue = jsMethodSetProperties(context, RC, atom, flags, RA);
            if (returnValue >= 0)
                returnValue = context->DefineProperty(RA, atom, value, getter, setter, flags);
            context->FreeAtom(atom);
            if (returnValue < 0)
                goto exception;
            break;
        }
        case RO(setproto_any):
            SETPC();
            if (JS_IsObject(RB) || JS_IsNull(RB)) {
                if (JS_SetPrototypeInternal(context, RA, RB, TRUE) < 0)
                    goto exception;
            }
            break;
        case RO(copydata_any):
            SETPC();
            if (JS_CopyDataProperties(context, RA, RB, JS_UNDEFINED, 0))
                goto exception;
            break;
        case RO(defidx_any): {
            JSAtom atom;
            SETPC();
            atom = context->ValueToAtom(RB);
            if (atom == JS_ATOM_NULL)
                goto exception;
            if (context->DefinePropertyValue(RA, atom, context->DupValue(RC), JS_PROP_C_W_E | JS_PROP_THROW) < 0) {
                context->FreeAtom(atom);
                goto exception;
            }
            context->FreeAtom(atom);
            break;
        }
        case RO(copyrest_any): {
            JSValue o;
            SETPC();
            o = context->NewObject();
            if (JS_IsException(o))
                goto exception;
            if (JS_CopyDataProperties(context, o, RB, RC, 0)) {
                context->FreeValue(o);
                goto exception;
            }
            set_value(context, &RA, o);
            break;
        }
        case RO(deff_any):
            SETPC();
            if (context->DefinePropertyValue(RA, (JSAtom)in->x, context->DupValue(RB),
                                         JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                goto exception;
            break;
        case RO(setname_any):
            SETPC();
            if (JS_DefineObjectName(context, RA, (JSAtom)in->x, JS_PROP_CONFIGURABLE) < 0)
                goto exception;
            break;
        case RO(regexp_any): {
            JSValue v;
            SETPC();
            v = JS_NewRegexp(context, context->DupValue(RB), context->DupValue(RC));
            if (JS_IsException(v))
                goto exception;
            set_value(context, &RA, v);
            break;
        }

        /* ---- calls ---- */
        case RO(call):
        case RO(callm):
        case RO(callnew):
        case RO(callnewt):
        case RO(tailcall): {
            const uint16_t *ap = registerCode->arguments + in->x;
            int callArgumentCount = in->y;
            JSValue r;
            SETPC();
            if (in->op == RO(call) || in->op == RO(callm) || in->op == RO(tailcall)) {
                JSValue fv = RB;
                if (likely(fv.tag() == JS_TAG_OBJECT)) {
                    JSObject *fp = JS_VALUE_GET_OBJ(fv);
                    if (likely(fp->class_id == JS_CLASS_BYTECODE_FUNCTION)) {
                        JSFunctionBytecode *fb = fp->u.func.functionBytecode;
                        if (likely(fb->vmState == JS_VM_READY && fb->functionKind == JS_FUNC_NORMAL &&
                                   !fb->vmCode->keepArgumentValues)) {
                            if (jsPollInterrupts(context)) {
                                r = JS_EXCEPTION;
                            } else {
                                /* the callee copies its arguments from our registers */
                                r = jsVmCall(context, fv, fp, fb,
                                                in->op == RO(callm) ? RC : JS_UNDEFINED,
                                                JS_UNDEFINED, callArgumentCount, NULL, 0, NULL, ap, registers);
                            }
                            goto callReturnValue;
                        }
                    } else if (fp->class_id == JS_CLASS_C_FUNCTION) {
                        /* a native function borrows its arguments: no copy of the references */
                        for (int j = 0; j < callArgumentCount; j++)
                            argbuf[j] = registers[ap[j]];
                        PROF_SET(1004);
                        r = jsCallCFunction(context, fv, in->op == RO(callm) ? RC : JS_UNDEFINED,
                                               callArgumentCount, (JSValueConst *)argbuf, 0);
                        goto callReturnValue;
                    }
                }
            }
            for (int j = 0; j < callArgumentCount; j++)
                argbuf[j] = context->DupValue(registers[ap[j]]);
            PROF_SET(1004);
            switch ((IROp)in->op) {
            case IROp::callm:
                r = JS_CallInternal(context, RB, RC, JS_UNDEFINED, callArgumentCount, argbuf, 0);
                break;
            case IROp::callnew:
                r = JS_CallConstructorInternal(context, RB, RB, callArgumentCount, argbuf, 0);
                break;
            case IROp::callnewt:
                r = JS_CallConstructorInternal(context, RB, RC, callArgumentCount, argbuf, 0);
                break;
            default:
                r = JS_CallInternal(context, RB, JS_UNDEFINED, JS_UNDEFINED,
                                    callArgumentCount, argbuf, 0);
                break;
            }
            for (int j = 0; j < callArgumentCount; j++)
                context->FreeValue(argbuf[j]);
            callReturnValue:
            if (unlikely(JS_IsException(r)))
                goto exception;
            if (in->op == RO(tailcall)) {
                ret_val = r;
                goto done;
            }
            set_value(context, &RA, r);
            break;
        }

        /* ---- arithmetic ---- */
        case RO(add_any): {
            JSValue op1 = RB, op2 = RC, r;
            if (likely(JSValue::bothInt(op1, op2))) {
                int64_t s = (int64_t)op1.as_int() + op2.as_int();
                r = ((int)s != s) ? __JS_NewFloat64(context, (double)s) : context->NewInt32((int)s);
            } else if (JS_TAG_IS_FLOAT64(op1.tag()) || JS_TAG_IS_FLOAT64(op2.tag())) {
                double d1, d2;
                NUM_OPERAND(op1, d1, addSlow);
                NUM_OPERAND(op2, d2, addSlow);
                r = __JS_NewFloat64(context, d1 + d2);
            } else if (JS_IsString(op1) && JS_IsString(op2)) {
                SETPC();
                r = JS_ConcatString(context, context->DupValue(op1), context->DupValue(op2));
                if (JS_IsException(r))
                    goto exception;
            } else {
                goto addSlow;
            }
            set_value(context, &RA, r);
            break;
        }
        addSlow: {
            JSValue temporary[2];
            temporary[0] = context->DupValue(RB);
            temporary[1] = context->DupValue(RC);
            SETPC();
            if (jsAddSlow(context, temporary + 2))
                goto exception;
            set_value(context, &RA, temporary[0]);
            break;
        }
        case RO(sub_any): {
            JSValue op1 = RB, op2 = RC, r;
            if (likely(JSValue::bothInt(op1, op2))) {
                int64_t s = (int64_t)op1.as_int() - op2.as_int();
                r = ((int)s != s) ? __JS_NewFloat64(context, (double)s) : context->NewInt32((int)s);
            } else {
                double d1, d2;
                NUM_OPERAND(op1, d1, arithSlow);
                NUM_OPERAND(op2, d2, arithSlow);
                r = __JS_NewFloat64(context, d1 - d2);
            }
            set_value(context, &RA, r);
            break;
        }
        case RO(mul_any): {
            JSValue op1 = RB, op2 = RC, r;
            double d;
            if (likely(JSValue::bothInt(op1, op2))) {
                int32_t v1 = op1.as_int(), v2 = op2.as_int();
                int64_t s = (int64_t)v1 * v2;
                if (unlikely((int)s != s)) {
                    d = (double)s;
                    goto multiplyFp;
                }
                if (unlikely(s == 0 && (v1 | v2) < 0)) {
                    d = -0.0;
                    goto multiplyFp;
                }
                r = context->NewInt32((int)s);
            } else {
                double d1, d2;
                NUM_OPERAND(op1, d1, arithSlow);
                NUM_OPERAND(op2, d2, arithSlow);
                d = d1 * d2;
            multiplyFp:
                r = __JS_NewFloat64(context, d);
            }
            set_value(context, &RA, r);
            break;
        }
        case RO(div_any): {
            JSValue op1 = RB, op2 = RC;
            if (likely(JSValue::bothInt(op1, op2))) {
                JSValue r = context->NewFloat64((double)op1.as_int() / (double)op2.as_int());
                set_value(context, &RA, r);
                break;
            }
            goto arithSlow;
        }
        case RO(mod_any): {
            JSValue op1 = RB, op2 = RC;
            if (likely(JSValue::bothInt(op1, op2))) {
                int v1 = op1.as_int(), v2 = op2.as_int();
                if (likely(v1 >= 0 && v2 > 0)) {
                    set_value(context, &RA, context->NewInt32(v1 % v2));
                    break;
                }
            }
            goto arithSlow;
        }
        case RO(pow_any):
        arithSlow: {
            JSValue temporary[2];
            temporary[0] = context->DupValue(RB);
            temporary[1] = context->DupValue(RC);
            SETPC();
            if (jsBinaryArithSlow(context, temporary + 2, (OPCodeEnum)in->y))
                goto exception;
            set_value(context, &RA, temporary[0]);
            break;
        }
        case RO(band_any):
        case RO(bor_any):
        case RO(bxor_any):
        case RO(shl_any):
        case RO(sar_any): {
            JSValue op1 = RB, op2 = RC;
            if (likely(JSValue::bothInt(op1, op2))) {
                int32_t v1 = op1.as_int(), v2 = op2.as_int();
                int32_t r;
                switch (in->op) {
                case RO(band_any): r = v1 & v2; break;
                case RO(bor_any): r = v1 | v2; break;
                case RO(bxor_any): r = v1 ^ v2; break;
                case RO(shl_any): r = (int32_t)((uint32_t)v1 << (v2 & 0x1f)); break;
                default: r = v1 >> (v2 & 0x1f); break;
                }
                set_value(context, &RA, context->NewInt32(r));
            } else {
                JSValue temporary[2];
                temporary[0] = context->DupValue(op1);
                temporary[1] = context->DupValue(op2);
                SETPC();
                if (jsBinaryLogicSlow(context, temporary + 2, (OPCodeEnum)in->y))
                    goto exception;
                set_value(context, &RA, temporary[0]);
            }
            break;
        }
        case RO(shr_any): {
            JSValue op1 = RB, op2 = RC;
            if (likely(JSValue::bothInt(op1, op2))) {
                uint32_t v2 = (uint32_t)op2.as_int() & 0x1f;
                set_value(context, &RA, context->NewUint32((uint32_t)op1.as_int() >> v2));
            } else {
                JSValue temporary[2];
                temporary[0] = context->DupValue(op1);
                temporary[1] = context->DupValue(op2);
                SETPC();
                if (jsShrSlow(context, temporary + 2))
                    goto exception;
                set_value(context, &RA, temporary[0]);
            }
            break;
        }
        case RO(neg_any): {
            JSValue op1 = RB;
            uint32_t tag = op1.tag();
            double d;
            if (tag == JS_TAG_INT || tag == JS_TAG_BOOL || tag == JS_TAG_NULL) {
                int value = op1.as_int();
                if (unlikely(value == 0)) {
                    d = -0.0;
                    goto negativeFp;
                }
                if (unlikely(value == INT32_MIN)) {
                    d = -(double)value;
                    goto negativeFp;
                }
                set_value(context, &RA, context->NewInt32(-value));
            } else if (JS_TAG_IS_FLOAT64(tag)) {
                d = -op1.asFloat64();
            negativeFp:
                set_value(context, &RA, __JS_NewFloat64(context, d));
            } else {
                goto unarySlow;
            }
            break;
        }
        case RO(plus_any): {
            JSValue op1 = RB;
            uint32_t tag = op1.tag();
            if (tag == JS_TAG_INT || JS_TAG_IS_FLOAT64(tag))
                set_value(context, &RA, op1);
            else if (tag == JS_TAG_NULL || tag == JS_TAG_BOOL)
                set_value(context, &RA, context->NewInt32(op1.as_int()));
            else
                goto unarySlow;
            break;
        }
        case RO(inc_any): {
            JSValue op1 = RB;
            if (likely(op1.tag() == JS_TAG_INT && op1.as_int() != INT32_MAX)) {
                set_value(context, &RA, context->NewInt32(op1.as_int() + 1));
                break;
            }
            goto unarySlow;
        }
        case RO(dec_any): {
            JSValue op1 = RB;
            if (likely(op1.tag() == JS_TAG_INT && op1.as_int() != INT32_MIN)) {
                set_value(context, &RA, context->NewInt32(op1.as_int() - 1));
                break;
            }
            goto unarySlow;
        }
        unarySlow: {
            JSValue temporary[1];
            temporary[0] = context->DupValue(RB);
            SETPC();
            if (jsUnaryArithSlow(context, temporary + 1, (OPCodeEnum)in->y))
                goto exception;
            set_value(context, &RA, temporary[0]);
            break;
        }
        case RO(bnot_any): {
            JSValue op1 = RB;
            if (likely(op1.tag() == JS_TAG_INT)) {
                set_value(context, &RA, context->NewInt32(~op1.as_int()));
            } else {
                JSValue temporary[1];
                temporary[0] = context->DupValue(op1);
                SETPC();
                if (jsNotSlow(context, temporary + 1))
                    goto exception;
                set_value(context, &RA, temporary[0]);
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
                v = JS_ToNumericFree(context, context->DupValue(op1));
                if (JS_IsException(v))
                    goto exception;
            }
            set_value(context, &RA, v);
            break;
        }
        case RO(arrpush): {
            JSValue iv = registers[in->a + 1];
            if (unlikely(iv.tag() != JS_TAG_INT)) {
                SETPC();
                context->ThrowInternalError("invalid index for append");
                goto exception;
            }
            if (context->DefinePropertyValueUint32(RA, (uint32_t)iv.as_int(), context->DupValue(RB), JS_PROP_C_W_E) < 0) {
                SETPC();
                goto exception;
            }
            registers[in->a + 1] = context->NewInt32(iv.as_int() + 1);
            break;
        }
        case RO(arrappend): {
            JSValue temporary[3];
            temporary[0] = RA; temporary[1] = registers[in->a + 1]; temporary[2] = RB;
            SETPC();
            if (jsAppendEnumerate(context, temporary + 3))
                goto exception;
            registers[in->a + 1] = temporary[1];
            break;
        }
        case RO(applyfn): {
            JSValue r;
            SETPC();
            r = jsFunctionApply(context, registers[in->b], 2, (JSValueConst *)&registers[in->b + 1], in->x);
            if (unlikely(JS_IsException(r)))
                goto exception;
            set_value(context, &RA, r);
            break;
        }
        case RO(tostr_any): {
            JSValue v;
            SETPC();
            v = context->ToString(RB);
            if (JS_IsException(v))
                goto exception;
            set_value(context, &RA, v);
            break;
        }
        case RO(typeof_any): {
            JSAtom atom = jsOperatorTypeof(context, RB);
            set_value(context, &RA, context->AtomToString(atom));
            break;
        }

        /* ---- comparisons: the destination is a boolean register ---- */
        case RO(lt_any):
        case RO(le_any):
        case RO(gt_any):
        case RO(ge_any): {
            JSValue op1 = RB, op2 = RC;
            if (likely(JSValue::bothInt(op1, op2))) {
                int32_t v1 = op1.as_int(), v2 = op2.as_int();
                int result;
                switch (in->op) {
                case RO(lt_any): result = v1 < v2; break;
                case RO(le_any): result = v1 <= v2; break;
                case RO(gt_any): result = v1 > v2; break;
                default: result = v1 >= v2; break;
                }
                RA = context->NewBool(result);
            } else if (JS_TAG_IS_FLOAT64(op1.tag()) || JS_TAG_IS_FLOAT64(op2.tag())) {
                double d1, d2;
                int result;
                NUM_OPERAND(op1, d1, relativeSlow);
                NUM_OPERAND(op2, d2, relativeSlow);
                switch (in->op) {
                case RO(lt_any): result = d1 < d2; break;
                case RO(le_any): result = d1 <= d2; break;
                case RO(gt_any): result = d1 > d2; break;
                default: result = d1 >= d2; break;
                }
                RA = context->NewBool(result);
            } else {
                goto relativeSlow;
            }
            break;
        }
        relativeSlow: {
            JSValue temporary[2];
            temporary[0] = context->DupValue(RB);
            temporary[1] = context->DupValue(RC);
            SETPC();
            if (jsRelationalSlow(context, temporary + 2, (OPCodeEnum)in->y))
                goto exception;
            RA = temporary[0];
            break;
        }
        case RO(eq_any):
        case RO(ne_any): {
            JSValue op1 = RB, op2 = RC;
            int inv = in->op == RO(ne_any);
            if (likely(JSValue::bothInt(op1, op2))) {
                RA = context->NewBool((op1.as_int() == op2.as_int()) ^ inv);
            } else if (op1.tag() == JS_TAG_STRING && op2.tag() == JS_TAG_STRING) {
                RA = context->NewBool(jsStringEq(context, JS_VALUE_GET_STRING(op1),
                                               JS_VALUE_GET_STRING(op2)) ^ inv);
            } else {
                JSValue temporary[2];
                temporary[0] = context->DupValue(op1);
                temporary[1] = context->DupValue(op2);
                SETPC();
                if (jsEqSlow(context, temporary + 2, inv))
                    goto exception;
                RA = temporary[0];
            }
            break;
        }
        case RO(seq_any):
        case RO(sne_any): {
            JSValue op1 = RB, op2 = RC;
            int inv = in->op == RO(sne_any);
            int result;
            if (likely(JSValue::bothInt(op1, op2))) {
                result = op1.as_int() == op2.as_int();
            } else if (op1.tag() == JS_TAG_OBJECT) {
                result = op2.tag() == JS_TAG_OBJECT &&
                    JS_VALUE_GET_OBJ(op1) == JS_VALUE_GET_OBJ(op2);
            } else {
                SETPC();
                result = jsStrictEq(context, op1, op2);
            }
            RA = context->NewBool(result ^ inv);
            break;
        }
        case RO(lnot_any): {
            JSValue v = RB;
            int result;
            if ((uint32_t)v.tag() <= JS_TAG_UNDEFINED)
                result = v.as_int() != 0;
            else
                result = context->ToBool(v);
            RA = context->NewBool(!result);
            break;
        }
        case RO(isundef_any):
            RA = context->NewBool(RB.tag() == JS_TAG_UNDEFINED);
            break;
        case RO(isnull_any):
            RA = context->NewBool(RB.tag() == JS_TAG_NULL);
            break;
        case RO(isundefnull_any):
            RA = context->NewBool(RB.tag() == JS_TAG_UNDEFINED || RB.tag() == JS_TAG_NULL);
            break;
        case RO(instanceof_any):
        case RO(in_any):
        case RO(delete_any): {
            JSValue temporary[2];
            int returnValue;
            temporary[0] = context->DupValue(RB);
            temporary[1] = context->DupValue(RC);
            SETPC();
            if (in->op == RO(instanceof_any))
                returnValue = jsOperatorInstanceof(context, temporary + 2);
            else if (in->op == RO(in_any))
                returnValue = jsOperatorIn(context, temporary + 2);
            else
                returnValue = jsOperatorDelete(context, temporary + 2);
            if (unlikely(returnValue)) {
                context->FreeValue(temporary[0]);
                context->FreeValue(temporary[1]);
                goto exception;
            }
            RA = temporary[0];
            break;
        }
        default:
            context->ThrowInternalError("invalid register opcode");
            goto exception;
        }
    }

 exception:
    if (isBacktraceNeeded(context, runtime->current_exception)) {
        frame->currentProgramCounter = b->byteCodeBuffer + registerCode->sourceProgramCounter[ip - 1 - instructions] + 1;
        buildBacktrace(context, runtime->current_exception, NULL, 0, 0, 0);
    }
    if (nhandlers > 0 && !runtime->currentExceptionIsUncatchable) {
        const RXInst *h = handlers[--nhandlers];
        JSValue e = runtime->current_exception;
        runtime->current_exception = JS_UNINITIALIZED;
        set_value(context, &registers[h->a], e);
        ip = instructions + h->x;
        goto resume;
    }
    ret_val = JS_EXCEPTION;
 done:
    PROF_SET(1001);
    if (as) {
        /* the driver closes the variables and frees the frame */
        frame->currentStackPointer = registers + registerCount + as->argumentCount + 1;
        runtime->callStackTop = (uint8_t *)argbuf;
        runtime->currentStackFrame = frame->previousFrame;
        return ret_val;
    }
    if (unlikely(b->variableReferenceCount != 0))
        closeVariableReferences(runtime, b, frame);
    PROF_SET(1007);
    for (i = 0; i < registerCount; i++)
        context->FreeValue(registers[i]);
    runtime->callStackTop = (uint8_t *)registers;
    runtime->currentStackFrame = frame->previousFrame;
    return ret_val;
#undef RA
#undef RB
#undef RC
#undef SETPC
#undef NUM_OPERAND
}
