#include "compiler/regopt.h"
#include <string.h>

namespace {

/* ---- operand access -------------------------------------------------- */

struct OperandRef {
    uint32_t *reg;
    OperandRole role;
};

/* Calls fn(OperandRef) for each register operand of the instruction. */
template <typename Fn>
void for_each_operand(IRFunc *f, IRInst *in, Fn fn)
{
    const RegOpInfo &oi = reg_op_info(in->op);
    if (oi.cls == InstClass::CALL) {
        if (in->a != IR_NO_REG)
            fn(OperandRef{&in->a, OperandRole::def});
        fn(OperandRef{&in->callee, OperandRole::use});
        if (reg_op_has_this(in->op) && in->thisreg != IR_NO_REG)
            fn(OperandRef{&in->thisreg, OperandRole::use});
        for (uint32_t i = 0; i < in->argc; i++)
            fn(OperandRef{&f->args[in->args_off + i], OperandRole::use});
        return;
    }
    if (oi.a.present() && in->a != IR_NO_REG)
        fn(OperandRef{&in->a, oi.a.role});
    if (oi.b.present() && in->b != IR_NO_REG)
        fn(OperandRef{&in->b, oi.b.role});
    if (oi.c.present() && in->c != IR_NO_REG)
        fn(OperandRef{&in->c, oi.c.role});
}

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

struct Opt {
    IRFunc *f;
    const OptInput *in;
    OptStats *stats;
    uint32_t *copy_of;      /* per register: the register it copies, or IR_NO_REG */
    uint32_t *dirty;        /* registers with a copy_of entry */
    uint32_t ndirty;
    uint8_t *is_target;     /* per instruction: a label is bound here */
    uint8_t *removed;       /* per instruction */

    static const uint32_t DIRTY_MAX = 64;

    bool stable(uint32_t r) const
    {
        return !(r < in->nfixed && in->captured && in->captured[r]);
    }

    void clear_map()
    {
        for (uint32_t i = 0; i < ndirty; i++)
            copy_of[dirty[i]] = IR_NO_REG;
        ndirty = 0;
    }

    /* r is written: it no longer copies anything, and nothing copies it */
    void kill(uint32_t r)
    {
        if (copy_of[r] != IR_NO_REG)
            copy_of[r] = IR_NO_REG;
        uint32_t j = 0;
        for (uint32_t i = 0; i < ndirty; i++) {
            uint32_t d = dirty[i];
            if (copy_of[d] == IR_NO_REG)
                continue;
            if (copy_of[d] == r) {
                copy_of[d] = IR_NO_REG;
                continue;
            }
            dirty[j++] = d;
        }
        ndirty = j;
    }

    void record(uint32_t dst, uint32_t src)
    {
        if (ndirty == DIRTY_MAX)
            clear_map();
        copy_of[dst] = src;
        dirty[ndirty++] = dst;
    }

