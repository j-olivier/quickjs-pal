/* Register VM load-time verifier (src/vm/verify.h) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "compiler/ir.h"
#include "vm/inst.h"
#include "vm/verify.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

struct Built {
    IRFunc f;
    uint32_t *words = NULL, nwords = 0;
    ConstKind kinds[16];
    uint8_t nonnull[16];
    uint32_t nparams = 0;
    bool useNonnull = false;

    Built() { f.initialize(irDefaultAllocator); memset(nonnull, 0, sizeof(nonnull)); }
    ~Built() { if (words) irFreeWords(irDefaultAllocator, words); f.destroy(); }
    bool build()
    {
        for (uint32_t i = 0; i < f.nconsts && i < 16; i++)
            kinds[i] = f.consts[i].kind;
        return f.encode(&words, &nwords);
    }
    /* write the function in the input format of tests/fuzz/fuzz_verify.cpp */
    void writeSeed(const char *path)
    {
        FILE *fp = fopen(path, "wb");
        if (!fp)
            return;
        fputc((int)f.registerCount, fp); fputc((int)f.nconsts, fp); fputc((int)nparams, fp);
        for (uint32_t i = 0; i < f.registerCount; i++)
            fputc((int)f.registerTypes[i] - 1, fp);
        for (uint32_t i = 0; i < f.nconsts; i++)
            fputc((int)kinds[i] - 1, fp);
        for (uint32_t i = 0; i < nparams; i++)
            fputc(useNonnull ? nonnull[i] : 0, fp);
        fwrite(words, 4, nwords, fp);
        fclose(fp);
    }
    VerifyResult verify(const uint32_t *w = NULL, size_t n = 0)
    {
        FuncDesc d;
        d.code = w ? w : words;
        d.ncode = w ? n : nwords;
        d.registerTypes = f.registerTypes;
        d.registerCount = f.registerCount;
        d.constKinds = kinds;
        d.nconsts = f.nconsts;
        d.nparams = nparams;
        d.paramNonnull = useNonnull ? nonnull : NULL;
        return verifyFunction(d, irDefaultAllocator);
    }
};

static const char *seedDirectory;
static int seedCount;
static void seed(Built &b)
{
    if (!seedDirectory)
        return;
    char path[512];
    snprintf(path, sizeof(path), "%s/seed%d.bin", seedDirectory, seedCount++);
    b.writeSeed(path);
}

static void testValidAndStructure(void)
{
    Built b;
    uint32_t n = b.f.newRegister(IRType::i32), acc = b.f.newRegister(IRType::i32), i = b.f.newRegister(IRType::i32);
    b.nparams = 1;
    uint32_t top = b.f.newLabel(), done = b.f.newLabel();
    b.f.emitImm(IROp::ldi_i32, acc, IR_NO_REG, 0);
    b.f.emitImm(IROp::ldi_i32, i, IR_NO_REG, 0);
    b.f.bind(top);
    b.f.emit_jump(IROp::jge_i32, i, n, done);
    b.f.emit(IROp::add_i32, acc, acc, i);
    b.f.emitImm(IROp::addi_i32, i, i, 1);
    b.f.emit_jump(IROp::jmp, IR_NO_REG, IR_NO_REG, top);
    b.f.bind(done);
    b.f.emit(IROp::ret_i32, acc);
    CHECK(b.build());
    CHECK(b.verify().ok());

    /* the loop exit lands on the ret: cutting it off leaves a jump past the end; an extra tail word is not an instruction */
    CHECK(b.verify(b.words, b.nwords - 1).error == VerifyError::jump_target);
    uint32_t *w = (uint32_t *)malloc((b.nwords + 1) * 4);
    memcpy(w, b.words, b.nwords * 4);
    w[b.nwords] = 0xffffu;
    CHECK(b.verify(w, b.nwords + 1).error == VerifyError::decode);

    /* register out of range: patch the C operand of add_i32 (word 7) */
    memcpy(w, b.words, b.nwords * 4);
    w[7] = 9;
    CHECK(b.verify(w, b.nwords).error == VerifyError::operandRange);

    /* a jump into the middle of a 2-word instruction */
    memcpy(w, b.words, b.nwords * 4);
    w[11] = (uint32_t)(int32_t)(-5);           /* jmp -> word 7: second word of add */
    VerifyResult r = b.verify(w, b.nwords);
    CHECK(r.error == VerifyError::jump_target);
    w[11] = 1000;                              /* far outside */
    CHECK(b.verify(w, b.nwords).error == VerifyError::jump_target);
    w[11] = (uint32_t)(int32_t)(-100000);
    CHECK(b.verify(w, b.nwords).error == VerifyError::jump_target);

    /* code with no terminator falls off the end */
    CHECK(b.verify(b.words, b.nwords - 1).error == VerifyError::jump_target);
    uint32_t nop[2];
    uint32_t k = instructionEncode(nop, IROp::nop, false, 0, 0, 0, 0, 0, 0, 0, NULL, 0);
    CHECK(k == 1);
    FuncDesc d;
    memset(&d, 0, sizeof(d));
    d.code = nop; d.ncode = 1;
    CHECK(verifyFunction(d, irDefaultAllocator).error == VerifyError::fallOffEnd);
    free(w);
}

