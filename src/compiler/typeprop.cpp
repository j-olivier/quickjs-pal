#include "compiler/typeprop.h"
#include "compiler/ir.h"
#include <string.h>

namespace {

enum : uint8_t { KN_NONE, KN_I32, KN_F64 };

template <typename T>
T *allocateArray(IRFunc *f, size_t n)
{
    if (n == 0)
        n = 1;
    if (n > ((size_t)1 << 30) / sizeof(T))
        return NULL;
    T *p = (T *)f->al.reallocateFunction(f->al.opaque, NULL, n * sizeof(T));
    if (p)
        memset(p, 0, n * sizeof(T));
    return p;
}

void free_array(IRFunc *f, void *p)
{
    if (p)
        f->al.reallocateFunction(f->al.opaque, p, 0);
}

struct Fw {
    IRFunc *f;
    IRFunc g;
    const TypeInput *in;
    TypeStats *st;
    uint32_t n0;        /* registers of the original function */
    uint32_t extra;     /* most fresh registers the pass may add */
    uint32_t nfresh;
    bool gaveUp;
    bool nr;            /* no renaming: typed registers are variables (second run) */

    uint8_t *known;     /* per original register: KN_* */
    uint32_t *shadow;   /* typed register holding the value, or IR_NO_REG (see cval) */
    int32_t *cval;      /* constant value while shadow is IR_NO_REG */
    uint32_t *rename;   /* original typed register -> fresh register */
    uint32_t *renameBlk;
    uint32_t blk;
    uint32_t *dirty;
    uint32_t ndirty;
    uint16_t *uses;     /* per original register: number of reads */
    struct { bool valid; IROp op; uint32_t d, ta, tb; bool f64; } programCounter;
    static const uint32_t DIRTY_MAX = 256;

    bool stable(uint32_t r) const
    {
        return !(r < in->nfixed && in->captured && in->captured[r]);
    }

    bool isNumberTyped(uint32_t r) const
    {
        if (r >= n0)
            return false;
        IRType t = f->registerTypes[r];
        return t == IRType::i32 || t == IRType::f64;
    }

    void resetBlock()
    {
        for (uint32_t i = 0; i < ndirty; i++)
            known[dirty[i]] = KN_NONE;
        ndirty = 0;
        blk++;
    }

    void kill(uint32_t r)
    {
        if (r < n0)
            known[r] = KN_NONE;
    }

    void record(uint32_t r, uint8_t k, uint32_t shape, int32_t closureVariableEntry)
    {
        if (r >= n0 || !stable(r))
            return;
        if (known[r] == KN_NONE) {
            if (ndirty == DIRTY_MAX) {
                for (uint32_t i = 0; i < ndirty; i++)
                    known[dirty[i]] = KN_NONE;
                ndirty = 0;
            }
            dirty[ndirty++] = r;
        }
        known[r] = k;
        shadow[r] = shape;
        cval[r] = closureVariableEntry;
    }

    uint32_t fresh(IRType t)
    {
        if (nfresh >= extra) {
            gaveUp = true;
            return IR_NO_REG;
        }
        uint32_t r = g.newRegister(t);
        if (r == IR_NO_REG)
            gaveUp = true;
        nfresh++;
        return r;
    }

    /* a typed register is about to be written: values remembered in it are stale */
    void invalidateShadow(uint32_t r)
    {
        if (r < n0 && known[r] != KN_NONE)
            known[r] = KN_NONE;
        for (uint32_t i = 0; i < ndirty; i++) {
            uint32_t d = dirty[i];
            if (known[d] != KN_NONE && shadow[d] == r)
                known[d] = KN_NONE;
        }
    }

    /* typed register holding the known value of r (a constant is
       materialised on first use) */
    uint32_t shadowOf(uint32_t r)
    {
        if (shadow[r] == IR_NO_REG) {
            uint32_t nu = fresh(IRType::i32);
            if (nu == IR_NO_REG)
                return IR_NO_REG;
            g.emitImm(IROp::ldi_i32, nu, IR_NO_REG, cval[r]);
            shadow[r] = nu;
        }
        return shadow[r];
    }

    bool emitCopy(const IRInst &y)
    {
        IROp op = (IROp)y.op;
        switch (op_info(y.op).cls) {
        case InstClass::RI: case InstClass::RRI:
            return g.emitImm(op, y.a, y.b, y.imm);
        case InstClass::RK: case InstClass::RRK:
            return g.emitK(op, y.a, y.b, y.k);
        case InstClass::J: case InstClass::RJ: case InstClass::RRJ:
            return g.emit_jump(op, y.a, y.b, y.label);
        case InstClass::CALL:
            return g.emitCall(op, y.a, y.callee, y.thisreg,
                               f->arguments ? &f->arguments[y.argumentsOff] : NULL, y.argumentCount, y.k);
        default:
            return g.emit(op, y.a, y.b, y.c);
        }
    }

    void flushCompare()
    {
        if (programCounter.valid) {
            programCounter.valid = false;
            g.emit(programCounter.op, programCounter.d, programCounter.ta, programCounter.tb);
        }
    }

    /* typed register of r as f64 (an i32 is converted) */
    uint32_t asF64(uint32_t r)
    {
        uint32_t shape = shadowOf(r);
        if (shape == IR_NO_REG || known[r] == KN_F64)
            return shape;
        uint32_t nu = fresh(IRType::f64);
        if (nu != IR_NO_REG)
            g.emit(IROp::i32_to_f64, nu, shape);
        return nu;
    }

