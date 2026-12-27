#include "compiler/optimize.h"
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
    const RegOpInfo &oi = op_info(in->op);
    if (oi.cls == InstClass::CALL) {
        if (in->a != IR_NO_REG)
            fn(OperandRef{&in->a, OperandRole::def});
        fn(OperandRef{&in->callee, OperandRole::use});
        if (op_has_this(in->op) && in->thisreg != IR_NO_REG)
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
    void fuse_defs();
    bool elide_checks();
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
        bool is_call = op_info(in_->op).cls == InstClass::CALL;
        for_each_operand(fn, in_, [&](OperandRef o) {
            if (o.role == OperandRole::use && copy_of[*o.reg] != IR_NO_REG) {
                uint32_t src = copy_of[*o.reg];
                /* an any register copied from a typed one may be read as the typed
                   register, except by calls (their operands stay any) */
                if (fn->reg_types[src] != fn->reg_types[*o.reg] && is_call)
                    return;
                *o.reg = src;
                stats->replaced++;
            }
        });
        /* a move out of a copy becomes a copy from the original */
        if (in_->op == (uint16_t)IROp::take_any && copy_of[in_->b] != IR_NO_REG) {
            in_->op = (uint16_t)IROp::mov_any;
            in_->b = copy_of[in_->b];
            stats->replaced++;
        }

        /* writes */
        for_each_operand(fn, in_, [&](OperandRef o) {
            if (o.role == OperandRole::def || o.role == OperandRole::take)
                kill(*o.reg);
        });

        IROp pop = (IROp)in_->op;
        if ((pop == IROp::mov_any || pop == IROp::mov_i32 || pop == IROp::mov_f64 ||
             pop == IROp::box_i32 || pop == IROp::box_f64 || pop == IROp::box_boolean) &&
            in_->a != in_->b && stable(in_->a) && stable(in_->b) &&
            (in->typed_ok || (fn->reg_types[in_->a] == IRType::any && fn->reg_types[in_->b] == IRType::any)))
            record(in_->a, in_->b);

        if (op_info(in_->op).flags & RF_TERM)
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
    switch ((IROp)op) {
    case IROp::mov_any: case IROp::box_i32: case IROp::box_f64:
    case IROp::box_boolean: case IROp::ld_undef: case IROp::ld_null_any:
    case IROp::ldk_any:
    /* typed instructions that only compute a value and cannot throw */
    case IROp::mov_i32: case IROp::mov_f64: case IROp::ldi_i32:
    case IROp::ld_uninit: case IROp::ld_uninit_i32: case IROp::ld_uninit_f64:
    case IROp::i32_to_f64:
    case IROp::add_i32: case IROp::sub_i32: case IROp::mul_i32:
    case IROp::add_f64: case IROp::sub_f64: case IROp::mul_f64: case IROp::div_f64:
    case IROp::lt_i32: case IROp::le_i32: case IROp::gt_i32: case IROp::ge_i32:
    case IROp::eq_i32: case IROp::ne_i32:
    case IROp::lt_f64: case IROp::le_f64: case IROp::gt_f64: case IROp::ge_f64:
    case IROp::eq_f64: case IROp::ne_f64:
        return true;
    default:
        return false;
    }
}

/* ---- def forwarding and initialisation checks ------------------------ */

