/* Register IR: builder checks, encoding, decoding round trip (src/compiler/ir.h) */
#include <stdio.h>
#include <string.h>
#include "compiler/ir.h"
#include "vm/reginst.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

/* decode the whole word array, appending each disassembled line to out */
static bool disasm_all(const uint32_t *w, uint32_t n, char *out, size_t size)
{
    size_t pc = 0, len = 0;
    out[0] = 0;
    while (pc < n) {
        RegInst in;
        uint32_t k = reg_decode(w + pc, n - pc, &in);
        if (!k)
            return false;
        char line[256];
        reg_disasm(in, pc, line, sizeof(line));
        len += snprintf(out + len, size - len, "%s\n", line);
        pc += k;
    }
    return true;
}

static void test_sum_loop(void)
{
    IRFunc f;
    f.init(ir_default_allocator);
    uint32_t n = f.new_reg(RegType::i32), acc = f.new_reg(RegType::i32), i = f.new_reg(RegType::i32);
    uint32_t top = f.new_label(), done = f.new_label();
    f.emit_imm(RegOp::ldi_i32, acc, IR_NO_REG, 0);
    f.emit_imm(RegOp::ldi_i32, i, IR_NO_REG, 0);
    f.bind(top);
    f.emit_jump(RegOp::jge_i32, i, n, done);
    f.emit(RegOp::add_i32, acc, acc, i);
    f.emit_imm(RegOp::addi_i32, i, i, 1);
    f.emit_jump(RegOp::jmp, IR_NO_REG, IR_NO_REG, top);
    f.bind(done);
    f.emit(RegOp::ret_i32, acc);
    CHECK(f.ok());

    uint32_t *w = NULL, nw = 0;
    CHECK(f.encode(&w, &nw));
    char text[1024];
    CHECK(disasm_all(w, nw, text, sizeof(text)));
    const char *expect =
        "ldi_i32 r1, #0\n"
        "ldi_i32 r2, #0\n"
        "jge_i32 r2, r0, ->12\n"   /* the loop exit is the ret at word 12 */
        "add_i32 r1, r1, r2\n"
        "addi_i32 r2, r2, #1\n"
        "jmp ->4\n"
        "ret_i32 r1\n";
    if (strcmp(text, expect)) {
        printf("got:\n%s\nexpected:\n%s\n", text, expect);
        failures++;
    }
    ir_free_words(ir_default_allocator, w);
    f.destroy();
}

static void test_type_checks(void)
{
    IRFunc f;
    f.init(ir_default_allocator);
    uint32_t a = f.new_reg(RegType::i32), b = f.new_reg(RegType::f64);
    CHECK(!f.emit(RegOp::add_i32, a, a, b));   /* f64 where i32 is required */
    CHECK(!f.ok());
    CHECK(!f.emit(RegOp::nop));                /* sticky failure */
    f.destroy();

    f.init(ir_default_allocator);
    a = f.new_reg(RegType::i32);
    CHECK(!f.emit(RegOp::add_i32, a, a));      /* missing operand */
    f.destroy();

    f.init(ir_default_allocator);
    a = f.new_reg(RegType::i32);
    CHECK(!f.emit(RegOp::mov_i32, a, a, a));   /* extra operand */
    f.destroy();

    f.init(ir_default_allocator);
    a = f.new_reg(RegType::i32);
    CHECK(!f.emit(RegOp::mov_i32, 99, a));     /* register out of range */
    f.destroy();

    f.init(ir_default_allocator);
    a = f.new_reg(RegType::any);
    uint32_t k = f.add_const(ConstKind::f64, 0);
    CHECK(!f.emit_k(RegOp::ldk_any, a, IR_NO_REG, k)); /* wrong constant kind */
    f.destroy();

    f.init(ir_default_allocator);
    CHECK(!f.emit_jump(RegOp::jmp, IR_NO_REG, IR_NO_REG, 3)); /* unknown label */
    f.destroy();
}

static void test_encode_errors(void)
{
    uint32_t *w; uint32_t nw;
    IRFunc f;
    f.init(ir_default_allocator);
    CHECK(!f.encode(&w, &nw));                 /* empty */
    f.destroy();

    f.init(ir_default_allocator);
    uint32_t a = f.new_reg(RegType::i32);
    f.emit_imm(RegOp::ldi_i32, a, IR_NO_REG, 1);
    CHECK(!f.encode(&w, &nw));                 /* falls off the end */
    f.destroy();

    f.init(ir_default_allocator);
    uint32_t l = f.new_label();
    f.emit(RegOp::retvoid);
    f.emit_jump(RegOp::jmp, IR_NO_REG, IR_NO_REG, l);
    CHECK(!f.encode(&w, &nw));                 /* unbound label */
    f.destroy();

    f.init(ir_default_allocator);
    l = f.new_label();
    f.emit_jump(RegOp::jmp, IR_NO_REG, IR_NO_REG, l);
    f.bind(l);                                  /* bound after the last instruction */
    CHECK(!f.encode(&w, &nw));
    f.destroy();

    f.init(ir_default_allocator);
    l = f.new_label();
    f.bind(l);
    CHECK(!f.bind(l));                          /* bound twice */
    f.destroy();
}

