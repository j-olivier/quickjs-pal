#include "compiler/regtype.h"
#include "compiler/stack2reg.h"
#include <string.h>

namespace {

enum : uint8_t { KN_NONE, KN_I32, KN_F64 };

template <typename T>
T *alloc_array(IRFunc *f, size_t n)
{
    if (n == 0)
        n = 1;
    if (n > ((size_t)1 << 30) / sizeof(T))
        return NULL;
    T *p = (T *)f->al.realloc_fn(f->al.opaque, NULL, n * sizeof(T));
    if (p)
        memset(p, 0, n * sizeof(T));
    return p;
}

void free_array(IRFunc *f, void *p)
{
    if (p)
        f->al.realloc_fn(f->al.opaque, p, 0);
}

struct Fw {
    IRFunc *f;
    IRFunc g;
    const TypeInput *in;
    TypeStats *st;
    uint32_t n0;        /* registers of the original function */
    uint32_t extra;     /* most fresh registers the pass may add */
    uint32_t nfresh;
    bool gave_up;
    bool nr;            /* no renaming: typed registers are variables (second run) */

    uint8_t *known;     /* per original register: KN_* */
    uint32_t *shadow;   /* typed register holding the value, or IR_NO_REG (see cval) */
    int32_t *cval;      /* constant value while shadow is IR_NO_REG */
    uint32_t *rename;   /* original typed register -> fresh register */
    uint32_t *rename_blk;
    uint32_t blk;
    uint32_t *dirty;
    uint32_t ndirty;
    uint16_t *uses;     /* per original register: number of reads */
    struct { bool valid; RegOp op; uint32_t d, ta, tb; bool f64; } pc;
    static const uint32_t DIRTY_MAX = 256;

    bool stable(uint32_t r) const
    {
        return !(r < in->nfixed && in->captured && in->captured[r]);
    }

    bool is_num_typed(uint32_t r) const
    {
        if (r >= n0)
            return false;
        RegType t = f->reg_types[r];
        return t == RegType::i32 || t == RegType::f64;
    }

    void reset_block()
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

    void record(uint32_t r, uint8_t k, uint32_t sh, int32_t cv)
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
        shadow[r] = sh;
        cval[r] = cv;
    }

    uint32_t fresh(RegType t)
    {
        if (nfresh >= extra) {
            gave_up = true;
            return IR_NO_REG;
        }
        uint32_t r = g.new_reg(t);
        if (r == IR_NO_REG)
            gave_up = true;
        nfresh++;
        return r;
    }

    /* a typed register is about to be written: values remembered in it are stale */
    void invalidate_shadow(uint32_t r)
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
    uint32_t shadow_of(uint32_t r)
    {
        if (shadow[r] == IR_NO_REG) {
            uint32_t nu = fresh(RegType::i32);
            if (nu == IR_NO_REG)
                return IR_NO_REG;
            g.emit_imm(RegOp::ldi_i32, nu, IR_NO_REG, cval[r]);
            shadow[r] = nu;
        }
        return shadow[r];
    }

    bool emit_copy(const IRInst &y)
    {
        RegOp op = (RegOp)y.op;
        switch (reg_op_info(y.op).cls) {
        case InstClass::RI: case InstClass::RRI:
            return g.emit_imm(op, y.a, y.b, y.imm);
        case InstClass::RK: case InstClass::RRK:
            return g.emit_k(op, y.a, y.b, y.k);
        case InstClass::J: case InstClass::RJ: case InstClass::RRJ:
            return g.emit_jump(op, y.a, y.b, y.label);
        case InstClass::CALL:
            return g.emit_call(op, y.a, y.callee, y.thisreg,
                               f->args ? &f->args[y.args_off] : NULL, y.argc, y.k);
        default:
            return g.emit(op, y.a, y.b, y.c);
        }
    }

    void flush_cmp()
    {
        if (pc.valid) {
            pc.valid = false;
            g.emit(pc.op, pc.d, pc.ta, pc.tb);
        }
    }

