/*
 * Load-time verifier for register VM code (see regverify.h).
 */
#include <stdlib.h>
#include <string.h>
#include "vm/regverify.h"
#include "vm/reginst.h"

const char *reg_verify_error_name(RegVerifyError e)
{
    switch (e) {
    case RegVerifyError::ok:           return "ok";
    case RegVerifyError::bad_header:   return "bad function descriptor";
    case RegVerifyError::limits:       return "function too large";
    case RegVerifyError::memory:       return "out of memory";
    case RegVerifyError::decode:       return "malformed instruction";
    case RegVerifyError::noncanonical: return "non-canonical wide instruction";
    case RegVerifyError::operand_range: return "register out of range";
    case RegVerifyError::operand_type: return "register type mismatch";
    case RegVerifyError::const_range:  return "constant index out of range";
    case RegVerifyError::const_kind:   return "constant of the wrong kind";
    case RegVerifyError::call_operand: return "bad call operand";
    case RegVerifyError::ic_nonzero:   return "inline cache word not zero";
    case RegVerifyError::jump_target:  return "jump target is not an instruction";
    case RegVerifyError::fall_off_end: return "code can fall off the end";
    case RegVerifyError::null_deref:   return "possible null dereference";
    }
    return "?";
}

namespace {

struct Verifier {
    const RegFuncDesc &d;
    const RegAllocator &al;
    uint32_t *starts = NULL;    /* bitmap: instruction starts, ncode bits */
    uint32_t *leaders = NULL;   /* bitmap: jump targets */
    uint32_t *refidx = NULL;    /* register -> compact ref index, or ~0 */
    uint32_t *leader_pcs = NULL;
    uint32_t *states = NULL;    /* per leader: set of ref registers known non-null */
    uint8_t *visited = NULL;
    uint8_t *queued = NULL;
    uint32_t *work = NULL;
    size_t nbm;
    RegVerifyResult res;

    Verifier(const RegFuncDesc &desc, const RegAllocator &a) : d(desc), al(a)
    {
        res.error = RegVerifyError::ok;
        res.pc = 0;
        nbm = 0;
    }
    ~Verifier()
    {
        release(starts); release(leaders); release(refidx); release(leader_pcs);
        release(states); release(visited); release(queued); release(work);
    }
    void release(void *p) { if (p) al.realloc_fn(al.opaque, p, 0); }
    void *alloc(size_t n, size_t esz)
    {
        if (esz && n > SIZE_MAX / esz)
            return NULL;
        size_t bytes = n * esz;
        void *p = al.realloc_fn(al.opaque, NULL, bytes ? bytes : 1);
        if (p)
            memset(p, 0, bytes ? bytes : 1);
        return p;
    }
    bool err(RegVerifyError e, size_t pc)
    {
        if (res.error == RegVerifyError::ok) {
            res.error = e;
            res.pc = pc;
        }
        return false;
    }

    static bool bit(const uint32_t *bm, size_t i) { return (bm[i >> 5] >> (i & 31)) & 1; }
    static void setbit(uint32_t *bm, size_t i) { bm[i >> 5] |= 1u << (i & 31); }
    static void clrbit(uint32_t *bm, size_t i) { bm[i >> 5] &= ~(1u << (i & 31)); }