    /* a variable declared i32 or f64 always holds such a number */
    uint8_t declared(uint32_t r) const
    {
        if (r >= in->nfixed || !in->var_type || !stable(r))
            return KN_NONE;
        uint8_t t = in->var_type[r];
        return t == 1 ? KN_I32 :
               t == 2 ? KN_F64 : KN_NONE;
    }

    /* gives a declared variable a typed copy, valid until the variable is written */
    void useDeclared(uint32_t r)
    {
        uint8_t d = declared(r);
        if (r >= n0 || known[r] != KN_NONE || d == KN_NONE)
            return;
        uint32_t nu = fresh(d == KN_I32 ? IRType::i32 : IRType::f64);
        if (nu == IR_NO_REG)
            return;
        g.emit(d == KN_I32 ? IROp::unbox_i32 : IROp::unbox_f64, nu, r);
        record(r, d, nu, 0);
    }

    /* typed arithmetic needs two numbers known by value flow or declaration,
       one of them an f64 */
    void useDeclaredPair(const IRInst &y, bool needF64)
    {
        uint8_t kb = known[y.b] != KN_NONE ? known[y.b] : declared(y.b);
        uint8_t kc = known[y.c] != KN_NONE ? known[y.c] : declared(y.c);
        if (kb == KN_NONE || kc == KN_NONE || (needF64 && kb != KN_F64 && kc != KN_F64))
            return;
        useDeclared(y.b);
        useDeclared(y.c);
    }

    bool bothKnown(const IRInst &y) const
    {
        return y.b < n0 && y.c < n0 && known[y.b] != KN_NONE && known[y.c] != KN_NONE;
    }

