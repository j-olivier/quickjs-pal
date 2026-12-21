/* libFuzzer target for the register VM load-time verifier (src/vm/regverify.h).
   The input is: nregs, nconsts, nparams, the register types, the constant
   kinds, one non-null flag per parameter, then the code words.
   If the verifier accepts the code, the properties the interpreter will rely
   on are re-derived here independently and abort() on any violation. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "vm/reginst.h"
#include "vm/regverify.h"

static void *rt_realloc(void *opaque, void *ptr, size_t size)
{
    (void)opaque;
    if (size == 0) {
        free(ptr);
        return NULL;
    }
    return realloc(ptr, size);
}

static const RegAllocator al = { NULL, rt_realloc };

#define REQUIRE(c) do { if (!(c)) abort(); } while (0)

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 3)
        return 0;
    uint32_t nregs = data[0] % 70, nconsts = data[1] % 20, nparams = data[2];
    data += 3; size -= 3;
    if (nparams > nregs)
        nparams %= nregs + 1;
    if (size < (size_t)nregs + nconsts + nparams)
        return 0;
    RegType types[70];
    ConstKind kinds[20];
    uint8_t nonnull[70];
    for (uint32_t i = 0; i < nregs; i++)
        types[i] = (RegType)(1 + data[i] % 9);
    data += nregs;
    for (uint32_t i = 0; i < nconsts; i++)
        kinds[i] = (ConstKind)(1 + data[i] % 7);
    data += nconsts;
    for (uint32_t i = 0; i < nparams; i++)
        nonnull[i] = data[i] & 1;
    data += nparams;
    size -= (size_t)nregs + nconsts + nparams;

    size_t nwords = size / 4;
    if (nwords == 0 || nwords > 4096)
        return 0;
    uint32_t *code = (uint32_t *)malloc(nwords * 4);
    memcpy(code, data, nwords * 4);

    RegFuncDesc d;
    d.code = code; d.ncode = nwords;
    d.reg_types = types; d.nregs = nregs;
    d.const_kinds = kinds; d.nconsts = nconsts;
    d.nparams = nparams; d.param_nonnull = nonnull;
    RegVerifyResult r = reg_verify(d, al);

    if (r.ok()) {
        /* independent re-derivation of what the interpreter relies on */
        uint8_t *start = (uint8_t *)calloc(nwords + 1, 1);
        size_t pc = 0;
        uint16_t last = 0;
        while (pc < nwords) {
            RegInst in;
            uint32_t n = reg_decode(code + pc, nwords - pc, &in);
            REQUIRE(n != 0);
            start[pc] = 1;
            const RegOpInfo &oi = reg_op_table[in.op];
            if (oi.cls != InstClass::CALL) {
                const Operand ops[3] = { oi.a, oi.b, oi.c };
                const uint32_t regs[3] = { in.a, in.b, in.c };
                for (int i = 0; i < 3; i++)
                    if (ops[i].present()) {
                        REQUIRE(regs[i] < nregs);
                        REQUIRE(types[regs[i]] == ops[i].type);
                    }
            } else {
                REQUIRE(in.callee < nregs && types[in.callee] == RegType::any);
                for (uint32_t i = 0; i < in.argc; i++)
                    REQUIRE(reg_inst_arg(in, i) < nregs);
            }
            if (oi.kconst != ConstKind::none) {
                REQUIRE(in.k < nconsts);
                REQUIRE(kinds[in.k] == oi.kconst);
            }
            last = in.op;
            pc += n;
        }
        REQUIRE(pc == nwords);
        REQUIRE(reg_op_table[last].flags & RF_TERM);
        pc = 0;
        while (pc < nwords) {
            RegInst in;
            uint32_t n = reg_decode(code + pc, nwords - pc, &in);
            if (reg_op_table[in.op].flags & RF_BRANCH) {
                int64_t t = (int64_t)pc + n + in.imm;
                REQUIRE(t >= 0 && (uint64_t)t < nwords && start[t]);
            }
            pc += n;
        }
        free(start);
    }
    free(code);
    return 0;
}