    void propagate();
    bool remove_dead();
    void compact();
};

void Opt::propagate()
{
    IRFunc *fn = f;
    for (uint32_t i = 0; i < fn->ninsts; i++) {
        IRInst *in_ = &fn->insts[i];
        if (is_target[i])
            clear_map();

        /* reads */
        for_each_operand(fn, in_, [&](OperandRef o) {
            if (o.role == OperandRole::use && copy_of[*o.reg] != IR_NO_REG) {
                *o.reg = copy_of[*o.reg];
                stats->replaced++;
            }
        });
        /* a move out of a copy becomes a copy from the original */
        if (in_->op == (uint16_t)RegOp::take_any && copy_of[in_->b] != IR_NO_REG) {
            in_->op = (uint16_t)RegOp::mov_any;
            in_->b = copy_of[in_->b];
            stats->replaced++;
        }

        /* writes */
        for_each_operand(fn, in_, [&](OperandRef o) {
            if (o.role == OperandRole::def || o.role == OperandRole::take)
                kill(*o.reg);
        });

        if (in_->op == (uint16_t)RegOp::mov_any && in_->a != in_->b &&
            stable(in_->a) && stable(in_->b))
            record(in_->a, in_->b);

        if (reg_op_info(in_->op).flags & RF_TERM)
            clear_map();
    }
}

/* ---- liveness and dead copy removal ---------------------------------- */

struct Blocks {
    uint32_t n;
    uint32_t *start;    /* first instruction of each block, n + 1 entries */
    uint32_t *of_inst;  /* block of each instruction */
    uint32_t *succ0, *succ1; /* successor blocks or ~0 */
};

/* an instruction that only writes an any register with a plain value */
static bool is_pure_any_def(uint16_t op)
{
    switch ((RegOp)op) {
    case RegOp::mov_any: case RegOp::box_i32: case RegOp::box_f64:
    case RegOp::box_boolean: case RegOp::ld_undef: case RegOp::ld_null_any:
    case RegOp::ldk_any:
        return true;
    default:
        return false;
    }
}

bool Opt::remove_dead()
{
    IRFunc *fn = f;
    uint32_t ninsts = fn->ninsts, nregs = fn->nregs;
    uint32_t nb = 0;
    Blocks bl = {};
    uint64_t *live_in = NULL, *cur = NULL;
    bool ok = false;

    /* block leaders */
    for (uint32_t i = 0; i < ninsts; i++)
        if (i == 0 || is_target[i] ||
            (reg_op_info(fn->insts[i - 1].op).flags & (RF_TERM | RF_BRANCH)))
            nb++;
    uint32_t words = (nregs + 63) / 64;
    if ((uint64_t)nb * words > (1u << 22)) {
        stats->skipped_liveness = true;
        return true;
    }
    bl.start = alloc_array<uint32_t>(fn, (size_t)nb + 1);
    bl.of_inst = alloc_array<uint32_t>(fn, ninsts);
    bl.succ0 = alloc_array<uint32_t>(fn, nb);
    bl.succ1 = alloc_array<uint32_t>(fn, nb);
    live_in = alloc_array<uint64_t>(fn, (size_t)nb * words);
    cur = alloc_array<uint64_t>(fn, words);
    if (!bl.start || !bl.of_inst || !bl.succ0 || !bl.succ1 || !live_in || !cur)
        goto done;
    {
        uint32_t b = 0;
        for (uint32_t i = 0; i < ninsts; i++) {
            if (i == 0 || is_target[i] ||
                (reg_op_info(fn->insts[i - 1].op).flags & (RF_TERM | RF_BRANCH)))
                bl.start[b++] = i;
            bl.of_inst[i] = b - 1;
        }
        bl.start[nb] = ninsts;
        bl.n = nb;
        for (uint32_t b2 = 0; b2 < nb; b2++) {
            IRInst *last = &fn->insts[bl.start[b2 + 1] - 1];
            uint16_t flags = reg_op_info(last->op).flags;
            bl.succ0[b2] = bl.succ1[b2] = 0xffffffffu;
            if (flags & RF_BRANCH) {
                int64_t t = fn->label_pos[last->label];
                if (t >= 0 && (uint32_t)t < ninsts)
                    bl.succ0[b2] = bl.of_inst[t];
            }
            if (!(flags & RF_TERM) && b2 + 1 < nb)
                bl.succ1[b2] = b2 + 1;
        }
    }

    for (int round = 0; round < 8; round++) {
        /* fixpoint of live_in */
        bool changed = true;
        while (changed) {
            changed = false;
            for (uint32_t b2 = nb; b2-- > 0;) {
                memset(cur, 0, words * sizeof(uint64_t));
                if (bl.succ0[b2] != 0xffffffffu)
                    for (uint32_t w = 0; w < words; w++)
                        cur[w] |= live_in[(size_t)bl.succ0[b2] * words + w];
                if (bl.succ1[b2] != 0xffffffffu)
                    for (uint32_t w = 0; w < words; w++)
                        cur[w] |= live_in[(size_t)bl.succ1[b2] * words + w];
                for (uint32_t i = bl.start[b2 + 1]; i-- > bl.start[b2];) {
                    if (removed[i])
                        continue;
                    IRInst *x = &fn->insts[i];
                    for_each_operand(fn, x, [&](OperandRef o) {
                        if (o.role == OperandRole::def || o.role == OperandRole::take)
                            cur[*o.reg >> 6] &= ~((uint64_t)1 << (*o.reg & 63));
                    });
                    for_each_operand(fn, x, [&](OperandRef o) {
                        if (o.role == OperandRole::use || o.role == OperandRole::take)
                            cur[*o.reg >> 6] |= (uint64_t)1 << (*o.reg & 63);
                    });
                }
                uint64_t *li = &live_in[(size_t)b2 * words];
                if (memcmp(li, cur, words * sizeof(uint64_t)) != 0) {
                    memcpy(li, cur, words * sizeof(uint64_t));
                    changed = true;
                }
            }
        }
        /* find copies whose target is dead afterwards */
        bool any = false;
        for (uint32_t b2 = 0; b2 < nb; b2++) {
            memset(cur, 0, words * sizeof(uint64_t));
            if (bl.succ0[b2] != 0xffffffffu)
                for (uint32_t w = 0; w < words; w++)
                    cur[w] |= live_in[(size_t)bl.succ0[b2] * words + w];
            if (bl.succ1[b2] != 0xffffffffu)
                for (uint32_t w = 0; w < words; w++)
                    cur[w] |= live_in[(size_t)bl.succ1[b2] * words + w];
            for (uint32_t i = bl.start[b2 + 1]; i-- > bl.start[b2];) {
                if (removed[i])
                    continue;
                IRInst *x = &fn->insts[i];
                if (is_pure_any_def(x->op) && stable(x->a) &&
                    !(cur[x->a >> 6] & ((uint64_t)1 << (x->a & 63)))) {
                    removed[i] = 1;
                    stats->removed++;
                    any = true;
                    continue;
                }
                for_each_operand(fn, x, [&](OperandRef o) {
                    if (o.role == OperandRole::def || o.role == OperandRole::take)
                        cur[*o.reg >> 6] &= ~((uint64_t)1 << (*o.reg & 63));
                });
                for_each_operand(fn, x, [&](OperandRef o) {
                    if (o.role == OperandRole::use || o.role == OperandRole::take)
                        cur[*o.reg >> 6] |= (uint64_t)1 << (*o.reg & 63);
                });
            }
        }
        if (!any)
            break;
    }
    ok = true;
 done:
    free_array(fn, bl.start);
    free_array(fn, bl.of_inst);
    free_array(fn, bl.succ0);
    free_array(fn, bl.succ1);
    free_array(fn, live_in);
    free_array(fn, cur);
    return ok;
}

void Opt::compact()
{
    IRFunc *fn = f;
    uint32_t n = fn->ninsts;
    /* new index of each instruction (of the next kept one for removed ones) */
    uint32_t *newidx = alloc_array<uint32_t>(fn, (size_t)n + 1);
    if (!newidx)
        return; /* cannot remap labels: caller treats removal as failed */
    uint32_t j = 0;
    for (uint32_t i = 0; i < n; i++) {
        newidx[i] = j;
        if (!removed[i])
            j++;
    }
    newidx[n] = j;
    for (uint32_t l = 0; l < fn->nlabels; l++)
        if (fn->label_pos[l] >= 0)
            fn->label_pos[l] = newidx[fn->label_pos[l]];
    j = 0;
    for (uint32_t i = 0; i < n; i++)
        if (!removed[i])
            fn->insts[j++] = fn->insts[i];
    fn->ninsts = j;
    free_array(fn, newidx);
}

} // namespace