/* `p: t = op ...; m: d = t` where t has no other use: p writes d directly */
void Opt::fuse_defs()
{
    IRFunc *fn = f;
    uint32_t n = fn->ninsts, nr = fn->nregs;
    uint16_t *uses = alloc_array<uint16_t>(fn, nr);
    uint16_t *defs = alloc_array<uint16_t>(fn, nr);
    if (!uses || !defs) {
        free_array(fn, uses);
        free_array(fn, defs);
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        if (removed[i])
            continue;
        for_each_operand(fn, &fn->insts[i], [&](OperandRef o) {
            if ((o.role == OperandRole::use || o.role == OperandRole::take) && uses[*o.reg] < 65535)
                uses[*o.reg]++;
            if ((o.role == OperandRole::def || o.role == OperandRole::take) && defs[*o.reg] < 65535)
                defs[*o.reg]++;
        });
    }
    /* ldi_i32 c, #k; add_i32 d, x, c  ->  addi_i32 d, x, #k */
    for (uint32_t i = 1; i < n; i++) {
        IRInst *a = &fn->insts[i], *l = &fn->insts[i - 1];
        if (a->op != (uint16_t)IROp::add_i32 || l->op != (uint16_t)IROp::ldi_i32 ||
            is_target[i] || removed[i] || removed[i - 1])
            continue;
        uint32_t c = l->a;
        if (c < in->nfixed || uses[c] != 1 || defs[c] != 1)
            continue;
        if (a->c == c && a->b != c) {
        } else if (a->b == c && a->c != c) {
            a->b = a->c;
        } else {
            continue;
        }
        a->c = IR_NO_REG;
        a->op = (uint16_t)IROp::addi_i32;
        a->imm = l->imm;
        removed[i - 1] = 1;
        stats->removed++;
    }
    for (uint32_t i = 1; i < n; i++) {
        IRInst *m = &fn->insts[i];
        if ((m->op != (uint16_t)IROp::mov_i32 && m->op != (uint16_t)IROp::mov_f64) ||
            is_target[i] || removed[i] || removed[i - 1])
            continue;
        IRInst *p = &fn->insts[i - 1];
        const RegOpInfo &pi = op_info(p->op);
        uint32_t t = m->b;
        if (pi.cls == InstClass::CALL || !pi.a.present() || pi.a.role != OperandRole::def ||
            (pi.flags & (RF_TERM | RF_BRANCH)) || p->a != t || t < in->nfixed ||
            defs[t] != 1 || uses[t] == 0 || !stable(m->a) || pi.a.type != fn->reg_types[m->a])
            continue;
        if (uses[t] > 1) {
            /* the other reads of t must follow in this block, before d is written */
            uint32_t d = m->a, seen = 0, j = i + 1;
            bool clean = true;
            for (; j < n && seen < (uint32_t)uses[t] - 1; j++) {
                if (removed[j])
                    continue;
                if (is_target[j]) {
                    clean = false;
                    break;
                }
                bool wr = false;
                for_each_operand(fn, &fn->insts[j], [&](OperandRef o) {
                    if (*o.reg == t && (o.role == OperandRole::use || o.role == OperandRole::take))
                        seen++;
                    else if (*o.reg == t)
                        wr = true;
                });
                if (wr) {
                    clean = false;
                    break;
                }
                if (seen < (uint32_t)uses[t] - 1) {
                    bool wd = false;
                    for_each_operand(fn, &fn->insts[j], [&](OperandRef o) {
                        if (*o.reg == d && (o.role == OperandRole::def || o.role == OperandRole::take))
                            wd = true;
                    });
                    if (wd || (op_info(fn->insts[j].op).flags & (RF_TERM | RF_BRANCH))) {
                        clean = false;
                        break;
                    }
                }
            }
            if (!clean || seen != (uint32_t)uses[t] - 1)
                continue;
            for (uint32_t k = i + 1; k < j; k++) {
                if (removed[k])
                    continue;
                for_each_operand(fn, &fn->insts[k], [&](OperandRef o) {
                    if (*o.reg == t)
                        *o.reg = d;
                });
            }
        }
        p->a = m->a;
        removed[i] = 1;
        stats->removed++;
    }
    free_array(fn, uses);
    free_array(fn, defs);
}

/* A let or const is checked for its temporal dead zone on every read. Where
   it is initialised on every path to the check, the check is removed. */