    bool check_header();
    bool check_inst(const RegInst &in, size_t pc);
    bool structural();
    bool jumps(uint32_t *nleaders);
    bool dataflow(uint32_t nleaders);
    uint32_t leader_id(uint32_t pc, uint32_t nleaders) const;
    void transfer(const RegInst &in, uint32_t *st) const;
};

bool Verifier::check_header()
{
    if (!d.code || d.ncode == 0)
        return err(RegVerifyError::bad_header, 0);
    if (d.ncode > REG_VERIFY_MAX_WORDS || d.nregs > 65535u)
        return err(RegVerifyError::limits, 0);
    if ((d.nregs && !d.reg_types) || (d.nconsts && !d.const_kinds) || d.nparams > d.nregs)
        return err(RegVerifyError::bad_header, 0);
    for (uint32_t i = 0; i < d.nregs; i++)
        if (d.reg_types[i] == RegType::none)
            return err(RegVerifyError::bad_header, 0);
    return true;
}

bool Verifier::check_inst(const RegInst &in, size_t pc)
{
    const RegOpInfo &oi = reg_op_table[in.op];
    uint32_t maxreg = 0;

    if (oi.cls != InstClass::CALL) {
        const Operand ops[3] = { oi.a, oi.b, oi.c };
        const uint32_t regs[3] = { in.a, in.b, in.c };
        for (int i = 0; i < 3; i++) {
            if (!ops[i].present())
                continue;
            if (regs[i] >= d.nregs)
                return err(RegVerifyError::operand_range, pc);
            if (!reg_type_accepts(ops[i], d.reg_types[regs[i]]))
                return err(RegVerifyError::operand_type, pc);
            if (regs[i] > maxreg)
                maxreg = regs[i];
        }
    } else {
        if (oi.a.present()) {
            if (in.a >= d.nregs)
                return err(RegVerifyError::operand_range, pc);
            if (d.reg_types[in.a] != oi.a.type)
                return err(RegVerifyError::operand_type, pc);
            maxreg = in.a;
        }
        if (in.callee >= d.nregs)
            return err(RegVerifyError::operand_range, pc);
        if (d.reg_types[in.callee] != RegType::any)
            return err(RegVerifyError::call_operand, pc);
        if (in.callee > maxreg)
            maxreg = in.callee;
        if (reg_op_has_this(in.op)) {
            if (in.thisreg >= d.nregs)
                return err(RegVerifyError::operand_range, pc);
            if (d.reg_types[in.thisreg] != RegType::any)
                return err(RegVerifyError::call_operand, pc);
            if (in.thisreg > maxreg)
                maxreg = in.thisreg;
        }
        bool direct = oi.kconst != ConstKind::none;
        for (uint32_t i = 0; i < in.argc; i++) {
            uint32_t r = reg_inst_arg(in, i);
            if (r >= d.nregs)
                return err(RegVerifyError::operand_range, pc);
            if (!direct && d.reg_types[r] != RegType::any)
                return err(RegVerifyError::call_operand, pc);
            if (r > maxreg)
                maxreg = r;
        }
        if (in.argc > maxreg)
            maxreg = in.argc;
    }

    if (oi.kconst != ConstKind::none) {
        if (in.k >= d.nconsts)
            return err(RegVerifyError::const_range, pc);
        if (d.const_kinds[in.k] != oi.kconst)
            return err(RegVerifyError::const_kind, pc);
    }

    /* one encoding per instruction: wide only when a register needs it */
    if (in.wide && maxreg <= 0xff)
        return err(RegVerifyError::noncanonical, pc);

    if (in.ic_word >= 0 && d.code[pc + (size_t)in.ic_word] != 0)
        return err(RegVerifyError::ic_nonzero, pc);
    return true;
}

bool Verifier::structural()
{
    size_t pc = 0;
    uint16_t last_op = 0;
    while (pc < d.ncode) {
        RegInst in;
        uint32_t n = reg_decode(d.code + pc, d.ncode - pc, &in);
        if (!n)
            return err(RegVerifyError::decode, pc);
        if (!check_inst(in, pc))
            return false;
        setbit(starts, pc);
        last_op = in.op;
        pc += n;
    }
    if (!(reg_op_table[last_op].flags & RF_TERM))
        return err(RegVerifyError::fall_off_end, d.ncode);
    return true;
}

bool Verifier::jumps(uint32_t *nleaders)
{
    uint32_t count = 0;
    size_t pc = 0;
    setbit(leaders, 0);
    count = 1;
    while (pc < d.ncode) {
        RegInst in;
        uint32_t n = reg_decode(d.code + pc, d.ncode - pc, &in);
        if (reg_op_table[in.op].flags & RF_BRANCH) {
            int64_t t = (int64_t)pc + (int64_t)n + (int64_t)in.imm;
            if (t < 0 || (uint64_t)t >= d.ncode || !bit(starts, (size_t)t))
                return err(RegVerifyError::jump_target, pc);
            if (!bit(leaders, (size_t)t)) {
                setbit(leaders, (size_t)t);
                count++;
            }
        }
        pc += n;
    }
    *nleaders = count;
    return true;
}

uint32_t Verifier::leader_id(uint32_t pc, uint32_t nleaders) const
{
    uint32_t lo = 0, hi = nleaders;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (leader_pcs[mid] < pc)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

/* update the set of non-null ref registers across one instruction */
void Verifier::transfer(const RegInst &in, uint32_t *st) const
{
    const RegOpInfo &oi = reg_op_table[in.op];
    if (oi.cls == InstClass::CALL)
        return;
    const Operand ops[3] = { oi.a, oi.b, oi.c };
    const uint32_t regs[3] = { in.a, in.b, in.c };
    /* source nullness is read before anything is cleared */
    bool src_nonnull = false;
    if ((in.op == (uint16_t)RegOp::mov_ref || in.op == (uint16_t)RegOp::take_ref) &&
        refidx[in.b] != ~0u)
        src_nonnull = bit(st, refidx[in.b]);
    for (int i = 0; i < 3; i++) {
        if (ops[i].present() && ops[i].role == OperandRole::take &&
            ops[i].type == RegType::ref)
            clrbit(st, refidx[regs[i]]);
    }
    for (int i = 0; i < 3; i++) {
        if (!ops[i].present() || ops[i].role != OperandRole::def ||
            ops[i].type != RegType::ref)
            continue;
        uint32_t ri = refidx[regs[i]];
        bool nn = false;
        switch ((RegOp)in.op) {
        case RegOp::new_inst:
        case RegOp::unbox_ref:
            nn = true;       /* a fresh object, or a checked non-null cast */
            break;
        case RegOp::mov_ref:
        case RegOp::take_ref:
            nn = src_nonnull;
            break;
        default:
            nn = false;      /* ld_null_ref, getf_ref (field may be null), ... */
        }
        if (nn)
            setbit(st, ri);
        else
            clrbit(st, ri);
    }
}

bool Verifier::dataflow(uint32_t nleaders)
{
    uint32_t nref = 0;
    refidx = (uint32_t *)alloc(d.nregs, sizeof(uint32_t));
    if (d.nregs && !refidx)
        return err(RegVerifyError::memory, 0);
    for (uint32_t i = 0; i < d.nregs; i++) {
        if (d.reg_types[i] == RegType::ref)
            refidx[i] = nref++;
        else
            refidx[i] = ~0u;
    }
    if (nref == 0)
        return true;   /* nothing can be dereferenced */

    size_t W = (nref + 31) / 32;
    if ((uint64_t)nleaders * W * 4 > REG_VERIFY_MAX_STATE_BYTES)
        return err(RegVerifyError::limits, 0);

    leader_pcs = (uint32_t *)alloc(nleaders, sizeof(uint32_t));
    states = (uint32_t *)alloc((size_t)nleaders * W, sizeof(uint32_t));
    visited = (uint8_t *)alloc(nleaders, 1);
    queued = (uint8_t *)alloc(nleaders, 1);
    work = (uint32_t *)alloc(nleaders, sizeof(uint32_t));
    uint32_t *cur = (uint32_t *)alloc(W * 2, sizeof(uint32_t));
    if (!leader_pcs || !states || !visited || !queued || !work || !cur) {
        release(cur);
        return err(RegVerifyError::memory, 0);
    }
    uint32_t *tmp = cur + W;

    uint32_t li = 0;
    for (size_t pc = 0; pc < d.ncode; pc++)
        if (bit(leaders, pc))
            leader_pcs[li++] = (uint32_t)pc;

    uint32_t nwork = 0;
    /* merge a state into a leader, queue it if it changed */
    auto merge = [&](uint32_t pc, const uint32_t *s) {
        uint32_t id = leader_id(pc, nleaders);
        uint32_t *dst = states + (size_t)id * W;
        bool changed = false;
        if (!visited[id]) {
            memcpy(dst, s, W * 4);
            visited[id] = 1;
            changed = true;
        } else {
            for (size_t w = 0; w < W; w++) {
                uint32_t v = dst[w] & s[w];
                if (v != dst[w]) {
                    dst[w] = v;
                    changed = true;
                }
            }
        }
        if (changed && !queued[id]) {
            queued[id] = 1;
            work[nwork++] = id;
        }
    };

    /* entry state: parameters that the caller guarantees non-null */
    memset(tmp, 0, W * 4);
    if (d.param_nonnull)
        for (uint32_t i = 0; i < d.nparams; i++)
            if (d.param_nonnull[i] && refidx[i] != ~0u)
                setbit(tmp, refidx[i]);
    merge(0, tmp);

    bool good = true;
    while (nwork && good) {
        uint32_t id = work[--nwork];
        queued[id] = 0;
        memcpy(cur, states + (size_t)id * W, W * 4);
        size_t pc = leader_pcs[id];
        for (;;) {
            RegInst in;
            uint32_t n = reg_decode(d.code + pc, d.ncode - pc, &in);
            const RegOpInfo &oi = reg_op_table[in.op];
            if (oi.flags & RF_DEREF) {
                const Operand ops[3] = { oi.a, oi.b, oi.c };
                const uint32_t regs[3] = { in.a, in.b, in.c };
                /* the object is the first ref operand that is read */
                for (int i = 0; i < 3; i++) {
                    if (ops[i].present() && ops[i].type == RegType::ref &&
                        ops[i].role != OperandRole::def) {
                        if (!bit(cur, refidx[regs[i]])) {
                            err(RegVerifyError::null_deref, pc);
                            good = false;
                        }
                        break;
                    }
                }
                if (!good)
                    break;
            }
            if (oi.flags & RF_BRANCH) {
                uint32_t target = (uint32_t)((int64_t)pc + (int64_t)n + (int64_t)in.imm);
                memcpy(tmp, cur, W * 4);
                if (in.op == (uint16_t)RegOp::settry)
                    memset(tmp, 0, W * 4);            /* the handler runs after any partial execution */
                if (in.op == (uint16_t)RegOp::jnull_ref) {
                    clrbit(tmp, refidx[in.a]);        /* taken: null */
                    setbit(cur, refidx[in.a]);        /* not taken: non-null */
                } else if (in.op == (uint16_t)RegOp::jnotnull_ref) {
                    setbit(tmp, refidx[in.a]);
                    clrbit(cur, refidx[in.a]);
                }
                merge(target, tmp);
            }
            transfer(in, cur);
            if (oi.flags & RF_TERM)
                break;
            pc += n;
            if (bit(leaders, pc)) {     /* fall through into a jump target */
                merge((uint32_t)pc, cur);
                break;
            }
        }
    }
    release(cur);
    return good;
}

} /* namespace */

RegVerifyResult reg_verify(const RegFuncDesc &d, const RegAllocator &al)
{
    Verifier v(d, al);
    if (!v.check_header())
        return v.res;
    v.nbm = (d.ncode + 31) / 32;
    v.starts = (uint32_t *)v.alloc(v.nbm, sizeof(uint32_t));
    v.leaders = (uint32_t *)v.alloc(v.nbm, sizeof(uint32_t));
    if (!v.starts || !v.leaders) {
        v.err(RegVerifyError::memory, 0);
        return v.res;
    }
    uint32_t nleaders = 0;
    if (!v.structural() || !v.jumps(&nleaders) || !v.dataflow(nleaders))
        return v.res;
    return v.res;
}