    void step(const IRInst &x);
    bool run();
};

void Fw::step(const IRInst &x)
{
    IRInst y = x;
    IROp op = (IROp)y.op;
    const RegOpInfo &oi = op_info(y.op);
    bool call = oi.cls == InstClass::CALL;
    uint32_t *opr[3] = { &y.a, &y.b, &y.c };
    const Operand *od[3] = { &oi.a, &oi.b, &oi.c };

    g.currentSourceProgramCounter = x.sourceProgramCounter;

    if (!call && !nr) {
        /* typed reads go through the rename made by the defining instruction */
        for (int i = 0; i < 3; i++) {
            uint32_t r = *opr[i];
            if (!od[i]->present() || r == IR_NO_REG || !isNumberTyped(r))
                continue;
            if (od[i]->role != OperandRole::use && od[i]->role != OperandRole::take)
                continue;
            if (renameBlk[r] != blk) {
                gaveUp = true;
                return;
            }
            *opr[i] = rename[r];
        }
    }

    switch (op) {
    case IROp::unbox_i32:
    case IROp::unbox_f64: {
        uint8_t want = op == IROp::unbox_i32 ? KN_I32 : KN_F64;
        uint32_t source = y.b, alias;
        if (nr) {
            if (known[source] == want) {
                uint32_t shape = shadowOf(source);
                if (shape == IR_NO_REG)
                    return;
                if (shape != y.a) {
                    invalidateShadow(y.a);
                    g.emit(op == IROp::unbox_i32 ? IROp::mov_i32 : IROp::mov_f64, y.a, shape);
                }
                st->folded++;
            } else if (want == KN_F64 && known[source] == KN_I32) {
                uint32_t shape = shadowOf(source);
                if (shape == IR_NO_REG)
                    return;
                invalidateShadow(y.a);
                g.emit(IROp::i32_to_f64, y.a, shape);
                st->folded++;
            } else {
                invalidateShadow(y.a);
                g.emit(op, y.a, source);
                record(source, want, y.a, 0);
            }
            return;
        }
        if (known[source] == want) {
            alias = shadowOf(source);
            st->folded++;
        } else if (want == KN_F64 && known[source] == KN_I32) {
            uint32_t shape = shadowOf(source);
            alias = fresh(IRType::f64);
            if (shape == IR_NO_REG || alias == IR_NO_REG)
                return;
            g.emit(IROp::i32_to_f64, alias, shape);
            record(source, KN_F64, alias, 0);
            st->folded++;
        } else {
            alias = fresh(want == KN_I32 ? IRType::i32 : IRType::f64);
            if (alias == IR_NO_REG)
                return;
            g.emit(op, alias, source);
            record(source, want, alias, 0);
        }
        if (alias == IR_NO_REG)
            return;
        rename[y.a] = alias;
        renameBlk[y.a] = blk;
        return;
    }
    case IROp::box_i32:
    case IROp::box_f64:
        emitCopy(y);
        kill(y.a);
        record(y.a, op == IROp::box_i32 ? KN_I32 : KN_F64, y.b, 0);
        return;
    case IROp::mov_any:
    case IROp::take_any: {
        if (y.a != y.b && y.a < n0 && y.b < n0 && known[y.b] != KN_NONE && stable(y.a)) {
            uint8_t kn = known[y.b];
            uint32_t shape = shadowOf(y.b);
            if (shape == IR_NO_REG)
                return;
            g.emit(kn == KN_I32 ? IROp::box_i32 : IROp::box_f64, y.a, shape);
            kill(y.a);
            record(y.a, kn, shape, 0);
            if (op == IROp::take_any)
                kill(y.b);
            st->boxed++;
            return;
        }
        emitCopy(y);
        kill(y.a);
        if (op == IROp::take_any)
            kill(y.b);
        return;
    }
    case IROp::ldk_any: {
        emitCopy(y);
        kill(y.a);
        uint64_t p = f->consts[y.k].payload;
        if ((uint32_t)(p >> 32) == IR_VAL_INT)
            record(y.a, KN_I32, IR_NO_REG, (int32_t)(uint32_t)p);
        else if ((uint32_t)(p >> 32) == IR_VAL_CPOOL && in->constantPoolF64 && (uint32_t)p < in->ncpool &&
                 in->constantPoolF64[(uint32_t)p] && stable(y.a)) {
            /* a float64 constant: a typed copy is loaded once */
            uint32_t nu = fresh(IRType::f64);
            if (nu == IR_NO_REG)
                return;
            g.emit(IROp::unbox_f64, nu, y.a);
            record(y.a, KN_F64, nu, 0);
        }
        return;
    }
    case IROp::add_any: case IROp::sub_any: case IROp::mul_any: case IROp::div_any: {
        if (y.b < n0 && y.c < n0)
            useDeclaredPair(y, true);
        if (!bothKnown(y) || (known[y.b] != KN_F64 && known[y.c] != KN_F64))
            break;
        IROp fo = op == IROp::add_any ? IROp::add_f64 : op == IROp::sub_any ? IROp::sub_f64 :
                   op == IROp::mul_any ? IROp::mul_f64 : IROp::div_f64;
        uint32_t ta = asF64(y.b), tb = asF64(y.c), t = fresh(IRType::f64);
        if (ta == IR_NO_REG || tb == IR_NO_REG || t == IR_NO_REG)
            return;
        g.emit(fo, t, ta, tb);
        kill(y.a);
        g.emit(IROp::box_f64, y.a, t);
        record(y.a, KN_F64, t, 0);
        st->folded++;
        return;
    }
    case IROp::lt_any: case IROp::le_any: case IROp::gt_any: case IROp::ge_any: {
        if (y.b < n0 && y.c < n0)
            useDeclaredPair(y, false);
        if (!bothKnown(y))
            break;
        bool f64 = known[y.b] == KN_F64 || known[y.c] == KN_F64;
        uint32_t ta = f64 ? asF64(y.b) : shadowOf(y.b);
        uint32_t tb = f64 ? asF64(y.c) : shadowOf(y.c);
        if (ta == IR_NO_REG || tb == IR_NO_REG)
            return;
        int k = op == IROp::lt_any ? 0 : op == IROp::le_any ? 1 : op == IROp::gt_any ? 2 : 3;
        static const IROp ci[4] = { IROp::lt_i32, IROp::le_i32, IROp::gt_i32, IROp::ge_i32 };
        static const IROp cf[4] = { IROp::lt_f64, IROp::le_f64, IROp::gt_f64, IROp::ge_f64 };
        kill(y.a);
        programCounter.valid = true;
        programCounter.op = f64 ? cf[k] : ci[k];
        programCounter.d = y.a;
        programCounter.ta = ta;
        programCounter.tb = tb;
        programCounter.f64 = f64;
        st->folded++;
        return;
    }
    case IROp::jfalse_boolean: case IROp::jtrue_boolean: {
        if (!programCounter.valid || programCounter.d != y.a || y.a >= n0 || uses[y.a] != 1) {
            flushCompare();
            break;
        }
        programCounter.valid = false;
        int k = 0;
        switch (programCounter.op) {
        case IROp::lt_i32: case IROp::lt_f64: k = 0; break;
        case IROp::le_i32: case IROp::le_f64: k = 1; break;
        case IROp::gt_i32: case IROp::gt_f64: k = 2; break;
        default: k = 3; break;
        }
        bool whenTrue = op == IROp::jtrue_boolean;
        IROp jo;
        if (programCounter.f64) {
            static const IROp jt[4] = { IROp::jlt_f64, IROp::jle_f64, IROp::jgt_f64, IROp::jge_f64 };
            static const IROp jf[4] = { IROp::jnlt_f64, IROp::jnle_f64, IROp::jngt_f64, IROp::jnge_f64 };
            jo = whenTrue ? jt[k] : jf[k];
        } else {
            static const IROp jt[4] = { IROp::jlt_i32, IROp::jle_i32, IROp::jgt_i32, IROp::jge_i32 };
            static const IROp jf[4] = { IROp::jge_i32, IROp::jgt_i32, IROp::jle_i32, IROp::jlt_i32 };
            jo = whenTrue ? jt[k] : jf[k];
        }
        g.emit_jump(jo, programCounter.ta, programCounter.tb, y.label);
        st->folded++;
        return;
    }
    case IROp::tonum_any: case IROp::inc_any: case IROp::dec_any: {
        if (y.b >= n0 || known[y.b] != KN_I32)
            break;
        uint32_t shape = shadowOf(y.b);
        if (shape == IR_NO_REG)
            return;
        uint32_t t = shape;
        if (op != IROp::tonum_any) {
            t = fresh(IRType::i32);
            if (t == IR_NO_REG)
                return;
            g.emit(op == IROp::inc_any ? IROp::inc_i32 : IROp::dec_i32, t, shape);
        }
        kill(y.a);
        g.emit(IROp::box_i32, y.a, t);
        record(y.a, KN_I32, t, 0);
        st->folded++;
        return;
    }
    default:
        break;
    }

    /* typed definitions get fresh registers, any definitions kill what is known */
    if (!call) {
        for (int i = 0; i < 3; i++) {
            uint32_t r = *opr[i];
            if (!od[i]->present() || r == IR_NO_REG)
                continue;
            if (od[i]->role != OperandRole::def && od[i]->role != OperandRole::take)
                continue;
            if (isNumberTyped(r)) {
                if (nr) {
                    invalidateShadow(r);
                    continue;
                }
                uint32_t nu = fresh(f->registerTypes[r]);
                if (nu == IR_NO_REG)
                    return;
                rename[r] = nu;
                renameBlk[r] = blk;
                *opr[i] = nu;
            } else {
                kill(r);
            }
        }
    } else if (y.a != IR_NO_REG) {
        kill(y.a);
    }
    emitCopy(y);
}

bool Fw::run()
{
    uint32_t ninsts = f->ninsts;
    uint32_t *labHead = allocateArray<uint32_t>(f, (size_t)ninsts + 1);
    uint32_t *labNext = allocateArray<uint32_t>(f, f->nlabels);
    bool ok = labHead && labNext;
    if (ok) {
        for (uint32_t i = 0; i <= ninsts; i++)
            labHead[i] = IR_NO_LABEL;
        for (uint32_t l = 0; l < f->nlabels; l++) {
            int64_t position = f->labelPosition[l];
            if (position >= 0 && (uint64_t)position <= ninsts) {
                labNext[l] = labHead[position];
                labHead[position] = l;
            }
        }
        for (uint32_t r = 0; r < n0; r++)
            g.newRegister(f->registerTypes[r]);
        for (uint32_t k = 0; k < f->nconsts; k++)
            g.add_const(f->consts[k].kind, f->consts[k].payload);
        for (uint32_t l = 0; l < f->nlabels; l++)
            g.newLabel();
        blk = 1;
        for (uint32_t i = 0; i < ninsts && g.ok() && !gaveUp; i++) {
            bool leader = labHead[i] != IR_NO_LABEL ||
                (i > 0 && (op_info(f->instructions[i - 1].op).flags & (RF_TERM | RF_BRANCH)));
            if (programCounter.valid) {
                const IRInst &nx = f->instructions[i];
                bool cand = !leader && (nx.op == (uint16_t)IROp::jfalse_boolean ||
                                        nx.op == (uint16_t)IROp::jtrue_boolean) && nx.a == programCounter.d;
                if (!cand)
                    flushCompare();
            }
            if (leader)
                resetBlock();
            for (uint32_t l = labHead[i]; l != IR_NO_LABEL; l = labNext[l])
                g.bind(l);
            step(f->instructions[i]);
        }
        flushCompare();
        for (uint32_t l = labHead[ninsts]; l != IR_NO_LABEL && g.ok(); l = labNext[l])
            g.bind(l);
    }
    free_array(f, labHead);
    free_array(f, labNext);
    return ok;
}

} // namespace