bool Opt::elide_checks()
{
    IRFunc *fn = f;
    uint32_t n = fn->ninsts, nf = in->nfixed;
    if (nf == 0 || n == 0)
        return true;
    bool any_chk = false;
    for (uint32_t i = 0; i < n && !any_chk; i++) {
        IROp op = (IROp)fn->insts[i].op;
        any_chk = op == IROp::chkinit_any || op == IROp::chkinit_i32 || op == IROp::chkinit_f64;
    }
    if (!any_chk)
        return true;
    uint32_t nb = 0;
    for (uint32_t i = 0; i < n; i++)
        if (i == 0 || is_target[i] || (op_info(fn->insts[i - 1].op).flags & (RF_TERM | RF_BRANCH)))
            nb++;
    uint32_t words = (nf + 63) / 64;
    if ((uint64_t)nb * words > (1u << 20))
        return true;
    uint32_t *start = alloc_array<uint32_t>(fn, (size_t)nb + 1);
    uint32_t *of_inst = alloc_array<uint32_t>(fn, n);
    uint64_t *bin = alloc_array<uint64_t>(fn, (size_t)nb * words);
    uint64_t *cur = alloc_array<uint64_t>(fn, words);
    bool ok = start && of_inst && bin && cur;
    if (ok) {
        uint32_t b = 0;
        for (uint32_t i = 0; i < n; i++) {
            if (i == 0 || is_target[i] || (op_info(fn->insts[i - 1].op).flags & (RF_TERM | RF_BRANCH)))
                start[b++] = i;
            of_inst[i] = b - 1;
        }
        start[nb] = n;
        for (uint32_t b2 = 1; b2 < nb; b2++)
            for (uint32_t w = 0; w < words; w++)
                bin[(size_t)b2 * words + w] = ~(uint64_t)0;
        auto step = [&](const IRInst *x, uint64_t *st, bool final_pass, uint32_t idx) {
            IROp op = (IROp)x->op;
            bool is_chk = op == IROp::chkinit_any || op == IROp::chkinit_i32 || op == IROp::chkinit_f64;
            bool is_uninit = op == IROp::ld_uninit || op == IROp::ld_uninit_i32 ||
                             op == IROp::ld_uninit_f64;
            if (is_chk) {
                uint32_t r = x->a;
                if (r < nf && stable(r)) {
                    if (final_pass && (st[r >> 6] >> (r & 63) & 1)) {
                        removed[idx] = 1;
                        stats->removed++;
                    }
                    st[r >> 6] |= (uint64_t)1 << (r & 63);
                }
                return;
            }
            for_each_operand(fn, const_cast<IRInst *>(x), [&](OperandRef o) {
                if ((o.role == OperandRole::def || o.role == OperandRole::take) && *o.reg < nf) {
                    uint32_t r = *o.reg;
                    if (is_uninit)
                        st[r >> 6] &= ~((uint64_t)1 << (r & 63));
                    else
                        st[r >> 6] |= (uint64_t)1 << (r & 63);
                }
            });
        };
        bool changed = true;
        while (changed) {
            changed = false;
            for (uint32_t b2 = 0; b2 < nb; b2++) {
                memcpy(cur, &bin[(size_t)b2 * words], words * sizeof(uint64_t));
                for (uint32_t i = start[b2]; i < start[b2 + 1]; i++)
                    step(&fn->insts[i], cur, false, i);
                IRInst *last = &fn->insts[start[b2 + 1] - 1];
                uint16_t flags = op_info(last->op).flags;
                uint32_t succ[2] = { 0xffffffffu, 0xffffffffu };
                if (flags & RF_BRANCH) {
                    int64_t t = fn->label_pos[last->label];
                    if (t >= 0 && (uint32_t)t < n)
                        succ[0] = of_inst[t];
                }
                if (!(flags & RF_TERM) && b2 + 1 < nb)
                    succ[1] = b2 + 1;
                for (int s = 0; s < 2; s++) {
                    if (succ[s] == 0xffffffffu || succ[s] == 0)
                        continue;
                    uint64_t *sb = &bin[(size_t)succ[s] * words];
                    for (uint32_t w = 0; w < words; w++) {
                        uint64_t nv = sb[w] & cur[w];
                        if (nv != sb[w]) {
                            sb[w] = nv;
                            changed = true;
                        }
                    }
                }
            }
        }
        for (uint32_t b2 = 0; b2 < nb; b2++) {
            memcpy(cur, &bin[(size_t)b2 * words], words * sizeof(uint64_t));
            for (uint32_t i = start[b2]; i < start[b2 + 1]; i++)
                step(&fn->insts[i], cur, true, i);
        }
    }
    free_array(fn, start);
    free_array(fn, of_inst);
    free_array(fn, bin);
    free_array(fn, cur);
    return ok;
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
            (op_info(fn->insts[i - 1].op).flags & (RF_TERM | RF_BRANCH)))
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
                (op_info(fn->insts[i - 1].op).flags & (RF_TERM | RF_BRANCH)))
                bl.start[b++] = i;
            bl.of_inst[i] = b - 1;
        }
        bl.start[nb] = ninsts;
        bl.n = nb;
        for (uint32_t b2 = 0; b2 < nb; b2++) {
            IRInst *last = &fn->insts[bl.start[b2 + 1] - 1];
            uint16_t flags = op_info(last->op).flags;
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
                if (x->op == (uint16_t)IROp::mov_any && x->a == x->b) {
                    /* a move of a register onto itself does nothing */
                    removed[i] = 1;
                    stats->removed++;
                    any = true;
                    continue;
                }
                if (i > bl.start[b2] && !removed[i - 1]) {
                    IRInst *p = &fn->insts[i - 1];
                    if (x->op == (uint16_t)IROp::mov_any && x->b >= in->nfixed && x->b != x->a && stable(x->a) &&
                        !(cur[x->b >> 6] & ((uint64_t)1 << (x->b & 63)))) {
                        /* p: t = op ...; d = t where t is dead afterwards: p writes d directly */
                        const RegOpInfo &pi = op_info(p->op);
                        if (pi.a.present() && pi.a.role == OperandRole::def &&
                            !(pi.flags & (RF_TERM | RF_BRANCH)) && p->a == x->b &&
                            pi.a.type == fn->reg_types[x->a]) {
                            p->a = x->a;
                            removed[i] = 1;
                            stats->removed++;
                            any = true;
                            continue;
                        }
                    } else if ((x->op == (uint16_t)IROp::inc_any || x->op == (uint16_t)IROp::dec_any) &&
                               p->op == (uint16_t)IROp::tonum_any && x->b == p->a && p->a >= in->nfixed &&
                               p->b != IR_NO_REG && x->a != p->a &&
                               !(cur[p->a >> 6] & ((uint64_t)1 << (p->a & 63)))) {
                        /* tonum_any t, x; inc_any d, t with t dead afterwards: the increment converts by itself */
                        x->b = p->b;
                        removed[i - 1] = 1;
                        stats->removed++;
                        any = true;
                    }
                }
                /* a store to a named variable stays even when it is never read again: it
                   releases the previous value, which a WeakRef or a finalizer can observe */
                if (is_pure_any_def(x->op) && stable(x->a) && x->a >= in->nfixed &&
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

/* Opcodes that address registers other than their operands (A+1, B+1 ...): the registers
   of a function that has one cannot be renumbered. */
static bool uses_implicit_regs(uint16_t op)
{
    switch ((IROp)op) {
    case IROp::evalcall_any: case IROp::evalapply_any: case IROp::makeref_any: case IROp::makegref_any:
    case IROp::usingdisp_any: case IROp::usingdispa_any: case IROp::forawait_next: case IROp::iternext_any:
    case IROp::itercall_any: case IROp::getvaldone_any: case IROp::forof_start: case IROp::forawait_start:
    case IROp::forof_next: case IROp::susp: case IROp::ginit: case IROp::recv_any: case IROp::recv2_any:
    case IROp::retasync: case IROp::arrayfrom: case IROp::defclass_any: case IROp::defmethod_any:
    case IROp::getsuperval_any: case IROp::putsuperval_any: case IROp::arrpush: case IROp::arrappend:
    case IROp::applyfn:
        return true;
    default:
        return false;
    }
}

/* Number the temporaries that are still used densely: a frame initialises and frees every
   register on each call, so unused numbers left by the earlier passes cost time. */
static void compact_regs(IRFunc *f, uint32_t nfixed)
{
    uint32_t n = f->nregs, r, i;
    if (n <= nfixed)
        return;
    for (i = 0; i < f->ninsts; i++)
        if (uses_implicit_regs(f->insts[i].op))
            return;
    uint32_t *map = alloc_array<uint32_t>(f, n);
    if (!map)
        return;
    for (r = 0; r < n; r++)
        map[r] = r < nfixed ? r : IR_NO_REG;
#define MARK(x) do { if ((x) < n && (x) >= nfixed) map[x] = 0; } while (0)
    for (i = 0; i < f->ninsts; i++) {
        const IRInst &x = f->insts[i];
        MARK(x.a); MARK(x.b); MARK(x.c); MARK(x.callee); MARK(x.thisreg);
    }
    for (i = 0; i < f->nargs; i++)
        MARK(f->args[i]);
#undef MARK
    uint32_t next = nfixed;
    for (r = nfixed; r < n; r++)
        if (map[r] == 0)
            map[r] = next++;
        else
            map[r] = IR_NO_REG;
    if (next < n) {
#define REMAP(x) do { if ((x) < n) (x) = map[x]; } while (0)
        for (i = 0; i < f->ninsts; i++) {
            IRInst &x = f->insts[i];
            REMAP(x.a); REMAP(x.b); REMAP(x.c); REMAP(x.callee); REMAP(x.thisreg);
        }
        for (i = 0; i < f->nargs; i++)
            REMAP(f->args[i]);
#undef REMAP
        for (r = nfixed; r < n; r++)
            if (map[r] != IR_NO_REG)
                f->reg_types[map[r]] = f->reg_types[r];
        f->nregs = next;
    }
    free_array(f, map);
}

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
        o.fuse_defs();
        ok = o.elide_checks() && o.remove_dead();
        if (ok && stats->removed)
            o.compact();
        if (ok)
            compact_regs(f, in.nfixed);
    }
    free_array(f, o.copy_of);
    free_array(f, o.dirty);
    free_array(f, o.is_target);
    free_array(f, o.removed);
    return ok;
}
