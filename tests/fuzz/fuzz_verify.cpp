/* libFuzzer target for the register VM load-time verifier (src/vm/verify.h).
   The input is: nregs, nconsts, nparams, the register types, the constant
   kinds, one non-null flag per parameter, then the code words.
   If the verifier accepts the code, the properties the interpreter will rely
   on are re-derived here independently and abort() on any violation. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "vm/inst.h"
#include "vm/verify.h"

static void *runtimeReallocate(void *opaque, void *pointer, size_t size)
{
    (void)opaque;
    if (size == 0) {
        free(pointer);
        return NULL;
    }
    return realloc(pointer, size);
}

static const RegAllocator al = { NULL, runtimeReallocate };

#define REQUIRE(c) do { if (!(c)) abort(); } while (0)

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 3)
        return 0;
    uint32_t registerCount = data[0] % 70, nconsts = data[1] % 20, nparams = data[2];
    data += 3; size -= 3;
    if (nparams > registerCount)
        nparams %= registerCount + 1;
    if (size < (size_t)registerCount + nconsts + nparams)
        return 0;
    IRType types[70];
    ConstKind kinds[20];
    uint8_t nonnull[70];
    for (uint32_t i = 0; i < registerCount; i++)
        types[i] = (IRType)(1 + data[i] % 9);
    data += registerCount;
    for (uint32_t i = 0; i < nconsts; i++)
        kinds[i] = (ConstKind)(1 + data[i] % 7);
    data += nconsts;
    for (uint32_t i = 0; i < nparams; i++)
        nonnull[i] = data[i] & 1;
    data += nparams;
    size -= (size_t)registerCount + nconsts + nparams;

    size_t nwords = size / 4;
    if (nwords == 0 || nwords > 4096)
        return 0;
    uint32_t *code = (uint32_t *)malloc(nwords * 4);
    memcpy(code, data, nwords * 4);

    FuncDesc d;
    d.code = code; d.ncode = nwords;
    d.registerTypes = types; d.registerCount = registerCount;
    d.constKinds = kinds; d.nconsts = nconsts;
    d.nparams = nparams; d.paramNonnull = nonnull;
    VerifyResult r = verifyFunction(d, al);

    if (r.ok()) {
        /* independent re-derivation of what the interpreter relies on */
        uint8_t *start = (uint8_t *)calloc(nwords + 1, 1);
        size_t programCounter = 0;
        uint16_t last = 0;
        while (programCounter < nwords) {
            Inst in;
            uint32_t n = instructionDecode(code + programCounter, nwords - programCounter, &in);
            REQUIRE(n != 0);
            start[programCounter] = 1;
            const RegOpInfo &oi = operationTable[in.op];
            if (oi.cls != InstClass::CALL) {
                const Operand ops[3] = { oi.a, oi.b, oi.c };
                const uint32_t registers[3] = { in.a, in.b, in.c };
                for (int i = 0; i < 3; i++)
                    if (ops[i].present()) {
                        REQUIRE(registers[i] < registerCount);
                        REQUIRE(typeAccepts(ops[i], types[registers[i]]));
                    }
            } else {
                REQUIRE(in.callee < registerCount && types[in.callee] == IRType::any);
                for (uint32_t i = 0; i < in.argumentCount; i++)
                    REQUIRE(instructionArgument(in, i) < registerCount);
            }
            if (oi.kconst != ConstKind::none) {
                REQUIRE(in.k < nconsts);
                REQUIRE(kinds[in.k] == oi.kconst);
            }
            last = in.op;
            programCounter += n;
        }
        REQUIRE(programCounter == nwords);
        REQUIRE(operationTable[last].flags & RF_TERM);
        programCounter = 0;
        while (programCounter < nwords) {
            Inst in;
            uint32_t n = instructionDecode(code + programCounter, nwords - programCounter, &in);
            if (operationTable[in.op].flags & RF_BRANCH) {
                int64_t t = (int64_t)programCounter + n + in.imm;
                REQUIRE(t >= 0 && (uint64_t)t < nwords && start[t]);
            }
            programCounter += n;
        }
        free(start);
    }
    free(code);
    return 0;
}