bool irForwardTypes(IRFunc *f, const TypeInput &in, TypeStats *stats)
{
    TypeStats local;
    if (!stats)
        stats = &local;
    memset(stats, 0, sizeof(*stats));
    if (!f->ok() || f->ninsts == 0 || f->registerCount == 0)
        return true;

    /* nothing to do without a typed operation */
    bool anyTyped = false;
    for (uint32_t i = 0; i < f->ninsts && !anyTyped; i++) {
        IROp op = (IROp)f->instructions[i].op;
        anyTyped = op == IROp::unbox_i32 || op == IROp::unbox_f64;
    }
    if (!anyTyped)
        return true;

    Fw w = {};
    w.f = f;
    w.nr = in.typedLocals;
    w.in = &in;
    w.st = stats;
    w.n0 = f->registerCount;
    uint32_t room = IR_MAX_REGS > w.n0 ? IR_MAX_REGS - w.n0 : 0;
    if (room > 60000 - (w.n0 < 60000 ? w.n0 : 60000))
        room = 60000 - (w.n0 < 60000 ? w.n0 : 60000);
    w.extra = f->ninsts * 2 + 16;
    if (w.extra > room)
        w.extra = room;
    w.known = allocateArray<uint8_t>(f, w.n0);
    w.shadow = allocateArray<uint32_t>(f, w.n0);
    w.cval = allocateArray<int32_t>(f, w.n0);
    w.rename = allocateArray<uint32_t>(f, w.n0);
    w.renameBlk = allocateArray<uint32_t>(f, w.n0);
    w.dirty = allocateArray<uint32_t>(f, Fw::DIRTY_MAX + 1);
    w.uses = allocateArray<uint16_t>(f, w.n0);
    if (w.uses) {
        for (uint32_t i = 0; i < f->ninsts; i++) {
            const IRInst &q = f->instructions[i];
            const RegOpInfo &qi = op_info(q.op);
            if (qi.cls == InstClass::CALL) {
                if (q.callee < w.n0 && w.uses[q.callee] < 65535) w.uses[q.callee]++;
                if (q.thisreg < w.n0 && w.uses[q.thisreg] < 65535) w.uses[q.thisreg]++;
                for (uint32_t k = 0; k < q.argumentCount && f->arguments; k++) {
                    uint32_t r = f->arguments[q.argumentsOff + k];
                    if (r < w.n0 && w.uses[r] < 65535) w.uses[r]++;
                }
                continue;
            }
            const uint32_t rr[3] = { q.a, q.b, q.c };
            const Operand *od[3] = { &qi.a, &qi.b, &qi.c };
            for (int k = 0; k < 3; k++)
                if (od[k]->present() && rr[k] < w.n0 && od[k]->role != OperandRole::def && w.uses[rr[k]] < 65535)
                    w.uses[rr[k]]++;
        }
    }
    bool ok = w.known && w.shadow && w.cval && w.rename && w.renameBlk && w.dirty && w.uses;
    bool built = false, inited = false;
    if (ok) {
        w.g.initialize(f->al);
        inited = true;
        ok = w.run();
        built = ok && w.g.ok() && !w.gaveUp;
    }
    if (built) {
        f->destroy();
        *f = w.g;
    } else {
        if (inited)
            w.g.destroy();
        stats->unchanged = true;
    }
    free_array(f, w.known);
    free_array(f, w.shadow);
    free_array(f, w.cval);
    free_array(f, w.rename);
    free_array(f, w.renameBlk);
    free_array(f, w.dirty);
    free_array(f, w.uses);
    return ok || stats->unchanged;
}