static void testTypesConstsCalls(void)
{
    /* wrong register type in the encoded code (builder would refuse it) */
    Built b;
    uint32_t a = b.f.newRegister(IRType::i32), c = b.f.newRegister(IRType::i32), x = b.f.newRegister(IRType::f64);
    b.f.emit(IROp::add_i32, a, a, c);
    b.f.emit(IROp::ret_i32, a);
    CHECK(b.build());
    CHECK(b.verify().ok());
    uint32_t w[8];
    memcpy(w, b.words, b.nwords * 4);
    w[1] = x;                                  /* C operand now an f64 register */
    CHECK(b.verify(w, b.nwords).error == VerifyError::operand_type);

    /* constants: out of range and wrong kind */
    Built k;
    uint32_t r = k.f.newRegister(IRType::any);
    uint32_t kf = k.f.add_const(ConstKind::value, 1);
    k.f.emitK(IROp::ldk_any, r, IR_NO_REG, kf);
    k.f.emit(IROp::ret_any, r);
    CHECK(k.build() && k.verify().ok());
    uint32_t w2[8];
    memcpy(w2, k.words, k.nwords * 4);
    w2[1] = 5;
    CHECK(k.verify(w2, k.nwords).error == VerifyError::constRange);
    k.kinds[0] = ConstKind::atom;
    CHECK(k.verify().error == VerifyError::constKind);

    /* inline cache word must be zero; wide forms must be needed */
    Built g;
    uint32_t o = g.f.newRegister(IRType::any), p = g.f.newRegister(IRType::any);
    uint32_t at = g.f.add_const(ConstKind::atom, 3);
    g.f.emitK(IROp::getf_any, o, p, at);
    g.f.emit(IROp::ret_any, o);
    CHECK(g.build() && g.verify().ok());
    uint32_t w3[8];
    memcpy(w3, g.words, g.nwords * 4);
    w3[2] = 1;
    CHECK(g.verify(w3, g.nwords).error == VerifyError::inlineCacheNonzero);
    uint32_t wide[8];
    uint32_t n = instructionEncode(wide, IROp::ret_any, true, 0, 0, 0, 0, 0, 0, 0, NULL, 0);
    FuncDesc d;
    memset(&d, 0, sizeof(d));
    IRType t[1] = { IRType::any };
    d.code = wide; d.ncode = n; d.registerTypes = t; d.registerCount = 1;
    CHECK(verifyFunction(d, irDefaultAllocator).error == VerifyError::noncanonical);

    /* calls: any registers only, and a direct call takes any type */
    Built cl;
    uint32_t callee = cl.f.newRegister(IRType::any), destination = cl.f.newRegister(IRType::any);
    uint32_t argument = cl.f.newRegister(IRType::any), ty = cl.f.newRegister(IRType::i32);
    uint32_t fk = cl.f.add_const(ConstKind::func, 1);
    cl.f.emitCall(IROp::call, destination, callee, IR_NO_REG, &argument, 1);
    cl.f.emitCall(IROp::calld, destination, callee, IR_NO_REG, &ty, 1, fk);
    cl.f.emit(IROp::ret_any, destination);
    CHECK(cl.build() && cl.verify().ok());
    seed(cl);
    uint32_t cw[16];
    memcpy(cw, cl.words, cl.nwords * 4);
    cw[2] = (cw[2] & ~0xffu) | ty;             /* argument of the plain call: i32 */
    CHECK(cl.verify(cw, cl.nwords).error == VerifyError::callOperand);
}