    /* typed register of r as f64 (an i32 is converted) */
    uint32_t as_f64(uint32_t r)
    {
        uint32_t sh = shadow_of(r);
        if (sh == IR_NO_REG || known[r] == KN_F64)
            return sh;
        uint32_t nu = fresh(RegType::f64);
        if (nu != IR_NO_REG)
            g.emit(RegOp::i32_to_f64, nu, sh);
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
    void use_declared(uint32_t r)
    {
        uint8_t d = declared(r);
        if (r >= n0 || known[r] != KN_NONE || d == KN_NONE)
            return;
        uint32_t nu = fresh(d == KN_I32 ? RegType::i32 : RegType::f64);
        if (nu == IR_NO_REG)
            return;
        g.emit(d == KN_I32 ? RegOp::unbox_i32 : RegOp::unbox_f64, nu, r);
        record(r, d, nu, 0);
    }

    /* typed arithmetic needs two numbers known by value flow or declaration,
       one of them an f64 */
    void use_declared_pair(const IRInst &y, bool need_f64)
    {
        uint8_t kb = known[y.b] != KN_NONE ? known[y.b] : declared(y.b);
        uint8_t kc = known[y.c] != KN_NONE ? known[y.c] : declared(y.c);
        if (kb == KN_NONE || kc == KN_NONE || (need_f64 && kb != KN_F64 && kc != KN_F64))
            return;
        use_declared(y.b);
        use_declared(y.c);
    }

    bool both_known(const IRInst &y) const
    {
        return y.b < n0 && y.c < n0 && known[y.b] != KN_NONE && known[y.c] != KN_NONE;
    }

    void step(const IRInst &x);
    bool run();
};

void Fw::step(const IRInst &x)
{
    IRInst y = x;
    RegOp op = (RegOp)y.op;
    const RegOpInfo &oi = reg_op_info(y.op);
    bool call = oi.cls == InstClass::CALL;
    uint32_t *opr[3] = { &y.a, &y.b, &y.c };
    const Operand *od[3] = { &oi.a, &oi.b, &oi.c };

    g.cur_src_pc = x.src_pc;

    if (!call && !nr) {
        /* typed reads go through the rename made by the defining instruction */
        for (int i = 0; i < 3; i++) {
            uint32_t r = *opr[i];
            if (!od[i]->present() || r == IR_NO_REG || !is_num_typed(r))
                continue;
            if (od[i]->role != OperandRole::use && od[i]->role != OperandRole::take)
                continue;
            if (rename_blk[r] != blk) {
                gave_up = true;
                return;
            }
            *opr[i] = rename[r];
        }
    }

    switch (op) {
    case RegOp::unbox_i32:
    case RegOp::unbox_f64: {
        uint8_t want = op == RegOp::unbox_i32 ? KN_I32 : KN_F64;
        uint32_t src = y.b, alias;
        if (nr) {
            if (known[src] == want) {
                uint32_t sh = shadow_of(src);
                if (sh == IR_NO_REG)
                    return;
                if (sh != y.a) {
                    invalidate_shadow(y.a);
                    g.emit(op == RegOp::unbox_i32 ? RegOp::mov_i32 : RegOp::mov_f64, y.a, sh);
                }
                st->folded++;
            } else if (want == KN_F64 && known[src] == KN_I32) {
                uint32_t sh = shadow_of(src);
                if (sh == IR_NO_REG)
                    return;
                invalidate_shadow(y.a);
                g.emit(RegOp::i32_to_f64, y.a, sh);
                st->folded++;
            } else {
                invalidate_shadow(y.a);
                g.emit(op, y.a, src);
                record(src, want, y.a, 0);
            }
            return;
        }
        if (known[src] == want) {
            alias = shadow_of(src);
            st->folded++;
        } else if (want == KN_F64 && known[src] == KN_I32) {
            uint32_t sh = shadow_of(src);
            alias = fresh(RegType::f64);
            if (sh == IR_NO_REG || alias == IR_NO_REG)
                return;
            g.emit(RegOp::i32_to_f64, alias, sh);
            record(src, KN_F64, alias, 0);
            st->folded++;
        } else {
            alias = fresh(want == KN_I32 ? RegType::i32 : RegType::f64);
            if (alias == IR_NO_REG)
                return;
            g.emit(op, alias, src);
            record(src, want, alias, 0);
        }
        if (alias == IR_NO_REG)
            return;
        rename[y.a] = alias;
        rename_blk[y.a] = blk;
        return;
    }
    case RegOp::box_i32:
    case RegOp::box_f64:
        emit_copy(y);
        kill(y.a);
        record(y.a, op == RegOp::box_i32 ? KN_I32 : KN_F64, y.b, 0);
        return;
    case RegOp::mov_any:
    case RegOp::take_any: {
        if (y.a != y.b && y.a < n0 && y.b < n0 && known[y.b] != KN_NONE && stable(y.a)) {
            uint8_t kn = known[y.b];
            uint32_t sh = shadow_of(y.b);
            if (sh == IR_NO_REG)
                return;
            g.emit(kn == KN_I32 ? RegOp::box_i32 : RegOp::box_f64, y.a, sh);
            kill(y.a);
            record(y.a, kn, sh, 0);
            if (op == RegOp::take_any)
                kill(y.b);
            st->boxed++;
            return;
        }
        emit_copy(y);
        kill(y.a);
        if (op == RegOp::take_any)
            kill(y.b);
        return;
    }
    case RegOp::ldk_any: {
        emit_copy(y);
        kill(y.a);
        uint64_t p = f->consts[y.k].payload;
        if ((uint32_t)(p >> 32) == S2R_VAL_INT)
            record(y.a, KN_I32, IR_NO_REG, (int32_t)(uint32_t)p);
        else if ((uint32_t)(p >> 32) == S2R_VAL_CPOOL && in->cpool_f64 && (uint32_t)p < in->ncpool &&
                 in->cpool_f64[(uint32_t)p] && stable(y.a)) {
            /* a float64 constant: a typed copy is loaded once */
            uint32_t nu = fresh(RegType::f64);
            if (nu == IR_NO_REG)
                return;
            g.emit(RegOp::unbox_f64, nu, y.a);
            record(y.a, KN_F64, nu, 0);
        }
        return;
    }
    case RegOp::add_any: case RegOp::sub_any: case RegOp::mul_any: case RegOp::div_any: {
        if (y.b < n0 && y.c < n0)
            use_declared_pair(y, true);
        if (!both_known(y) || (known[y.b] != KN_F64 && known[y.c] != KN_F64))
            break;
        RegOp fo = op == RegOp::add_any ? RegOp::add_f64 : op == RegOp::sub_any ? RegOp::sub_f64 :
                   op == RegOp::mul_any ? RegOp::mul_f64 : RegOp::div_f64;
        uint32_t ta = as_f64(y.b), tb = as_f64(y.c), t = fresh(RegType::f64);
        if (ta == IR_NO_REG || tb == IR_NO_REG || t == IR_NO_REG)
            return;
        g.emit(fo, t, ta, tb);
        kill(y.a);
        g.emit(RegOp::box_f64, y.a, t);
        record(y.a, KN_F64, t, 0);
        st->folded++;
        return;
    }
    case RegOp::lt_any: case RegOp::le_any: case RegOp::gt_any: case RegOp::ge_any: {
        if (y.b < n0 && y.c < n0)
            use_declared_pair(y, false);
        if (!both_known(y))
            break;
        bool f64 = known[y.b] == KN_F64 || known[y.c] == KN_F64;
        uint32_t ta = f64 ? as_f64(y.b) : shadow_of(y.b);
        uint32_t tb = f64 ? as_f64(y.c) : shadow_of(y.c);
        if (ta == IR_NO_REG || tb == IR_NO_REG)
            return;
        int k = op == RegOp::lt_any ? 0 : op == RegOp::le_any ? 1 : op == RegOp::gt_any ? 2 : 3;
        static const RegOp ci[4] = { RegOp::lt_i32, RegOp::le_i32, RegOp::gt_i32, RegOp::ge_i32 };
        static const RegOp cf[4] = { RegOp::lt_f64, RegOp::le_f64, RegOp::gt_f64, RegOp::ge_f64 };
        kill(y.a);
        pc.valid = true;
        pc.op = f64 ? cf[k] : ci[k];
        pc.d = y.a;
        pc.ta = ta;
        pc.tb = tb;
        pc.f64 = f64;
        st->folded++;
        return;
    }
    case RegOp::jfalse_boolean: case RegOp::jtrue_boolean: {
        if (!pc.valid || pc.d != y.a || y.a >= n0 || uses[y.a] != 1) {
            flush_cmp();
            break;
        }
        pc.valid = false;
        int k = 0;
        switch (pc.op) {
        case RegOp::lt_i32: case RegOp::lt_f64: k = 0; break;
        case RegOp::le_i32: case RegOp::le_f64: k = 1; break;
        case RegOp::gt_i32: case RegOp::gt_f64: k = 2; break;
        default: k = 3; break;
        }
        bool when_true = op == RegOp::jtrue_boolean;
        RegOp jo;
        if (pc.f64) {
            static const RegOp jt[4] = { RegOp::jlt_f64, RegOp::jle_f64, RegOp::jgt_f64, RegOp::jge_f64 };
            static const RegOp jf[4] = { RegOp::jnlt_f64, RegOp::jnle_f64, RegOp::jngt_f64, RegOp::jnge_f64 };
            jo = when_true ? jt[k] : jf[k];
        } else {
            static const RegOp jt[4] = { RegOp::jlt_i32, RegOp::jle_i32, RegOp::jgt_i32, RegOp::jge_i32 };
            static const RegOp jf[4] = { RegOp::jge_i32, RegOp::jgt_i32, RegOp::jle_i32, RegOp::jlt_i32 };
            jo = when_true ? jt[k] : jf[k];
        }
        g.emit_jump(jo, pc.ta, pc.tb, y.label);
        st->folded++;
        return;
    }
    case RegOp::tonum_any: case RegOp::inc_any: case RegOp::dec_any: {
        if (y.b >= n0 || known[y.b] != KN_I32)
            break;
        uint32_t sh = shadow_of(y.b);
        if (sh == IR_NO_REG)
            return;
        uint32_t t = sh;
        if (op != RegOp::tonum_any) {
            t = fresh(RegType::i32);
            if (t == IR_NO_REG)
                return;
            g.emit(op == RegOp::inc_any ? RegOp::inc_i32 : RegOp::dec_i32, t, sh);
        }
        kill(y.a);
        g.emit(RegOp::box_i32, y.a, t);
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
            if (is_num_typed(r)) {
                if (nr) {
                    invalidate_shadow(r);
                    continue;
                }
                uint32_t nu = fresh(f->reg_types[r]);
                if (nu == IR_NO_REG)
                    return;
                rename[r] = nu;
                rename_blk[r] = blk;
                *opr[i] = nu;
            } else {
                kill(r);
            }
        }
    } else if (y.a != IR_NO_REG) {
        kill(y.a);
    }
    emit_copy(y);
}

bool Fw::run()
{
    uint32_t ninsts = f->ninsts;
    uint32_t *lab_head = alloc_array<uint32_t>(f, (size_t)ninsts + 1);
    uint32_t *lab_next = alloc_array<uint32_t>(f, f->nlabels);
    bool ok = lab_head && lab_next;
    if (ok) {
        for (uint32_t i = 0; i <= ninsts; i++)
            lab_head[i] = IR_NO_LABEL;
        for (uint32_t l = 0; l < f->nlabels; l++) {
            int64_t pos = f->label_pos[l];
            if (pos >= 0 && (uint64_t)pos <= ninsts) {
                lab_next[l] = lab_head[pos];
                lab_head[pos] = l;
            }
        }
        for (uint32_t r = 0; r < n0; r++)
            g.new_reg(f->reg_types[r]);
        for (uint32_t k = 0; k < f->nconsts; k++)
            g.add_const(f->consts[k].kind, f->consts[k].payload);
        for (uint32_t l = 0; l < f->nlabels; l++)
            g.new_label();
        blk = 1;
        for (uint32_t i = 0; i < ninsts && g.ok() && !gave_up; i++) {
            bool leader = lab_head[i] != IR_NO_LABEL ||
                (i > 0 && (reg_op_info(f->insts[i - 1].op).flags & (RF_TERM | RF_BRANCH)));
            if (pc.valid) {
                const IRInst &nx = f->insts[i];
                bool cand = !leader && (nx.op == (uint16_t)RegOp::jfalse_boolean ||
                                        nx.op == (uint16_t)RegOp::jtrue_boolean) && nx.a == pc.d;
                if (!cand)
                    flush_cmp();
            }
            if (leader)
                reset_block();
            for (uint32_t l = lab_head[i]; l != IR_NO_LABEL; l = lab_next[l])
                g.bind(l);
            step(f->insts[i]);
        }
        flush_cmp();
        for (uint32_t l = lab_head[ninsts]; l != IR_NO_LABEL && g.ok(); l = lab_next[l])
            g.bind(l);
    }
    free_array(f, lab_head);
    free_array(f, lab_next);
    return ok;
}

} // namespace

