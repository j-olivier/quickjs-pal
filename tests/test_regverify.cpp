/* Register VM load-time verifier (src/vm/regverify.h) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "compiler/ir.h"
#include "vm/reginst.h"
#include "vm/regverify.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

struct Built {
    IRFunc f;
    uint32_t *words = NULL, nwords = 0;
    ConstKind kinds[16];
    uint8_t nonnull[16];
    uint32_t nparams = 0;
    bool use_nonnull = false;

    Built() { f.init(ir_default_allocator); memset(nonnull, 0, sizeof(nonnull)); }
    ~Built() { if (words) ir_free_words(ir_default_allocator, words); f.destroy(); }
    bool build()
    {
        for (uint32_t i = 0; i < f.nconsts && i < 16; i++)
            kinds[i] = f.consts[i].kind;
        return f.encode(&words, &nwords);
    }
    /* write the function in the input format of tests/fuzz/fuzz_regverify.cpp */
    void write_seed(const char *path)
    {
        FILE *fp = fopen(path, "wb");
        if (!fp)
            return;
        fputc((int)f.nregs, fp); fputc((int)f.nconsts, fp); fputc((int)nparams, fp);
        for (uint32_t i = 0; i < f.nregs; i++)
            fputc((int)f.reg_types[i] - 1, fp);
        for (uint32_t i = 0; i < f.nconsts; i++)
            fputc((int)kinds[i] - 1, fp);
        for (uint32_t i = 0; i < nparams; i++)
            fputc(use_nonnull ? nonnull[i] : 0, fp);
        fwrite(words, 4, nwords, fp);
        fclose(fp);
    }
    RegVerifyResult verify(const uint32_t *w = NULL, size_t n = 0)
    {
        RegFuncDesc d;
        d.code = w ? w : words;
        d.ncode = w ? n : nwords;
        d.reg_types = f.reg_types;
        d.nregs = f.nregs;
        d.const_kinds = kinds;
        d.nconsts = f.nconsts;
        d.nparams = nparams;
        d.param_nonnull = use_nonnull ? nonnull : NULL;
        return reg_verify(d, ir_default_allocator);
    }
};

static const char *seed_dir;
static int seed_count;
static void seed(Built &b)
{
    if (!seed_dir)
        return;
    char path[512];
    snprintf(path, sizeof(path), "%s/seed%d.bin", seed_dir, seed_count++);
    b.write_seed(path);
}

static void test_valid_and_structure(void)
{
    Built b;
    uint32_t n = b.f.new_reg(RegType::i32), acc = b.f.new_reg(RegType::i32), i = b.f.new_reg(RegType::i32);
    b.nparams = 1;
    uint32_t top = b.f.new_label(), done = b.f.new_label();
    b.f.emit_imm(RegOp::ldi_i32, acc, IR_NO_REG, 0);
    b.f.emit_imm(RegOp::ldi_i32, i, IR_NO_REG, 0);
    b.f.bind(top);
    b.f.emit_jump(RegOp::jge_i32, i, n, done);
    b.f.emit(RegOp::add_i32, acc, acc, i);
    b.f.emit_imm(RegOp::addi_i32, i, i, 1);
    b.f.emit_jump(RegOp::jmp, IR_NO_REG, IR_NO_REG, top);
    b.f.bind(done);
    b.f.emit(RegOp::ret_i32, acc);
    CHECK(b.build());
    CHECK(b.verify().ok());

    /* the loop exit lands on the ret: cutting it off leaves a jump past the end; an extra tail word is not an instruction */
    CHECK(b.verify(b.words, b.nwords - 1).error == RegVerifyError::jump_target);
    uint32_t *w = (uint32_t *)malloc((b.nwords + 1) * 4);
    memcpy(w, b.words, b.nwords * 4);
    w[b.nwords] = 0xffffu;
    CHECK(b.verify(w, b.nwords + 1).error == RegVerifyError::decode);

    /* register out of range: patch the C operand of add_i32 (word 7) */
    memcpy(w, b.words, b.nwords * 4);
    w[7] = 9;
    CHECK(b.verify(w, b.nwords).error == RegVerifyError::operand_range);

    /* a jump into the middle of a 2-word instruction */
    memcpy(w, b.words, b.nwords * 4);
    w[11] = (uint32_t)(int32_t)(-5);           /* jmp -> word 7: second word of add */
    RegVerifyResult r = b.verify(w, b.nwords);
    CHECK(r.error == RegVerifyError::jump_target);
    w[11] = 1000;                              /* far outside */
    CHECK(b.verify(w, b.nwords).error == RegVerifyError::jump_target);
    w[11] = (uint32_t)(int32_t)(-100000);
    CHECK(b.verify(w, b.nwords).error == RegVerifyError::jump_target);

    /* code with no terminator falls off the end */
    CHECK(b.verify(b.words, b.nwords - 1).error == RegVerifyError::jump_target);
    uint32_t nop[2];
    uint32_t k = reg_encode(nop, RegOp::nop, false, 0, 0, 0, 0, 0, 0, 0, NULL, 0);
    CHECK(k == 1);
    RegFuncDesc d;
    memset(&d, 0, sizeof(d));
    d.code = nop; d.ncode = 1;
    CHECK(reg_verify(d, ir_default_allocator).error == RegVerifyError::fall_off_end);
    free(w);
}

