/* libFuzzer target for the stack bytecode to register IR conversion
   (src/compiler/stack2reg.h).
   Input: nargs, nlocals, number of closure variables, then the stack bytecode.
   Oracle: whatever the converter accepts must encode and must be accepted by
   the load-time verifier. Anything else aborts. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "compiler/stack2reg.h"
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
    if (size < 4)
        return 0;
    S2RInput in;
    memset(&in, 0, sizeof(in));
    in.nargs = data[0] % 8;
    in.nlocals = data[1] % 8;
    in.nvar_refs = data[2] % 6;
    uint32_t atoms[6] = { 1, 2, 3, 4, 5, 6 };
    in.var_ref_atoms = atoms;
    in.atom_length = 7;
    in.code = data + 3;
    in.len = size - 3;
    if (in.len > 4096)
        in.len = 4096;

    IRFunc f;
    f.init(al);
    S2RResult res;
    if (stack2reg(in, &f, &res)) {
        uint32_t *words = NULL, nwords = 0;
        REQUIRE(f.encode(&words, &nwords));
        ConstKind kinds[64];
        ConstKind *kp = kinds;
        ConstKind *heap = NULL;
        if (f.nconsts > 64) {
            heap = (ConstKind *)malloc(f.nconsts * sizeof(ConstKind));
            REQUIRE(heap);
            kp = heap;
        }
        for (uint32_t i = 0; i < f.nconsts; i++)
            kp[i] = f.consts[i].kind;
        RegFuncDesc d;
        memset(&d, 0, sizeof(d));
        d.code = words;
        d.ncode = nwords;
        d.reg_types = f.reg_types;
        d.nregs = f.nregs;
        d.const_kinds = kp;
        d.nconsts = f.nconsts;
        d.nparams = res.nparams;
        RegVerifyResult vr = reg_verify(d, al);
        REQUIRE(vr.ok());
        free(heap);
        ir_free_words(al, words);
    }
    f.destroy();
    return 0;
}