/* ======================================================================
 * Typed arguments and locals
 * ====================================================================== */

namespace {

struct Lo {
    IRFunc *f;
    IRFunc g;
    const TypeInput *in;
    TypeStats *st;
    uint32_t n0, extra, nfresh;
    bool gaveUp;

    uint8_t *kind;        /* per fixed register: KN_* of its typed form, 0 = not typed */
    uint8_t *bad;
    uint8_t *needI32;
    uint32_t *firstReference;  /* first instruction that mentions the register */
    uint16_t *firstOperation;
    uint32_t *tv;         /* typed register used for the variable */
    uint32_t *lastuse;    /* per register: last instruction that reads it */
    uint32_t *alias;      /* fresh typed register -> register holding the same value */
    uint32_t *act;        /* aliases to forget at the next block boundary */
    uint32_t nact;
    uint8_t *initializeKnown;  /* per fixed register: the TDZ check already passed in this block */
    uint32_t *ikList;
    uint32_t nik;
    uint32_t entryEnd;
    uint32_t current;         /* input instruction being processed */
    bool inited;

    bool pendValid;
    IRInst pend;

    bool stable(uint32_t r) const
    {
        return !(r < in->nfixed && in->captured && in->captured[r]);
    }

    bool isNumberTyped(uint32_t r) const
    {
        if (r >= n0)
            return false;
        IRType t = f->registerTypes[r];
        return t == IRType::i32 || t == IRType::f64;
    }

    bool isVariable(uint32_t r) const { return r < in->nfixed && kind[r] != KN_NONE; }

    uint32_t fresh(IRType t)
    {
        if (nfresh >= extra) {
            gaveUp = true;
            return IR_NO_REG;
        }
        uint32_t r = g.newRegister(t);
        if (r == IR_NO_REG)
            gaveUp = true;
        nfresh++;
        return r;
    }

    IRType typeOfKind(uint8_t k) const
    {
        return k == KN_I32 ? IRType::i32 : IRType::f64;
    }

    bool emitCopy(const IRInst &y, const uint32_t *arguments)
    {
        IROp op = (IROp)y.op;
        switch (op_info(y.op).cls) {
        case InstClass::RI: case InstClass::RRI:
            return g.emitImm(op, y.a, y.b, y.imm);
        case InstClass::RK: case InstClass::RRK:
            return g.emitK(op, y.a, y.b, y.k);
        case InstClass::J: case InstClass::RJ: case InstClass::RRJ:
            return g.emit_jump(op, y.a, y.b, y.label);
        case InstClass::CALL:
            return g.emitCall(op, y.a, y.callee, y.thisreg, arguments, y.argumentCount, y.k);
        default:
            return g.emit(op, y.a, y.b, y.c);
        }
    }

    void flush()
    {
        if (pendValid) {
            pendValid = false;
            emitCopy(pend, NULL);
        }
    }

    static bool isTypedMove(uint16_t op)
    {
        return op == (uint16_t)IROp::mov_i32 || op == (uint16_t)IROp::mov_f64;
    }

    /* A typed operation whose result feeds only a move into a variable writes
       the variable directly. */
    static bool fusable(const IRInst &y)
    {
        const RegOpInfo &oi = op_info(y.op);
        if (oi.cls == InstClass::CALL || oi.cls == InstClass::J ||
            oi.cls == InstClass::RJ || oi.cls == InstClass::RRJ)
            return false;
        if (oi.flags & (RF_TERM | RF_BRANCH | RF_SIDE))
            return false;
        return oi.a.present() && oi.a.role == OperandRole::def;
    }

    void put(const IRInst &y)
    {
        if (pendValid) {
            if (isTypedMove(y.op) && y.b == pend.a && y.b < n0 && lastuse[y.b] == current &&
                y.a != IR_NO_REG) {
                pend.a = y.a;
                flush();
                return;
            }
            flush();
        }
        if (fusable(y) && !isTypedMove(y.op) && isFreshTyped(y.a)) {
            pend = y;
            pendValid = true;
            return;
        }
        emitCopy(y, NULL);
    }