static void test_types_consts_calls(void)
{
    /* wrong register type in the encoded code (builder would refuse it) */
    Built b;
    uint32_t a = b.f.new_reg(RegType::i32), c = b.f.new_reg(RegType::i32), x = b.f.new_reg(RegType::f64);
    b.f.emit(RegOp::add_i32, a, a, c);
    b.f.emit(RegOp::ret_i32, a);
    CHECK(b.build());
    CHECK(b.verify().ok());
    uint32_t w[8];
    memcpy(w, b.words, b.nwords * 4);
    w[1] = x;                                  /* C operand now an f64 register */
    CHECK(b.verify(w, b.nwords).error == RegVerifyError::operand_type);

    /* constants: out of range and wrong kind */
    Built k;
    uint32_t r = k.f.new_reg(RegType::any);
    uint32_t kf = k.f.add_const(ConstKind::value, 1);
    k.f.emit_k(RegOp::ldk_any, r, IR_NO_REG, kf);
    k.f.emit(RegOp::ret_any, r);
    CHECK(k.build() && k.verify().ok());
    uint32_t w2[8];
    memcpy(w2, k.words, k.nwords * 4);
    w2[1] = 5;
    CHECK(k.verify(w2, k.nwords).error == RegVerifyError::const_range);
    k.kinds[0] = ConstKind::atom;
    CHECK(k.verify().error == RegVerifyError::const_kind);

    /* inline cache word must be zero; wide forms must be needed */
    Built g;
    uint32_t o = g.f.new_reg(RegType::any), p = g.f.new_reg(RegType::any);
    uint32_t at = g.f.add_const(ConstKind::atom, 3);
    g.f.emit_k(RegOp::getf_any, o, p, at);
    g.f.emit(RegOp::ret_any, o);
    CHECK(g.build() && g.verify().ok());
    uint32_t w3[8];
    memcpy(w3, g.words, g.nwords * 4);
    w3[2] = 1;
    CHECK(g.verify(w3, g.nwords).error == RegVerifyError::ic_nonzero);
    uint32_t wide[8];
    uint32_t n = reg_encode(wide, RegOp::ret_any, true, 0, 0, 0, 0, 0, 0, 0, NULL, 0);
    RegFuncDesc d;
    memset(&d, 0, sizeof(d));
    RegType t[1] = { RegType::any };
    d.code = wide; d.ncode = n; d.reg_types = t; d.nregs = 1;
    CHECK(reg_verify(d, ir_default_allocator).error == RegVerifyError::noncanonical);

    /* calls: any registers only, and a direct call takes any type */
    Built cl;
    uint32_t callee = cl.f.new_reg(RegType::any), dst = cl.f.new_reg(RegType::any);
    uint32_t arg = cl.f.new_reg(RegType::any), ty = cl.f.new_reg(RegType::i32);
    uint32_t fk = cl.f.add_const(ConstKind::func, 1);
    cl.f.emit_call(RegOp::call, dst, callee, IR_NO_REG, &arg, 1);
    cl.f.emit_call(RegOp::calld, dst, callee, IR_NO_REG, &ty, 1, fk);
    cl.f.emit(RegOp::ret_any, dst);
    CHECK(cl.build() && cl.verify().ok());
    seed(cl);
    uint32_t cw[16];
    memcpy(cw, cl.words, cl.nwords * 4);
    cw[2] = (cw[2] & ~0xffu) | ty;             /* argument of the plain call: i32 */
    CHECK(cl.verify(cw, cl.nwords).error == RegVerifyError::call_operand);
}

