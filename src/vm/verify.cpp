/*
 * Load-time verifier for register VM code (see verify.h).
 */
#include <stdlib.h>
#include <string.h>
#include "vm/verify.h"
#include "vm/inst.h"

const char *verifyErrorName(VerifyError e)
{
    switch (e) {
    case VerifyError::ok:           return "ok";
    case VerifyError::badHeader:   return "bad function descriptor";
    case VerifyError::limits:       return "function too large";
    case VerifyError::memory:       return "out of memory";
    case VerifyError::decode:       return "malformed instruction";
    case VerifyError::noncanonical: return "non-canonical wide instruction";
    case VerifyError::operandRange: return "register out of range";
    case VerifyError::operand_type: return "register type mismatch";
    case VerifyError::constRange:  return "constant index out of range";
    case VerifyError::constKind:   return "constant of the wrong kind";
    case VerifyError::callOperand: return "bad call operand";
    case VerifyError::inlineCacheNonzero:   return "inline cache word not zero";
    case VerifyError::jump_target:  return "jump target is not an instruction";
    case VerifyError::fallOffEnd: return "code can fall off the end";
    case VerifyError::nullDeref:   return "possible null dereference";
    }
    return "?";
}

namespace {

struct Verifier {
    const FuncDesc &d;
    const RegAllocator &al;
    uint32_t *starts = NULL;    /* bitmap: instruction starts, ncode bits */
    uint32_t *leaders = NULL;   /* bitmap: jump targets */
    uint32_t *refidx = NULL;    /* register -> compact ref index, or ~0 */
    uint32_t *leaderPcs = NULL;
    uint32_t *states = NULL;    /* per leader: set of ref registers known non-null */
    uint8_t *visited = NULL;
    uint8_t *queued = NULL;
    uint32_t *work = NULL;
    size_t nbm;
    VerifyResult result;

    Verifier(const FuncDesc &descriptor, const RegAllocator &a) : d(descriptor), al(a)
    {
        result.error = VerifyError::ok;
        result.programCounter = 0;
        nbm = 0;
    }
    ~Verifier()
    {
        release(starts); release(leaders); release(refidx); release(leaderPcs);
        release(states); release(visited); release(queued); release(work);
    }
    void release(void *p) { if (p) al.reallocateFunction(al.opaque, p, 0); }
    void *alloc(size_t n, size_t esz)
    {
        if (esz && n > SIZE_MAX / esz)
            return NULL;
        size_t bytes = n * esz;
        void *p = al.reallocateFunction(al.opaque, NULL, bytes ? bytes : 1);
        if (p)
            memset(p, 0, bytes ? bytes : 1);
        return p;
    }
    bool error(VerifyError e, size_t programCounter)
    {
        if (result.error == VerifyError::ok) {
            result.error = e;
            result.programCounter = programCounter;
        }
        return false;
    }

    static bool bit(const uint32_t *bm, size_t i) { return (bm[i >> 5] >> (i & 31)) & 1; }
    static void setbit(uint32_t *bm, size_t i) { bm[i >> 5] |= 1u << (i & 31); }
    static void clrbit(uint32_t *bm, size_t i) { bm[i >> 5] &= ~(1u << (i & 31)); }