    bool isFreshTyped(uint32_t r) const
    {
        return r < n0 && r >= in->nfixed && isNumberTyped(r);
    }

    void forgetAliases()
    {
        for (uint32_t i = 0; i < nact; i++)
            alias[act[i]] = IR_NO_REG;
        nact = 0;
        for (uint32_t i = 0; i < nik; i++)
            initializeKnown[ikList[i]] = 0;
        nik = 0;
    }

    uint32_t resolve(uint32_t r) const
    {
        return r < n0 && alias[r] != IR_NO_REG ? alias[r] : r;
    }

    void addAlias(uint32_t u, uint32_t target)
    {
        if (nact >= extra + 16) {
            gaveUp = true;
            return;
        }
        alias[u] = target;
        act[nact++] = u;
    }

    /* the variable register `t` is about to be written */
    void beforeDefinition(uint32_t t)
    {
        bool any = false;
        for (uint32_t i = 0; i < nact; i++) {
            uint32_t u = act[i];
            if (alias[u] == t && lastuse[u] != IR_NO_REG && lastuse[u] > current) {
                if (!any) {
                    flush();
                    any = true;
                }
                g.emit(g.registerTypes[t] == IRType::i32 ? IROp::mov_i32 : IROp::mov_f64, u, t);
                alias[u] = IR_NO_REG;
            }
        }
    }

    bool hasAliasTo(uint32_t t) const
    {
        for (uint32_t i = 0; i < nact; i++)
            if (alias[act[i]] == t && lastuse[act[i]] != IR_NO_REG && lastuse[act[i]] > current)
                return true;
        return false;
    }

    void noteInitialize(uint32_t v)
    {
        if (!initializeKnown[v] && nik < n0) {
            initializeKnown[v] = 1;
            ikList[nik++] = v;
        }
    }