static void test_null_flow(void)
{
    /* dereferencing a parameter that is not known non-null */
    {
        Built b;
        uint32_t o = b.f.new_reg(RegType::ref), v = b.f.new_reg(RegType::i32);
        b.nparams = 1;
        uint32_t fk = b.f.add_const(ConstKind::field, 0);
        b.f.emit_k(RegOp::getf_i32, v, o, fk);
        b.f.emit(RegOp::ret_i32, v);
        CHECK(b.build());
        CHECK(b.verify().error == RegVerifyError::null_deref);
        b.use_nonnull = true;
        b.nonnull[0] = 1;                      /* the caller guarantees it */
        CHECK(b.verify().ok());
    }
    /* guarded by jnull_ref */
    {
        Built b;
        uint32_t o = b.f.new_reg(RegType::ref), v = b.f.new_reg(RegType::i32);
        b.nparams = 1;
        uint32_t fk = b.f.add_const(ConstKind::field, 0);
        uint32_t isnull = b.f.new_label();
        b.f.emit_jump(RegOp::jnull_ref, o, IR_NO_REG, isnull);
        b.f.emit_k(RegOp::getf_i32, v, o, fk);
        b.f.emit(RegOp::ret_i32, v);
        b.f.bind(isnull);
        b.f.emit_imm(RegOp::ldi_i32, v, IR_NO_REG, 0);
        b.f.emit(RegOp::ret_i32, v);
        CHECK(b.build());
        CHECK(b.verify().ok());
        seed(b);
    }
    /* dereferencing on the null branch is rejected */
    {
        Built b;
        uint32_t o = b.f.new_reg(RegType::ref), v = b.f.new_reg(RegType::i32);
        b.nparams = 1;
        uint32_t fk = b.f.add_const(ConstKind::field, 0);
        uint32_t isnull = b.f.new_label();
        b.f.emit_jump(RegOp::jnull_ref, o, IR_NO_REG, isnull);
        b.f.emit_imm(RegOp::ldi_i32, v, IR_NO_REG, 0);
        b.f.emit(RegOp::ret_i32, v);
        b.f.bind(isnull);
        b.f.emit_k(RegOp::getf_i32, v, o, fk);
        b.f.emit(RegOp::ret_i32, v);
        CHECK(b.build());
        CHECK(b.verify().error == RegVerifyError::null_deref);
    }
    /* new_inst is non-null; ld_null_ref and getf_ref results are not */
    {
        Built b;
        uint32_t o = b.f.new_reg(RegType::ref), p = b.f.new_reg(RegType::ref), v = b.f.new_reg(RegType::i32);
        uint32_t ck = b.f.add_const(ConstKind::cls, 0), fk = b.f.add_const(ConstKind::field, 0);
        b.f.emit_k(RegOp::new_inst, o, IR_NO_REG, ck);
        b.f.emit_k(RegOp::getf_i32, v, o, fk);            /* fine */
        b.f.emit_k(RegOp::getf_ref, p, o, fk);            /* p may be null */
        b.f.emit_k(RegOp::getf_i32, v, p, fk);            /* rejected */
        b.f.emit(RegOp::ret_i32, v);
        CHECK(b.build());
        RegVerifyResult r = b.verify();
        CHECK(r.error == RegVerifyError::null_deref && r.pc == 6);
    }
    /* take empties the source, mov copies the fact */
    {
        Built b;
        uint32_t o = b.f.new_reg(RegType::ref), p = b.f.new_reg(RegType::ref), v = b.f.new_reg(RegType::i32);
        uint32_t ck = b.f.add_const(ConstKind::cls, 0), fk = b.f.add_const(ConstKind::field, 0);
        b.f.emit_k(RegOp::new_inst, o, IR_NO_REG, ck);
        b.f.emit(RegOp::mov_ref, p, o);
        b.f.emit_k(RegOp::getf_i32, v, p, fk);            /* fine */
        b.f.emit(RegOp::take_ref, p, o);
        b.f.emit_k(RegOp::getf_i32, v, p, fk);            /* fine: moved from a non-null */
        b.f.emit_k(RegOp::getf_i32, v, o, fk);            /* o was taken */
        b.f.emit(RegOp::ret_i32, v);
        CHECK(b.build());
        RegVerifyResult r = b.verify();
        CHECK(r.error == RegVerifyError::null_deref);
    }
    /* a join where only one path proved non-null, and a loop */
    {
        Built b;
        uint32_t o = b.f.new_reg(RegType::ref), c = b.f.new_reg(RegType::boolean), v = b.f.new_reg(RegType::i32);
        b.nparams = 2;
        uint32_t ck = b.f.add_const(ConstKind::cls, 0), fk = b.f.add_const(ConstKind::field, 0);
        uint32_t join = b.f.new_label();
        b.f.emit_jump(RegOp::jtrue_boolean, c, IR_NO_REG, join);    /* o stays unproven */
        b.f.emit_k(RegOp::new_inst, o, IR_NO_REG, ck);
        b.f.bind(join);
        b.f.emit_k(RegOp::getf_i32, v, o, fk);
        b.f.emit(RegOp::ret_i32, v);
        CHECK(b.build());
        CHECK(b.verify().error == RegVerifyError::null_deref);
    }
    {
        Built b;
        uint32_t o = b.f.new_reg(RegType::ref), v = b.f.new_reg(RegType::i32);
        b.nparams = 1;
        b.use_nonnull = true;
        b.nonnull[0] = 1;
        uint32_t cond = b.f.new_reg(RegType::boolean);
        uint32_t fk = b.f.add_const(ConstKind::field, 0), top = b.f.new_label();
        b.f.bind(top);
        b.f.emit_k(RegOp::getf_i32, v, o, fk);
        b.f.emit_jump(RegOp::jtrue_boolean, cond, IR_NO_REG, top);
        b.f.emit(RegOp::ret_i32, v);
        CHECK(b.build());
        CHECK(b.verify().ok());
    }
}