bool ir_copy_propagate(IRFunc *f, const OptInput &in, OptStats *stats)
{
    OptStats local;
    if (!stats)
        stats = &local;
    memset(stats, 0, sizeof(*stats));
    if (!f->ok() || f->ninsts == 0 || f->nregs == 0)
        return true;

    Opt o = {};
    o.f = f;
    o.in = &in;
    o.stats = stats;
    o.copy_of = alloc_array<uint32_t>(f, f->nregs);
    o.dirty = alloc_array<uint32_t>(f, Opt::DIRTY_MAX + 1);
    o.is_target = alloc_array<uint8_t>(f, (size_t)f->ninsts + 1);
    o.removed = alloc_array<uint8_t>(f, (size_t)f->ninsts + 1);
    bool ok = o.copy_of && o.dirty && o.is_target && o.removed;
    if (ok) {
        for (uint32_t r = 0; r < f->nregs; r++)
            o.copy_of[r] = IR_NO_REG;
        for (uint32_t l = 0; l < f->nlabels; l++)
            if (f->label_pos[l] >= 0 && (uint64_t)f->label_pos[l] <= f->ninsts)
                o.is_target[f->label_pos[l]] = 1;
        o.propagate();
        ok = o.remove_dead();
        if (ok && stats->removed)
            o.compact();
    }
    free_array(f, o.copy_of);
    free_array(f, o.dirty);
    free_array(f, o.is_target);
    free_array(f, o.removed);
    return ok;
}