    void step(const IRInst &x);
    void scan();
    bool run();
};

void Lo::scan()
{
    uint32_t ninsts = f->ninsts;
    for (uint32_t r = 0; r < in->nfixed; r++)
        firstReference[r] = IR_NO_REG;
    for (uint32_t r = 0; r < n0; r++)
        lastuse[r] = IR_NO_REG;
    for (uint32_t i = 0; i < ninsts; i++) {
        const IRInst &x = f->instructions[i];
        const RegOpInfo &oi = op_info(x.op);
        IROp op = (IROp)x.op;
        auto visit = [&](uint32_t r, OperandRole role, bool isCallDestination) {
            if (r == IR_NO_REG || r >= n0)
                return;
            if (role == OperandRole::use || role == OperandRole::take)
                lastuse[r] = i;
            if (r >= in->nfixed || !stable(r))
                return;
            if (firstReference[r] == IR_NO_REG) {
                firstReference[r] = i;
                firstOperation[r] = x.op;
            }
            if (role == OperandRole::def) {
                if (isCallDestination) {
                    bad[r] = 1;
                } else if (op == IROp::box_i32 || op == IROp::box_f64) {
                    uint8_t k = op == IROp::box_i32 ? KN_I32 : KN_F64;
                    /* integers and doubles written to one variable: it is an f64 */
                    if (kind[r] != KN_NONE && kind[r] != k)
                        kind[r] = KN_F64;
                    else
                        kind[r] = k;
                } else if (op != IROp::ld_uninit) {
                    bad[r] = 1;
                }
            } else if (op == IROp::unbox_i32) {
                needI32[r] = 1;
            }
        };
        if (oi.cls == InstClass::CALL) {
            visit(x.a, OperandRole::def, true);
            visit(x.callee, OperandRole::use, false);
            visit(x.thisreg, OperandRole::use, false);
            for (uint32_t k = 0; k < x.argumentCount; k++)
                visit(f->arguments[x.argumentsOff + k], OperandRole::use, false);
        } else {
            if (oi.a.present()) visit(x.a, oi.a.role, false);
            if (oi.b.present()) visit(x.b, oi.b.role, false);
            if (oi.c.present()) visit(x.c, oi.c.role, false);
        }
    }
}

void Lo::step(const IRInst &x)
{
    IRInst y = x;
    IROp op = (IROp)y.op;
    const RegOpInfo &oi = op_info(y.op);
    bool call = oi.cls == InstClass::CALL;

    g.currentSourceProgramCounter = x.sourceProgramCounter;

    switch (op) {
    case IROp::unbox_i32:
    case IROp::unbox_f64:
        if (isVariable(y.b)) {
            uint8_t want = op == IROp::unbox_i32 ? KN_I32 : KN_F64;
            uint32_t t = tv[y.b];
            if (y.b < in->parameterCount && current == firstReference[y.b]) {
                /* the entry check of an argument: the typed copy is its result */
                flush();
                g.emit(op, t, y.b);
                addAlias(y.a, t);
            } else if (kind[y.b] == want) {
                addAlias(y.a, t);
            } else {
                /* an i32 variable read as f64 */
                uint32_t nu = fresh(IRType::f64);
                if (nu == IR_NO_REG)
                    return;
                flush();
                g.emit(IROp::i32_to_f64, nu, t);
                addAlias(y.a, nu);
            }
            return;
        }
        break;
    case IROp::box_i32:
    case IROp::box_f64:
        if (isVariable(y.a)) {
            uint32_t t = tv[y.a];
            uint32_t source = resolve(y.b);
            if (source != t) {
                beforeDefinition(t);
                IRInst m = {};
                m.op = (uint16_t)(op == IROp::box_f64 ? IROp::mov_f64 :
                                  kind[y.a] == KN_F64 ? IROp::i32_to_f64 : IROp::mov_i32);
                m.a = t; m.b = source;
                m.c = IR_NO_REG; m.k = IR_NO_REG; m.label = IR_NO_LABEL;
                m.callee = m.thisreg = IR_NO_REG;
                put(m);
            }
            noteInitialize(y.a);
            return;
        }
        break;
    case IROp::ld_uninit:
        if (isVariable(y.a)) {
            uint32_t t = tv[y.a];
            beforeDefinition(t);
            flush();
            g.emit(kind[y.a] == KN_I32 ? IROp::ld_uninit_i32 : IROp::ld_uninit_f64, t);
            initializeKnown[y.a] = 0;
            return;
        }
        break;
    case IROp::chkinit_any:
        if (isVariable(y.a)) {
            if (!initializeKnown[y.a]) {
                flush();
                g.emitImm(kind[y.a] == KN_I32 ? IROp::chkinit_i32 : IROp::chkinit_f64,
                           tv[y.a], IR_NO_REG, y.imm);
                noteInitialize(y.a);
            }
            return;
        }
        break;
    case IROp::mov_any:
    case IROp::take_any:
        if (isVariable(y.b)) {
            flush();
            g.emit(kind[y.b] == KN_I32 ? IROp::box_i32 : IROp::box_f64, y.a, tv[y.b]);
            return;
        }
        break;
    default:
        break;
    }

    /* generic: typed reads follow the aliases, reads of a typed variable are boxed */
    uint32_t argbuf[64];
    uint32_t *arguments = NULL;
    uint32_t *opr[3] = { &y.a, &y.b, &y.c };
    const Operand *od[3] = { &oi.a, &oi.b, &oi.c };
    if (!call) {
        for (int i = 0; i < 3; i++) {
            uint32_t r = *opr[i];
            if (!od[i]->present() || r == IR_NO_REG)
                continue;
            if (od[i]->role != OperandRole::use && od[i]->role != OperandRole::take)
                continue;
            if (isNumberTyped(r)) {
                *opr[i] = resolve(r);
            } else if (isVariable(r)) {
                uint32_t temporary = fresh(IRType::any);
                if (temporary == IR_NO_REG)
                    return;
                flush();
                g.emit(kind[r] == KN_I32 ? IROp::box_i32 : IROp::box_f64, temporary, tv[r]);
                *opr[i] = temporary;
            }
        }
    } else {
        if (y.argumentCount > 64) {
            gaveUp = true;
            return;
        }
        arguments = argbuf;
        for (uint32_t k = 0; k < y.argumentCount; k++)
            arguments[k] = f->arguments[y.argumentsOff + k];
        uint32_t *registers[3] = { &y.callee, &y.thisreg, NULL };
        for (int i = 0; i < 2; i++) {
            uint32_t r = *registers[i];
            if (r != IR_NO_REG && isVariable(r)) {
                uint32_t temporary = fresh(IRType::any);
                if (temporary == IR_NO_REG)
                    return;
                flush();
                g.emit(kind[r] == KN_I32 ? IROp::box_i32 : IROp::box_f64, temporary, tv[r]);
                *registers[i] = temporary;
            }
        }
        for (uint32_t k = 0; k < y.argumentCount; k++) {
            uint32_t r = arguments[k];
            if (isVariable(r)) {
                uint32_t temporary = fresh(IRType::any);
                if (temporary == IR_NO_REG)
                    return;
                flush();
                g.emit(kind[r] == KN_I32 ? IROp::box_i32 : IROp::box_f64, temporary, tv[r]);
                arguments[k] = temporary;
            }
        }
    }
    if (call) {
        flush();
        emitCopy(y, arguments);
    } else {
        put(y);
    }
}

bool Lo::run()
{
    uint32_t ninsts = f->ninsts;
    uint32_t *labHead = allocateArray<uint32_t>(f, (size_t)ninsts + 1);
    uint32_t *labNext = allocateArray<uint32_t>(f, f->nlabels);
    if (!labHead || !labNext) {
        free_array(f, labHead);
        free_array(f, labNext);
        return false;
    }
    for (uint32_t i = 0; i <= ninsts; i++)
        labHead[i] = IR_NO_LABEL;
    for (uint32_t l = 0; l < f->nlabels; l++) {
        int64_t position = f->labelPosition[l];
        if (position >= 0 && (uint64_t)position <= ninsts) {
            labNext[l] = labHead[position];
            labHead[position] = l;
        }
    }
    entryEnd = ninsts;
    for (uint32_t i = 1; i < ninsts; i++) {
        if (labHead[i] != IR_NO_LABEL ||
            (op_info(f->instructions[i - 1].op).flags & (RF_TERM | RF_BRANCH))) {
            entryEnd = i;
            break;
        }
    }
    scan();
    bool any = false;
    for (uint32_t r = 0; r < in->nfixed; r++) {
        if (!stable(r) || bad[r] || (kind[r] == KN_F64 && needI32[r])) {
            kind[r] = KN_NONE;
            continue;
        }
        if (r < in->parameterCount) {
            uint16_t fo = firstOperation[r];
            uint8_t t = fo == (uint16_t)IROp::unbox_i32 ? KN_I32 :
                        fo == (uint16_t)IROp::unbox_f64 ? KN_F64 : KN_NONE;
            if (firstReference[r] == IR_NO_REG || firstReference[r] >= entryEnd || t == KN_NONE ||
                (kind[r] != KN_NONE && kind[r] != t) || (t == KN_F64 && needI32[r])) {
                kind[r] = KN_NONE;
                continue;
            }
            kind[r] = t;
        }
        if (kind[r] != KN_NONE)
            any = true;
    }
    if (!any) {
        free_array(f, labHead);
        free_array(f, labNext);
        return true;
    }
    g.initialize(f->al);
    inited = true;
    for (uint32_t r = 0; r < n0; r++) {
        IRType t = f->registerTypes[r];
        if (r < in->nfixed && kind[r] != KN_NONE && r >= in->parameterCount)
            t = typeOfKind(kind[r]);
        g.newRegister(t);
    }
    for (uint32_t r = 0; r < in->nfixed; r++) {
        tv[r] = r;
        if (kind[r] != KN_NONE && r < in->parameterCount)
            tv[r] = g.newRegister(typeOfKind(kind[r]));
    }
    for (uint32_t k = 0; k < f->nconsts; k++)
        g.add_const(f->consts[k].kind, f->consts[k].payload);
    for (uint32_t l = 0; l < f->nlabels; l++)
        g.newLabel();
    for (current = 0; current < ninsts && g.ok() && !gaveUp; current++) {
        bool leader = labHead[current] != IR_NO_LABEL ||
            (current > 0 && (op_info(f->instructions[current - 1].op).flags & (RF_TERM | RF_BRANCH)));
        if (leader) {
            flush();
            forgetAliases();
        }
        for (uint32_t l = labHead[current]; l != IR_NO_LABEL; l = labNext[l])
            g.bind(l);
        step(f->instructions[current]);
    }
    flush();
    for (uint32_t l = labHead[ninsts]; l != IR_NO_LABEL && g.ok(); l = labNext[l])
        g.bind(l);
    free_array(f, labHead);
    free_array(f, labNext);
    return true;
}

} // namespace