/* random corruption of valid code must never crash or hang the verifier */
static void test_mutation(void)
{
    Built b;
    uint32_t o = b.f.new_reg(RegType::ref), v = b.f.new_reg(RegType::i32), c = b.f.new_reg(RegType::any);
    uint32_t d = b.f.new_reg(RegType::any);
    b.nparams = 2;
    uint32_t ck = b.f.add_const(ConstKind::cls, 0), fk = b.f.add_const(ConstKind::field, 0);
    uint32_t top = b.f.new_label(), out = b.f.new_label();
    uint32_t args[2] = { c, d };
    b.f.bind(top);
    b.f.emit_jump(RegOp::jnull_ref, o, IR_NO_REG, out);
    b.f.emit_k(RegOp::getf_i32, v, o, fk);
    b.f.emit_call(RegOp::callm, d, c, d, args, 2);
    b.f.emit_k(RegOp::new_inst, o, IR_NO_REG, ck);
    b.f.emit_jump(RegOp::jmp, IR_NO_REG, IR_NO_REG, top);
    b.f.bind(out);
    b.f.emit(RegOp::ret_i32, v);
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
            uint32_t pos = (seed >> 8) % b.nwords;
            seed = seed * 1664525u + 1013904223u;
            if (seed & 1)
                w[pos] ^= 1u << ((seed >> 8) % 32);
            else
                w[pos] = seed;
        }
        seed = seed * 1664525u + 1013904223u;
        size_t n = (seed % 8 == 0) ? (seed >> 4) % (b.nwords + 1) : b.nwords;
        RegVerifyResult r = b.verify(w, n);
        if (r.ok())
            accepted++;
    }
    CHECK(accepted > 0);
    printf("mutations accepted: %d of 200000\n", accepted);
}

int main(int argc, char **argv)
{
    if (argc > 1)
        seed_dir = argv[1];   /* optional: write fuzz seeds there */
    test_valid_and_structure();
    test_types_consts_calls();
    test_null_flow();
    test_mutation();
    printf("%s\n", failures ? "VERIFY FAILED" : "regverify OK");
    return failures != 0;
}