bool ir_forward_types(IRFunc *f, const TypeInput &in, TypeStats *stats)
{
    TypeStats local;
    if (!stats)
        stats = &local;
    memset(stats, 0, sizeof(*stats));
    if (!f->ok() || f->ninsts == 0 || f->nregs == 0)
        return true;

    /* nothing to do without a typed operation */
    bool any_typed = false;
    for (uint32_t i = 0; i < f->ninsts && !any_typed; i++) {
        RegOp op = (RegOp)f->insts[i].op;
        any_typed = op == RegOp::unbox_i32 || op == RegOp::unbox_f64;
    }
    if (!any_typed)
        return true;

    Fw w = {};
    w.f = f;
    w.nr = in.typed_locals;
    w.in = &in;
    w.st = stats;
    w.n0 = f->nregs;
    uint32_t room = IR_MAX_REGS > w.n0 ? IR_MAX_REGS - w.n0 : 0;
    if (room > 60000 - (w.n0 < 60000 ? w.n0 : 60000))
        room = 60000 - (w.n0 < 60000 ? w.n0 : 60000);
    w.extra = f->ninsts * 2 + 16;
    if (w.extra > room)
        w.extra = room;
    w.known = alloc_array<uint8_t>(f, w.n0);
    w.shadow = alloc_array<uint32_t>(f, w.n0);
    w.cval = alloc_array<int32_t>(f, w.n0);
    w.rename = alloc_array<uint32_t>(f, w.n0);
    w.rename_blk = alloc_array<uint32_t>(f, w.n0);
    w.dirty = alloc_array<uint32_t>(f, Fw::DIRTY_MAX + 1);
    w.uses = alloc_array<uint16_t>(f, w.n0);
    if (w.uses) {
        for (uint32_t i = 0; i < f->ninsts; i++) {
            const IRInst &q = f->insts[i];
            const RegOpInfo &qi = reg_op_info(q.op);
            if (qi.cls == InstClass::CALL) {
                if (q.callee < w.n0 && w.uses[q.callee] < 65535) w.uses[q.callee]++;
                if (q.thisreg < w.n0 && w.uses[q.thisreg] < 65535) w.uses[q.thisreg]++;
                for (uint32_t k = 0; k < q.argc && f->args; k++) {
                    uint32_t r = f->args[q.args_off + k];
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
    bool ok = w.known && w.shadow && w.cval && w.rename && w.rename_blk && w.dirty && w.uses;
    bool built = false, inited = false;
    if (ok) {
        w.g.init(f->al);
        inited = true;
        ok = w.run();
        built = ok && w.g.ok() && !w.gave_up;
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
    free_array(f, w.rename_blk);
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
    bool gave_up;

    uint8_t *kind;        /* per fixed register: KN_* of its typed form, 0 = not typed */
    uint8_t *bad;
    uint8_t *need_i32;
    uint32_t *first_ref;  /* first instruction that mentions the register */
    uint16_t *first_op;
    uint32_t *tv;         /* typed register used for the variable */
    uint32_t *lastuse;    /* per register: last instruction that reads it */
    uint32_t *alias;      /* fresh typed register -> register holding the same value */
    uint32_t *act;        /* aliases to forget at the next block boundary */
    uint32_t nact;
    uint8_t *init_known;  /* per fixed register: the TDZ check already passed in this block */
    uint32_t *ik_list;
    uint32_t nik;
    uint32_t entry_end;
    uint32_t cur;         /* input instruction being processed */
    bool inited;

    bool pend_valid;
    IRInst pend;

    bool stable(uint32_t r) const
    {
        return !(r < in->nfixed && in->captured && in->captured[r]);
    }

    bool is_num_typed(uint32_t r) const
    {
        if (r >= n0)
            return false;
        RegType t = f->reg_types[r];
        return t == RegType::i32 || t == RegType::f64;
    }

    bool is_var(uint32_t r) const { return r < in->nfixed && kind[r] != KN_NONE; }

    uint32_t fresh(RegType t)
    {
        if (nfresh >= extra) {
            gave_up = true;
            return IR_NO_REG;
        }
        uint32_t r = g.new_reg(t);
        if (r == IR_NO_REG)
            gave_up = true;
        nfresh++;
        return r;
    }

    RegType type_of_kind(uint8_t k) const
    {
        return k == KN_I32 ? RegType::i32 : RegType::f64;
    }

    bool emit_copy(const IRInst &y, const uint32_t *args)
    {
        RegOp op = (RegOp)y.op;
        switch (reg_op_info(y.op).cls) {
        case InstClass::RI: case InstClass::RRI:
            return g.emit_imm(op, y.a, y.b, y.imm);
        case InstClass::RK: case InstClass::RRK:
            return g.emit_k(op, y.a, y.b, y.k);
        case InstClass::J: case InstClass::RJ: case InstClass::RRJ:
            return g.emit_jump(op, y.a, y.b, y.label);
        case InstClass::CALL:
            return g.emit_call(op, y.a, y.callee, y.thisreg, args, y.argc, y.k);
        default:
            return g.emit(op, y.a, y.b, y.c);
        }
    }

    void flush()
    {
        if (pend_valid) {
            pend_valid = false;
            emit_copy(pend, NULL);
        }
    }

    static bool is_typed_mov(uint16_t op)
    {
        return op == (uint16_t)RegOp::mov_i32 || op == (uint16_t)RegOp::mov_f64;
    }

    /* A typed operation whose result feeds only a move into a variable writes
       the variable directly. */
    static bool fusable(const IRInst &y)
    {
        const RegOpInfo &oi = reg_op_info(y.op);
        if (oi.cls == InstClass::CALL || oi.cls == InstClass::J ||
            oi.cls == InstClass::RJ || oi.cls == InstClass::RRJ)
            return false;
        if (oi.flags & (RF_TERM | RF_BRANCH | RF_SIDE))
            return false;
        return oi.a.present() && oi.a.role == OperandRole::def;
    }

    void put(const IRInst &y)
    {
        if (pend_valid) {
            if (is_typed_mov(y.op) && y.b == pend.a && y.b < n0 && lastuse[y.b] == cur &&
                y.a != IR_NO_REG) {
                pend.a = y.a;
                flush();
                return;
            }
            flush();
        }
        if (fusable(y) && !is_typed_mov(y.op) && is_fresh_typed(y.a)) {
            pend = y;
            pend_valid = true;
            return;
        }
        emit_copy(y, NULL);
    }

    bool is_fresh_typed(uint32_t r) const
    {
        return r < n0 && r >= in->nfixed && is_num_typed(r);
    }

    void forget_aliases()
    {
        for (uint32_t i = 0; i < nact; i++)
            alias[act[i]] = IR_NO_REG;
        nact = 0;
        for (uint32_t i = 0; i < nik; i++)
            init_known[ik_list[i]] = 0;
        nik = 0;
    }

    uint32_t resolve(uint32_t r) const
    {
        return r < n0 && alias[r] != IR_NO_REG ? alias[r] : r;
    }

    void add_alias(uint32_t u, uint32_t target)
    {
        if (nact >= extra + 16) {
            gave_up = true;
            return;
        }
        alias[u] = target;
        act[nact++] = u;
    }

    /* the variable register `t` is about to be written */
    void before_def(uint32_t t)
    {
        bool any = false;
        for (uint32_t i = 0; i < nact; i++) {
            uint32_t u = act[i];
            if (alias[u] == t && lastuse[u] != IR_NO_REG && lastuse[u] > cur) {
                if (!any) {
                    flush();
                    any = true;
                }
                g.emit(g.reg_types[t] == RegType::i32 ? RegOp::mov_i32 : RegOp::mov_f64, u, t);
                alias[u] = IR_NO_REG;
            }
        }
    }

    bool has_alias_to(uint32_t t) const
    {
        for (uint32_t i = 0; i < nact; i++)
            if (alias[act[i]] == t && lastuse[act[i]] != IR_NO_REG && lastuse[act[i]] > cur)
                return true;
        return false;
    }

    void note_init(uint32_t v)
    {
        if (!init_known[v] && nik < n0) {
            init_known[v] = 1;
            ik_list[nik++] = v;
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
        first_ref[r] = IR_NO_REG;
    for (uint32_t r = 0; r < n0; r++)
        lastuse[r] = IR_NO_REG;
    for (uint32_t i = 0; i < ninsts; i++) {
        const IRInst &x = f->insts[i];
        const RegOpInfo &oi = reg_op_info(x.op);
        RegOp op = (RegOp)x.op;
        auto visit = [&](uint32_t r, OperandRole role, bool is_call_dst) {
            if (r == IR_NO_REG || r >= n0)
                return;
            if (role == OperandRole::use || role == OperandRole::take)
                lastuse[r] = i;
            if (r >= in->nfixed || !stable(r))
                return;
            if (first_ref[r] == IR_NO_REG) {
                first_ref[r] = i;
                first_op[r] = x.op;
            }
            if (role == OperandRole::def) {
                if (is_call_dst) {
                    bad[r] = 1;
                } else if (op == RegOp::box_i32 || op == RegOp::box_f64) {
                    uint8_t k = op == RegOp::box_i32 ? KN_I32 : KN_F64;
                    /* integers and doubles written to one variable: it is an f64 */
                    if (kind[r] != KN_NONE && kind[r] != k)
                        kind[r] = KN_F64;
                    else
                        kind[r] = k;
                } else if (op != RegOp::ld_uninit) {
                    bad[r] = 1;
                }
            } else if (op == RegOp::unbox_i32) {
                need_i32[r] = 1;
            }
        };
        if (oi.cls == InstClass::CALL) {
            visit(x.a, OperandRole::def, true);
            visit(x.callee, OperandRole::use, false);
            visit(x.thisreg, OperandRole::use, false);
            for (uint32_t k = 0; k < x.argc; k++)
                visit(f->args[x.args_off + k], OperandRole::use, false);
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
    RegOp op = (RegOp)y.op;
    const RegOpInfo &oi = reg_op_info(y.op);
    bool call = oi.cls == InstClass::CALL;

    g.cur_src_pc = x.src_pc;

    switch (op) {
    case RegOp::unbox_i32:
    case RegOp::unbox_f64:
        if (is_var(y.b)) {
            uint8_t want = op == RegOp::unbox_i32 ? KN_I32 : KN_F64;
            uint32_t t = tv[y.b];
            if (y.b < in->nargs && cur == first_ref[y.b]) {
                /* the entry check of an argument: the typed copy is its result */
                flush();
                g.emit(op, t, y.b);
                add_alias(y.a, t);
            } else if (kind[y.b] == want) {
                add_alias(y.a, t);
            } else {
                /* an i32 variable read as f64 */
                uint32_t nu = fresh(RegType::f64);
                if (nu == IR_NO_REG)
                    return;
                flush();
                g.emit(RegOp::i32_to_f64, nu, t);
                add_alias(y.a, nu);
            }
            return;
        }
        break;
    case RegOp::box_i32:
    case RegOp::box_f64:
        if (is_var(y.a)) {
            uint32_t t = tv[y.a];
            uint32_t src = resolve(y.b);
            if (src != t) {
                before_def(t);
                IRInst m = {};
                m.op = (uint16_t)(op == RegOp::box_f64 ? RegOp::mov_f64 :
                                  kind[y.a] == KN_F64 ? RegOp::i32_to_f64 : RegOp::mov_i32);
                m.a = t; m.b = src;
                m.c = IR_NO_REG; m.k = IR_NO_REG; m.label = IR_NO_LABEL;
                m.callee = m.thisreg = IR_NO_REG;
                put(m);
            }
            note_init(y.a);
            return;
        }
        break;
    case RegOp::ld_uninit:
        if (is_var(y.a)) {
            uint32_t t = tv[y.a];
            before_def(t);
            flush();
            g.emit(kind[y.a] == KN_I32 ? RegOp::ld_uninit_i32 : RegOp::ld_uninit_f64, t);
            init_known[y.a] = 0;
            return;
        }
        break;
    case RegOp::chkinit_any:
        if (is_var(y.a)) {
            if (!init_known[y.a]) {
                flush();
                g.emit_imm(kind[y.a] == KN_I32 ? RegOp::chkinit_i32 : RegOp::chkinit_f64,
                           tv[y.a], IR_NO_REG, y.imm);
                note_init(y.a);
            }
            return;
        }
        break;
    case RegOp::mov_any:
    case RegOp::take_any:
        if (is_var(y.b)) {
            flush();
            g.emit(kind[y.b] == KN_I32 ? RegOp::box_i32 : RegOp::box_f64, y.a, tv[y.b]);
            return;
        }
        break;
    default:
        break;
    }

    /* generic: typed reads follow the aliases, reads of a typed variable are boxed */
    uint32_t argbuf[64];
    uint32_t *args = NULL;
    uint32_t *opr[3] = { &y.a, &y.b, &y.c };
    const Operand *od[3] = { &oi.a, &oi.b, &oi.c };
    if (!call) {
        for (int i = 0; i < 3; i++) {
            uint32_t r = *opr[i];
            if (!od[i]->present() || r == IR_NO_REG)
                continue;
            if (od[i]->role != OperandRole::use && od[i]->role != OperandRole::take)
                continue;
            if (is_num_typed(r)) {
                *opr[i] = resolve(r);
            } else if (is_var(r)) {
                uint32_t tmp = fresh(RegType::any);
                if (tmp == IR_NO_REG)
                    return;
                flush();
                g.emit(kind[r] == KN_I32 ? RegOp::box_i32 : RegOp::box_f64, tmp, tv[r]);
                *opr[i] = tmp;
            }
        }
    } else {
        if (y.argc > 64) {
            gave_up = true;
            return;
        }
        args = argbuf;
        for (uint32_t k = 0; k < y.argc; k++)
            args[k] = f->args[y.args_off + k];
        uint32_t *regs[3] = { &y.callee, &y.thisreg, NULL };
        for (int i = 0; i < 2; i++) {
            uint32_t r = *regs[i];
            if (r != IR_NO_REG && is_var(r)) {
                uint32_t tmp = fresh(RegType::any);
                if (tmp == IR_NO_REG)
                    return;
                flush();
                g.emit(kind[r] == KN_I32 ? RegOp::box_i32 : RegOp::box_f64, tmp, tv[r]);
                *regs[i] = tmp;
            }
        }
        for (uint32_t k = 0; k < y.argc; k++) {
            uint32_t r = args[k];
            if (is_var(r)) {
                uint32_t tmp = fresh(RegType::any);
                if (tmp == IR_NO_REG)
                    return;
                flush();
                g.emit(kind[r] == KN_I32 ? RegOp::box_i32 : RegOp::box_f64, tmp, tv[r]);
                args[k] = tmp;
            }
        }
    }
    if (call) {
        flush();
        emit_copy(y, args);
    } else {
        put(y);
    }
}

bool Lo::run()
{
    uint32_t ninsts = f->ninsts;
    uint32_t *lab_head = alloc_array<uint32_t>(f, (size_t)ninsts + 1);
    uint32_t *lab_next = alloc_array<uint32_t>(f, f->nlabels);
    if (!lab_head || !lab_next) {
        free_array(f, lab_head);
        free_array(f, lab_next);
        return false;
    }
    for (uint32_t i = 0; i <= ninsts; i++)
        lab_head[i] = IR_NO_LABEL;
    for (uint32_t l = 0; l < f->nlabels; l++) {
        int64_t pos = f->label_pos[l];
        if (pos >= 0 && (uint64_t)pos <= ninsts) {
            lab_next[l] = lab_head[pos];
            lab_head[pos] = l;
        }
    }
    entry_end = ninsts;
    for (uint32_t i = 1; i < ninsts; i++) {
        if (lab_head[i] != IR_NO_LABEL ||
            (reg_op_info(f->insts[i - 1].op).flags & (RF_TERM | RF_BRANCH))) {
            entry_end = i;
            break;
        }
    }
    scan();
    bool any = false;
    for (uint32_t r = 0; r < in->nfixed; r++) {
        if (!stable(r) || bad[r] || (kind[r] == KN_F64 && need_i32[r])) {
            kind[r] = KN_NONE;
            continue;
        }
        if (r < in->nargs) {
            uint16_t fo = first_op[r];
            uint8_t t = fo == (uint16_t)RegOp::unbox_i32 ? KN_I32 :
                        fo == (uint16_t)RegOp::unbox_f64 ? KN_F64 : KN_NONE;
            if (first_ref[r] == IR_NO_REG || first_ref[r] >= entry_end || t == KN_NONE ||
                (kind[r] != KN_NONE && kind[r] != t) || (t == KN_F64 && need_i32[r])) {
                kind[r] = KN_NONE;
                continue;
            }
            kind[r] = t;
        }
        if (kind[r] != KN_NONE)
            any = true;
    }
    if (!any) {
        free_array(f, lab_head);
        free_array(f, lab_next);
        return true;
    }
    g.init(f->al);
    inited = true;
    for (uint32_t r = 0; r < n0; r++) {
        RegType t = f->reg_types[r];
        if (r < in->nfixed && kind[r] != KN_NONE && r >= in->nargs)
            t = type_of_kind(kind[r]);
        g.new_reg(t);
    }
    for (uint32_t r = 0; r < in->nfixed; r++) {
        tv[r] = r;
        if (kind[r] != KN_NONE && r < in->nargs)
            tv[r] = g.new_reg(type_of_kind(kind[r]));
    }
    for (uint32_t k = 0; k < f->nconsts; k++)
        g.add_const(f->consts[k].kind, f->consts[k].payload);
    for (uint32_t l = 0; l < f->nlabels; l++)
        g.new_label();
    for (cur = 0; cur < ninsts && g.ok() && !gave_up; cur++) {
        bool leader = lab_head[cur] != IR_NO_LABEL ||
            (cur > 0 && (reg_op_info(f->insts[cur - 1].op).flags & (RF_TERM | RF_BRANCH)));
        if (leader) {
            flush();
            forget_aliases();
        }
        for (uint32_t l = lab_head[cur]; l != IR_NO_LABEL; l = lab_next[l])
            g.bind(l);
        step(f->insts[cur]);
    }
    flush();
    for (uint32_t l = lab_head[ninsts]; l != IR_NO_LABEL && g.ok(); l = lab_next[l])
        g.bind(l);
    free_array(f, lab_head);
    free_array(f, lab_next);
    return true;
}

} // namespace

bool ir_type_locals(IRFunc *f, const TypeInput &in, TypeStats *stats)
{
    TypeStats local;
    if (!stats)
        stats = &local;
    memset(stats, 0, sizeof(*stats));
    if (!f->ok() || f->ninsts == 0 || f->nregs == 0 || in.nfixed == 0 || in.nfixed > f->nregs)
        return true;
    bool any_typed = false;
    for (uint32_t i = 0; i < f->ninsts && !any_typed; i++) {
        RegOp op = (RegOp)f->insts[i].op;
        any_typed = op == RegOp::box_i32 || op == RegOp::box_f64 ||
                    op == RegOp::unbox_i32 || op == RegOp::unbox_f64;
    }
    if (!any_typed)
        return true;

    Lo w = {};
    w.f = f;
    w.in = &in;
    w.st = stats;
    w.n0 = f->nregs;
    uint32_t room = w.n0 < 60000 ? 60000 - w.n0 : 0;
    w.extra = f->ninsts * 2 + 16;
    if (w.extra > room)
        w.extra = room;
    uint32_t nf = in.nfixed;
    w.kind = alloc_array<uint8_t>(f, nf);
    w.bad = alloc_array<uint8_t>(f, nf);
    w.need_i32 = alloc_array<uint8_t>(f, nf);
    w.first_ref = alloc_array<uint32_t>(f, nf);
    w.first_op = alloc_array<uint16_t>(f, nf);
    w.tv = alloc_array<uint32_t>(f, nf);
    w.lastuse = alloc_array<uint32_t>(f, w.n0);
    w.alias = alloc_array<uint32_t>(f, w.n0);
    w.act = alloc_array<uint32_t>(f, (size_t)w.extra + w.n0 + 32);
    w.init_known = alloc_array<uint8_t>(f, nf);
    w.ik_list = alloc_array<uint32_t>(f, (size_t)nf + 1);
    bool ok = w.kind && w.bad && w.need_i32 && w.first_ref && w.first_op && w.tv &&
              w.lastuse && w.alias && w.act && w.init_known && w.ik_list;
    if (ok) {
        for (uint32_t r = 0; r < w.n0; r++)
            w.alias[r] = IR_NO_REG;
        ok = w.run();
    }
    bool built = ok && w.inited && w.g.ok() && !w.gave_up;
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
    free_array(f, w.need_i32);
    free_array(f, w.first_ref);
    free_array(f, w.first_op);
    free_array(f, w.tv);
    free_array(f, w.lastuse);
    free_array(f, w.alias);
    free_array(f, w.act);
    free_array(f, w.init_known);
    free_array(f, w.ik_list);
    return ok;
}