bool irTypeLocals(IRFunc *f, const TypeInput &in, TypeStats *stats)
{
    TypeStats local;
    if (!stats)
        stats = &local;
    memset(stats, 0, sizeof(*stats));
    if (!f->ok() || f->ninsts == 0 || f->registerCount == 0 || in.nfixed == 0 || in.nfixed > f->registerCount)
        return true;
    bool anyTyped = false;
    for (uint32_t i = 0; i < f->ninsts && !anyTyped; i++) {
        IROp op = (IROp)f->instructions[i].op;
        anyTyped = op == IROp::box_i32 || op == IROp::box_f64 ||
                    op == IROp::unbox_i32 || op == IROp::unbox_f64;
    }
    if (!anyTyped)
        return true;

    Lo w = {};
    w.f = f;
    w.in = &in;
    w.st = stats;
    w.n0 = f->registerCount;
    uint32_t room = w.n0 < 60000 ? 60000 - w.n0 : 0;
    w.extra = f->ninsts * 2 + 16;
    if (w.extra > room)
        w.extra = room;
    uint32_t nf = in.nfixed;
    w.kind = allocateArray<uint8_t>(f, nf);
    w.bad = allocateArray<uint8_t>(f, nf);
    w.needI32 = allocateArray<uint8_t>(f, nf);
    w.firstReference = allocateArray<uint32_t>(f, nf);
    w.firstOperation = allocateArray<uint16_t>(f, nf);
    w.tv = allocateArray<uint32_t>(f, nf);
    w.lastuse = allocateArray<uint32_t>(f, w.n0);
    w.alias = allocateArray<uint32_t>(f, w.n0);
    w.act = allocateArray<uint32_t>(f, (size_t)w.extra + w.n0 + 32);
    w.initializeKnown = allocateArray<uint8_t>(f, nf);
    w.ikList = allocateArray<uint32_t>(f, (size_t)nf + 1);
    bool ok = w.kind && w.bad && w.needI32 && w.firstReference && w.firstOperation && w.tv &&
              w.lastuse && w.alias && w.act && w.initializeKnown && w.ikList;
    if (ok) {
        for (uint32_t r = 0; r < w.n0; r++)
            w.alias[r] = IR_NO_REG;
        ok = w.run();
    }
    bool built = ok && w.inited && w.g.ok() && !w.gaveUp;
    if (built) {
        f->destroy();
        *f = w.g;
    } else {
        if (w.inited)
            w.g.destroy();
        stats->unchanged = true;
    }
    free_array(f, w.kind);
    free_array(f, w.bad);
    free_array(f, w.needI32);
    free_array(f, w.firstReference);
    free_array(f, w.firstOperation);
    free_array(f, w.tv);
    free_array(f, w.lastuse);
    free_array(f, w.alias);
    free_array(f, w.act);
    free_array(f, w.initializeKnown);
    free_array(f, w.ikList);
    return ok;
}