static void testNullFlow(void)
{
    /* dereferencing a parameter that is not known non-null */
    {
        Built b;
        uint32_t o = b.f.newRegister(IRType::ref), v = b.f.newRegister(IRType::i32);
        b.nparams = 1;
        uint32_t fk = b.f.add_const(ConstKind::field, 0);
        b.f.emitK(IROp::getf_i32, v, o, fk);
        b.f.emit(IROp::ret_i32, v);
        CHECK(b.build());
        CHECK(b.verify().error == VerifyError::nullDeref);
        b.useNonnull = true;
        b.nonnull[0] = 1;                      /* the caller guarantees it */
        CHECK(b.verify().ok());
    }
    /* guarded by jnull_ref */
    {
        Built b;
        uint32_t o = b.f.newRegister(IRType::ref), v = b.f.newRegister(IRType::i32);
        b.nparams = 1;
        uint32_t fk = b.f.add_const(ConstKind::field, 0);
        uint32_t isnull = b.f.newLabel();
        b.f.emit_jump(IROp::jnull_ref, o, IR_NO_REG, isnull);
        b.f.emitK(IROp::getf_i32, v, o, fk);
        b.f.emit(IROp::ret_i32, v);
        b.f.bind(isnull);
        b.f.emitImm(IROp::ldi_i32, v, IR_NO_REG, 0);
        b.f.emit(IROp::ret_i32, v);
        CHECK(b.build());
        CHECK(b.verify().ok());
        seed(b);
    }
    /* dereferencing on the null branch is rejected */
    {
        Built b;
        uint32_t o = b.f.newRegister(IRType::ref), v = b.f.newRegister(IRType::i32);
        b.nparams = 1;
        uint32_t fk = b.f.add_const(ConstKind::field, 0);
        uint32_t isnull = b.f.newLabel();
        b.f.emit_jump(IROp::jnull_ref, o, IR_NO_REG, isnull);
        b.f.emitImm(IROp::ldi_i32, v, IR_NO_REG, 0);
        b.f.emit(IROp::ret_i32, v);
        b.f.bind(isnull);
        b.f.emitK(IROp::getf_i32, v, o, fk);
        b.f.emit(IROp::ret_i32, v);
        CHECK(b.build());
        CHECK(b.verify().error == VerifyError::nullDeref);
    }
    /* new_inst is non-null; ld_null_ref and getf_ref results are not */
    {
        Built b;
        uint32_t o = b.f.newRegister(IRType::ref), p = b.f.newRegister(IRType::ref), v = b.f.newRegister(IRType::i32);
        uint32_t ck = b.f.add_const(ConstKind::cls, 0), fk = b.f.add_const(ConstKind::field, 0);
        b.f.emitK(IROp::new_inst, o, IR_NO_REG, ck);
        b.f.emitK(IROp::getf_i32, v, o, fk);            /* fine */
        b.f.emitK(IROp::getf_ref, p, o, fk);            /* p may be null */
        b.f.emitK(IROp::getf_i32, v, p, fk);            /* rejected */
        b.f.emit(IROp::ret_i32, v);
        CHECK(b.build());
        VerifyResult r = b.verify();
        CHECK(r.error == VerifyError::nullDeref && r.programCounter == 6);
    }
    /* take empties the source, mov copies the fact */
    {
        Built b;
        uint32_t o = b.f.newRegister(IRType::ref), p = b.f.newRegister(IRType::ref), v = b.f.newRegister(IRType::i32);
        uint32_t ck = b.f.add_const(ConstKind::cls, 0), fk = b.f.add_const(ConstKind::field, 0);
        b.f.emitK(IROp::new_inst, o, IR_NO_REG, ck);
        b.f.emit(IROp::mov_ref, p, o);
        b.f.emitK(IROp::getf_i32, v, p, fk);            /* fine */
        b.f.emit(IROp::take_ref, p, o);
        b.f.emitK(IROp::getf_i32, v, p, fk);            /* fine: moved from a non-null */
        b.f.emitK(IROp::getf_i32, v, o, fk);            /* o was taken */
        b.f.emit(IROp::ret_i32, v);
        CHECK(b.build());
        VerifyResult r = b.verify();
        CHECK(r.error == VerifyError::nullDeref);
    }
    /* a join where only one path proved non-null, and a loop */
    {
        Built b;
        uint32_t o = b.f.newRegister(IRType::ref), c = b.f.newRegister(IRType::boolean), v = b.f.newRegister(IRType::i32);
        b.nparams = 2;
        uint32_t ck = b.f.add_const(ConstKind::cls, 0), fk = b.f.add_const(ConstKind::field, 0);
        uint32_t join = b.f.newLabel();
        b.f.emit_jump(IROp::jtrue_boolean, c, IR_NO_REG, join);    /* o stays unproven */
        b.f.emitK(IROp::new_inst, o, IR_NO_REG, ck);
        b.f.bind(join);
        b.f.emitK(IROp::getf_i32, v, o, fk);
        b.f.emit(IROp::ret_i32, v);
        CHECK(b.build());
        CHECK(b.verify().error == VerifyError::nullDeref);
    }
    {
        Built b;
        uint32_t o = b.f.newRegister(IRType::ref), v = b.f.newRegister(IRType::i32);
        b.nparams = 1;
        b.useNonnull = true;
        b.nonnull[0] = 1;
        uint32_t condition = b.f.newRegister(IRType::boolean);
        uint32_t fk = b.f.add_const(ConstKind::field, 0), top = b.f.newLabel();
        b.f.bind(top);
        b.f.emitK(IROp::getf_i32, v, o, fk);
        b.f.emit_jump(IROp::jtrue_boolean, condition, IR_NO_REG, top);
        b.f.emit(IROp::ret_i32, v);
        CHECK(b.build());
        CHECK(b.verify().ok());
    }
}