    bool checkHeader();
    bool checkInstruction(const Inst &in, size_t programCounter);
    bool structural();
    bool jumps(uint32_t *nleaders);
    bool dataflow(uint32_t nleaders);
    uint32_t leaderId(uint32_t programCounter, uint32_t nleaders) const;
    void transfer(const Inst &in, uint32_t *st) const;
};

bool Verifier::checkHeader()
{
    if (!d.code || d.ncode == 0)
        return error(VerifyError::badHeader, 0);
    if (d.ncode > REG_VERIFY_MAX_WORDS || d.registerCount > 65535u)
        return error(VerifyError::limits, 0);
    if ((d.registerCount && !d.registerTypes) || (d.nconsts && !d.constKinds) || d.nparams > d.registerCount)
        return error(VerifyError::badHeader, 0);
    for (uint32_t i = 0; i < d.registerCount; i++)
        if (d.registerTypes[i] == IRType::none)
            return error(VerifyError::badHeader, 0);
    return true;
}

bool Verifier::checkInstruction(const Inst &in, size_t programCounter)
{
    const RegOpInfo &oi = operationTable[in.op];
    uint32_t maxreg = 0;

    if (oi.cls != InstClass::CALL) {
        const Operand ops[3] = { oi.a, oi.b, oi.c };
        const uint32_t registers[3] = { in.a, in.b, in.c };
        for (int i = 0; i < 3; i++) {
            if (!ops[i].present())
                continue;
            if (registers[i] >= d.registerCount)
                return error(VerifyError::operandRange, programCounter);
            if (!typeAccepts(ops[i], d.registerTypes[registers[i]]))
                return error(VerifyError::operand_type, programCounter);
            if (registers[i] > maxreg)
                maxreg = registers[i];
        }
    } else {
        if (oi.a.present()) {
            if (in.a >= d.registerCount)
                return error(VerifyError::operandRange, programCounter);
            if (d.registerTypes[in.a] != oi.a.type)
                return error(VerifyError::operand_type, programCounter);
            maxreg = in.a;
        }
        if (in.callee >= d.registerCount)
            return error(VerifyError::operandRange, programCounter);
        if (d.registerTypes[in.callee] != IRType::any)
            return error(VerifyError::callOperand, programCounter);
        if (in.callee > maxreg)
            maxreg = in.callee;
        if (operationHasThis(in.op)) {
            if (in.thisreg >= d.registerCount)
                return error(VerifyError::operandRange, programCounter);
            if (d.registerTypes[in.thisreg] != IRType::any)
                return error(VerifyError::callOperand, programCounter);
            if (in.thisreg > maxreg)
                maxreg = in.thisreg;
        }
        bool direct = oi.kconst != ConstKind::none;
        for (uint32_t i = 0; i < in.argumentCount; i++) {
            uint32_t r = instructionArgument(in, i);
            if (r >= d.registerCount)
                return error(VerifyError::operandRange, programCounter);
            if (!direct && d.registerTypes[r] != IRType::any)
                return error(VerifyError::callOperand, programCounter);
            if (r > maxreg)
                maxreg = r;
        }
        if (in.argumentCount > maxreg)
            maxreg = in.argumentCount;
    }

    if (oi.kconst != ConstKind::none) {
        if (in.k >= d.nconsts)
            return error(VerifyError::constRange, programCounter);
        if (d.constKinds[in.k] != oi.kconst)
            return error(VerifyError::constKind, programCounter);
    }

    /* one encoding per instruction: wide only when a register needs it */
    if (in.wide && maxreg <= 0xff)
        return error(VerifyError::noncanonical, programCounter);

    if (in.inlineCacheWord >= 0 && d.code[programCounter + (size_t)in.inlineCacheWord] != 0)
        return error(VerifyError::inlineCacheNonzero, programCounter);
    return true;
}

bool Verifier::structural()
{
    size_t programCounter = 0;
    uint16_t lastOperation = 0;
    while (programCounter < d.ncode) {
        Inst in;
        uint32_t n = instructionDecode(d.code + programCounter, d.ncode - programCounter, &in);
        if (!n)
            return error(VerifyError::decode, programCounter);
        if (!checkInstruction(in, programCounter))
            return false;
        setbit(starts, programCounter);
        lastOperation = in.op;
        programCounter += n;
    }
    if (!(operationTable[lastOperation].flags & RF_TERM))
        return error(VerifyError::fallOffEnd, d.ncode);
    return true;
}

bool Verifier::jumps(uint32_t *nleaders)
{
    uint32_t count = 0;
    size_t programCounter = 0;
    setbit(leaders, 0);
    count = 1;
    while (programCounter < d.ncode) {
        Inst in;
        uint32_t n = instructionDecode(d.code + programCounter, d.ncode - programCounter, &in);
        if (operationTable[in.op].flags & RF_BRANCH) {
            int64_t t = (int64_t)programCounter + (int64_t)n + (int64_t)in.imm;
            if (t < 0 || (uint64_t)t >= d.ncode || !bit(starts, (size_t)t))
                return error(VerifyError::jump_target, programCounter);
            if (!bit(leaders, (size_t)t)) {
                setbit(leaders, (size_t)t);
                count++;
            }
        }
        programCounter += n;
    }
    *nleaders = count;
    return true;
}

uint32_t Verifier::leaderId(uint32_t programCounter, uint32_t nleaders) const
{
    uint32_t lo = 0, hi = nleaders;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (leaderPcs[mid] < programCounter)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

/* update the set of non-null ref registers across one instruction */
void Verifier::transfer(const Inst &in, uint32_t *st) const
{
    const RegOpInfo &oi = operationTable[in.op];
    if (oi.cls == InstClass::CALL)
        return;
    const Operand ops[3] = { oi.a, oi.b, oi.c };
    const uint32_t registers[3] = { in.a, in.b, in.c };
    /* source nullness is read before anything is cleared */
    bool sourceNonnull = false;
    if ((in.op == (uint16_t)IROp::mov_ref || in.op == (uint16_t)IROp::take_ref) &&
        refidx[in.b] != ~0u)
        sourceNonnull = bit(st, refidx[in.b]);
    for (int i = 0; i < 3; i++) {
        if (ops[i].present() && ops[i].role == OperandRole::take &&
            ops[i].type == IRType::ref)
            clrbit(st, refidx[registers[i]]);
    }
    for (int i = 0; i < 3; i++) {
        if (!ops[i].present() || ops[i].role != OperandRole::def ||
            ops[i].type != IRType::ref)
            continue;
        uint32_t ri = refidx[registers[i]];
        bool nn = false;
        switch ((IROp)in.op) {
        case IROp::new_inst:
        case IROp::unbox_ref:
            nn = true;       /* a fresh object, or a checked non-null cast */
            break;
        case IROp::mov_ref:
        case IROp::take_ref:
            nn = sourceNonnull;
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
    refidx = (uint32_t *)alloc(d.registerCount, sizeof(uint32_t));
    if (d.registerCount && !refidx)
        return error(VerifyError::memory, 0);
    for (uint32_t i = 0; i < d.registerCount; i++) {
        if (d.registerTypes[i] == IRType::ref)
            refidx[i] = nref++;
        else
            refidx[i] = ~0u;
    }
    if (nref == 0)
        return true;   /* nothing can be dereferenced */

    size_t W = (nref + 31) / 32;
    if ((uint64_t)nleaders * W * 4 > REG_VERIFY_MAX_STATE_BYTES)
        return error(VerifyError::limits, 0);

    leaderPcs = (uint32_t *)alloc(nleaders, sizeof(uint32_t));
    states = (uint32_t *)alloc((size_t)nleaders * W, sizeof(uint32_t));
    visited = (uint8_t *)alloc(nleaders, 1);
    queued = (uint8_t *)alloc(nleaders, 1);
    work = (uint32_t *)alloc(nleaders, sizeof(uint32_t));
    uint32_t *current = (uint32_t *)alloc(W * 2, sizeof(uint32_t));
    if (!leaderPcs || !states || !visited || !queued || !work || !current) {
        release(current);
        return error(VerifyError::memory, 0);
    }
    uint32_t *temporary = current + W;

    uint32_t li = 0;
    for (size_t programCounter = 0; programCounter < d.ncode; programCounter++)
        if (bit(leaders, programCounter))
            leaderPcs[li++] = (uint32_t)programCounter;

    uint32_t nwork = 0;
    /* merge a state into a leader, queue it if it changed */
    auto merge = [&](uint32_t programCounter, const uint32_t *s) {
        uint32_t id = leaderId(programCounter, nleaders);
        uint32_t *destination = states + (size_t)id * W;
        bool changed = false;
        if (!visited[id]) {
            memcpy(destination, s, W * 4);
            visited[id] = 1;
            changed = true;
        } else {
            for (size_t w = 0; w < W; w++) {
                uint32_t v = destination[w] & s[w];
                if (v != destination[w]) {
                    destination[w] = v;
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
    memset(temporary, 0, W * 4);
    if (d.paramNonnull)
        for (uint32_t i = 0; i < d.nparams; i++)
            if (d.paramNonnull[i] && refidx[i] != ~0u)
                setbit(temporary, refidx[i]);
    merge(0, temporary);

    bool good = true;
    while (nwork && good) {
        uint32_t id = work[--nwork];
        queued[id] = 0;
        memcpy(current, states + (size_t)id * W, W * 4);
        size_t programCounter = leaderPcs[id];
        for (;;) {
            Inst in;
            uint32_t n = instructionDecode(d.code + programCounter, d.ncode - programCounter, &in);
            const RegOpInfo &oi = operationTable[in.op];
            if (oi.flags & RF_DEREF) {
                const Operand ops[3] = { oi.a, oi.b, oi.c };
                const uint32_t registers[3] = { in.a, in.b, in.c };
                /* the object is the first ref operand that is read */
                for (int i = 0; i < 3; i++) {
                    if (ops[i].present() && ops[i].type == IRType::ref &&
                        ops[i].role != OperandRole::def) {
                        if (!bit(current, refidx[registers[i]])) {
                            error(VerifyError::nullDeref, programCounter);
                            good = false;
                        }
                        break;
                    }
                }
                if (!good)
                    break;
            }
            if (oi.flags & RF_BRANCH) {
                uint32_t target = (uint32_t)((int64_t)programCounter + (int64_t)n + (int64_t)in.imm);
                memcpy(temporary, current, W * 4);
                if (in.op == (uint16_t)IROp::settry)
                    memset(temporary, 0, W * 4);            /* the handler runs after any partial execution */
                if (in.op == (uint16_t)IROp::jnull_ref) {
                    clrbit(temporary, refidx[in.a]);        /* taken: null */
                    setbit(current, refidx[in.a]);        /* not taken: non-null */
                } else if (in.op == (uint16_t)IROp::jnotnull_ref) {
                    setbit(temporary, refidx[in.a]);
                    clrbit(current, refidx[in.a]);
                }
                merge(target, temporary);
            }
            transfer(in, current);
            if (oi.flags & RF_TERM)
                break;
            programCounter += n;
            if (bit(leaders, programCounter)) {     /* fall through into a jump target */
                merge((uint32_t)programCounter, current);
                break;
            }
        }
    }
    release(current);
    return good;
}

} /* namespace */

VerifyResult verifyFunction(const FuncDesc &d, const RegAllocator &al)
{
    Verifier v(d, al);
    if (!v.checkHeader())
        return v.result;
    v.nbm = (d.ncode + 31) / 32;
    v.starts = (uint32_t *)v.alloc(v.nbm, sizeof(uint32_t));
    v.leaders = (uint32_t *)v.alloc(v.nbm, sizeof(uint32_t));
    if (!v.starts || !v.leaders) {
        v.error(VerifyError::memory, 0);
        return v.result;
    }
    uint32_t nleaders = 0;
    if (!v.structural() || !v.jumps(&nleaders) || !v.dataflow(nleaders))
        return v.result;
    return v.result;
}