static void test_wide_and_call(void)
{
    IRFunc f;
    f.init(ir_default_allocator);
    uint32_t r[300];
    for (int i = 0; i < 300; i++)
        r[i] = f.new_reg(i < 290 ? RegType::any : RegType::i32);
    uint32_t fn = f.add_const(ConstKind::func, 7);
    uint32_t at = f.add_const(ConstKind::atom, 5);
    f.emit(RegOp::mov_any, r[1], r[2]);                    /* narrow */
    f.emit(RegOp::mov_any, r[1], r[289]);                  /* wide: r289 */
    uint32_t args[5] = { r[3], r[4], r[5], r[6], r[7] };
    f.emit_call(RegOp::call, r[0], r[1], IR_NO_REG, args, 5);
    f.emit_call(RegOp::callm, r[0], r[1], r[2], args, 2);
    f.emit_call(RegOp::calld, r[0], r[1], IR_NO_REG, args, 1, fn);
    f.emit_call(RegOp::tailcall, IR_NO_REG, r[1], IR_NO_REG, NULL, 0);
    f.emit_k(RegOp::getf_any, r[1], r[2], at);             /* inline cache word */
    f.emit(RegOp::ret_any, r[1]);
    CHECK(f.ok());
    uint32_t *w; uint32_t nw;
    CHECK(f.encode(&w, &nw));
    char text[2048];
    CHECK(disasm_all(w, nw, text, sizeof(text)));
    const char *expect =
        "mov_any r1, r2\n"
        "mov_any.w r1, r289\n"
        "call r0, r1 (r3, r4, r5, r6, r7)\n"
        "callm r0, r1 this=r2 (r3, r4)\n"
        "calld r0, r1 k0 (r3)\n"
        "tailcall r1 ()\n"
        "getf_any r1, r2, k1 ;ic\n"
        "ret_any r1\n";
    if (strcmp(text, expect)) {
        printf("got:\n%s\nexpected:\n%s\n", text, expect);
        failures++;
    }
    ir_free_words(ir_default_allocator, w);
    f.destroy();

    /* a typed call argument is rejected for a generic call but fine for a direct one */
    f.init(ir_default_allocator);
    uint32_t c = f.new_reg(RegType::any), x = f.new_reg(RegType::i32), d = f.new_reg(RegType::any);
    CHECK(!f.emit_call(RegOp::call, d, c, IR_NO_REG, &x, 1));
    f.destroy();
    f.init(ir_default_allocator);
    c = f.new_reg(RegType::any); x = f.new_reg(RegType::i32); d = f.new_reg(RegType::any);
    uint32_t k = f.add_const(ConstKind::func, 1);
    CHECK(f.emit_call(RegOp::calld, d, c, IR_NO_REG, &x, 1, k));
    f.destroy();
}

static void test_decoder_hardening(void)
{
    RegInst in;
    uint32_t w[8];

    /* every prefix of a valid instruction is rejected, never over-read */
    uint32_t n = reg_encode(w, RegOp::jlt_i32, false, 1, 2, 0, -3, 0, 0, 0, NULL, 0);
    CHECK(n == 2);
    CHECK(reg_decode(w, 2, &in) == 2 && in.imm == -3 && in.a == 1 && in.b == 2);
    CHECK(reg_decode(w, 1, &in) == 0);
    CHECK(reg_decode(w, 0, &in) == 0);

    /* undefined opcode */
    w[0] = (uint32_t)RegOp::count;
    CHECK(reg_decode(w, 1, &in) == 0);
    w[0] = 0x7fff;
    CHECK(reg_decode(w, 1, &in) == 0);

    /* reserved bits: B on a one-register class, A on nop, wide on jmp */
    w[0] = (uint32_t)RegOp::ret_i32 | (1u << 16) | (1u << 24);
    CHECK(reg_decode(w, 1, &in) == 0);
    w[0] = (uint32_t)RegOp::nop | (1u << 16);
    CHECK(reg_decode(w, 1, &in) == 0);
    w[0] = (uint32_t)RegOp::jmp | REG_OP_WIDE; w[1] = 0; w[2] = 0;
    CHECK(reg_decode(w, 3, &in) == 0);

    /* narrow C word with bits above 8 */
    n = reg_encode(w, RegOp::add_i32, false, 1, 2, 3, 0, 0, 0, 0, NULL, 0);
    CHECK(reg_decode(w, n, &in) == n);
    w[1] = 0x100;
    CHECK(reg_decode(w, n, &in) == 0);

    /* call: this register only for callm, padding of the last argument word */
    uint32_t args[2] = { 3, 4 };
    n = reg_encode(w, RegOp::call, false, 1, 0, 0, 0, 0, 2, 0, args, 2);
    CHECK(reg_decode(w, n, &in) == n && in.argc == 2 && reg_inst_arg(in, 1) == 4);
    w[1] |= 1u << 8;                           /* this register on a plain call */
    CHECK(reg_decode(w, n, &in) == 0);
    w[1] &= ~(1u << 8);
    w[2] |= 7u << 16;                          /* nonzero padding */
    CHECK(reg_decode(w, n, &in) == 0);

    /* argc larger than the words available */
    n = reg_encode(w, RegOp::call, false, 1, 0, 0, 0, 0, 2, 0, args, 2);
    w[0] = (w[0] & 0x00ffffffu) | (200u << 24);
    CHECK(reg_decode(w, n, &in) == 0);
}

int main(void)
{
    test_sum_loop();
    test_type_checks();
    test_encode_errors();
    test_wide_and_call();
    test_decoder_hardening();
    printf("%s\n", failures ? "IR FAILED" : "ir OK");
    return failures != 0;
}