/* random corruption of valid code must never crash or hang the verifier */
static void testMutation(void)
{
    Built b;
    uint32_t o = b.f.newRegister(IRType::ref), v = b.f.newRegister(IRType::i32), c = b.f.newRegister(IRType::any);
    uint32_t d = b.f.newRegister(IRType::any);
    b.nparams = 2;
    uint32_t ck = b.f.add_const(ConstKind::cls, 0), fk = b.f.add_const(ConstKind::field, 0);
    uint32_t top = b.f.newLabel(), out = b.f.newLabel();
    uint32_t arguments[2] = { c, d };
    b.f.bind(top);
    b.f.emit_jump(IROp::jnull_ref, o, IR_NO_REG, out);
    b.f.emitK(IROp::getf_i32, v, o, fk);
    b.f.emitCall(IROp::callm, d, c, d, arguments, 2);
    b.f.emitK(IROp::new_inst, o, IR_NO_REG, ck);
    b.f.emit_jump(IROp::jmp, IR_NO_REG, IR_NO_REG, top);
    b.f.bind(out);
    b.f.emit(IROp::ret_i32, v);
    CHECK(b.build());
    CHECK(b.verify().ok());
    uint32_t w[64];
    uint32_t seed = 12345;
    int accepted = 0;
    for (int it = 0; it < 200000; it++) {
        memcpy(w, b.words, b.nwords * 4);
        int nmut = 1 + (int)(seed % 3);
        for (int m = 0; m < nmut; m++) {
            seed = seed * 1664525u + 1013904223u;
            uint32_t position = (seed >> 8) % b.nwords;
            seed = seed * 1664525u + 1013904223u;
            if (seed & 1)
                w[position] ^= 1u << ((seed >> 8) % 32);
            else
                w[position] = seed;
        }
        seed = seed * 1664525u + 1013904223u;
        size_t n = (seed % 8 == 0) ? (seed >> 4) % (b.nwords + 1) : b.nwords;
        VerifyResult r = b.verify(w, n);
        if (r.ok())
            accepted++;
    }
    CHECK(accepted > 0);
    printf("mutations accepted: %d of 200000\n", accepted);
}

int main(int argumentCount, char **argumentValues)
{
    if (argumentCount > 1)
        seedDirectory = argumentValues[1];   /* optional: write fuzz seeds there */
    testValidAndStructure();
    testTypesConstsCalls();
    testNullFlow();
    testMutation();
    printf("%s\n", failures ? "VERIFY FAILED" : "verify OK");
    return failures != 0;
}
