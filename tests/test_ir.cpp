/* Register IR: builder checks, encoding, decoding round trip (src/compiler/ir.h) */
#include <stdio.h>
#include <string.h>
#include "compiler/ir.h"
#include "vm/inst.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

/* decode the whole word array, appending each disassembled line to out */
static bool disasmAll(const uint32_t *w, uint32_t n, char *out, size_t size)
{
    size_t programCounter = 0, length = 0;
    out[0] = 0;
    while (programCounter < n) {
        Inst in;
        uint32_t k = instructionDecode(w + programCounter, n - programCounter, &in);
        if (!k)
            return false;
        char line[256];
        disasm(in, programCounter, line, sizeof(line));
        length += snprintf(out + length, size - length, "%s\n", line);
        programCounter += k;
    }
    return true;
}

static void testSumLoop(void)
{
    IRFunc f;
    f.initialize(irDefaultAllocator);
    uint32_t n = f.newRegister(IRType::i32), acc = f.newRegister(IRType::i32), i = f.newRegister(IRType::i32);
    uint32_t top = f.newLabel(), done = f.newLabel();
    f.emitImm(IROp::ldi_i32, acc, IR_NO_REG, 0);
    f.emitImm(IROp::ldi_i32, i, IR_NO_REG, 0);
    f.bind(top);
    f.emit_jump(IROp::jge_i32, i, n, done);
    f.emit(IROp::add_i32, acc, acc, i);
    f.emitImm(IROp::addi_i32, i, i, 1);
    f.emit_jump(IROp::jmp, IR_NO_REG, IR_NO_REG, top);
    f.bind(done);
    f.emit(IROp::ret_i32, acc);
    CHECK(f.ok());

    uint32_t *w = NULL, nw = 0;
    CHECK(f.encode(&w, &nw));
    char text[1024];
    CHECK(disasmAll(w, nw, text, sizeof(text)));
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
    irFreeWords(irDefaultAllocator, w);
    f.destroy();
}

static void testTypeChecks(void)
{
    IRFunc f;
    f.initialize(irDefaultAllocator);
    uint32_t a = f.newRegister(IRType::i32), b = f.newRegister(IRType::f64);
    CHECK(!f.emit(IROp::add_i32, a, a, b));   /* f64 where i32 is required */
    CHECK(!f.ok());
    CHECK(!f.emit(IROp::nop));                /* sticky failure */
    f.destroy();

    f.initialize(irDefaultAllocator);
    a = f.newRegister(IRType::i32);
    CHECK(!f.emit(IROp::add_i32, a, a));      /* missing operand */
    f.destroy();

    f.initialize(irDefaultAllocator);
    a = f.newRegister(IRType::i32);
    CHECK(!f.emit(IROp::mov_i32, a, a, a));   /* extra operand */
    f.destroy();

    f.initialize(irDefaultAllocator);
    a = f.newRegister(IRType::i32);
    CHECK(!f.emit(IROp::mov_i32, 99, a));     /* register out of range */
    f.destroy();

    f.initialize(irDefaultAllocator);
    a = f.newRegister(IRType::any);
    uint32_t k = f.add_const(ConstKind::f64, 0);
    CHECK(!f.emitK(IROp::ldk_any, a, IR_NO_REG, k)); /* wrong constant kind */
    f.destroy();

    f.initialize(irDefaultAllocator);
    CHECK(!f.emit_jump(IROp::jmp, IR_NO_REG, IR_NO_REG, 3)); /* unknown label */
    f.destroy();
}

static void testEncodeErrors(void)
{
    uint32_t *w; uint32_t nw;
    IRFunc f;
    f.initialize(irDefaultAllocator);
    CHECK(!f.encode(&w, &nw));                 /* empty */
    f.destroy();

    f.initialize(irDefaultAllocator);
    uint32_t a = f.newRegister(IRType::i32);
    f.emitImm(IROp::ldi_i32, a, IR_NO_REG, 1);
    CHECK(!f.encode(&w, &nw));                 /* falls off the end */
    f.destroy();

    f.initialize(irDefaultAllocator);
    uint32_t l = f.newLabel();
    f.emit(IROp::retvoid);
    f.emit_jump(IROp::jmp, IR_NO_REG, IR_NO_REG, l);
    CHECK(!f.encode(&w, &nw));                 /* unbound label */
    f.destroy();

    f.initialize(irDefaultAllocator);
    l = f.newLabel();
    f.emit_jump(IROp::jmp, IR_NO_REG, IR_NO_REG, l);
    f.bind(l);                                  /* bound after the last instruction */
    CHECK(!f.encode(&w, &nw));
    f.destroy();

    f.initialize(irDefaultAllocator);
    l = f.newLabel();
    f.bind(l);
    CHECK(!f.bind(l));                          /* bound twice */
    f.destroy();
}

static void testWideAndCall(void)
{
    IRFunc f;
    f.initialize(irDefaultAllocator);
    uint32_t r[300];
    for (int i = 0; i < 300; i++)
        r[i] = f.newRegister(i < 290 ? IRType::any : IRType::i32);
    uint32_t function = f.add_const(ConstKind::func, 7);
    uint32_t at = f.add_const(ConstKind::atom, 5);
    f.emit(IROp::mov_any, r[1], r[2]);                    /* narrow */
    f.emit(IROp::mov_any, r[1], r[289]);                  /* wide: r289 */
    uint32_t arguments[5] = { r[3], r[4], r[5], r[6], r[7] };
    f.emitCall(IROp::call, r[0], r[1], IR_NO_REG, arguments, 5);
    f.emitCall(IROp::callm, r[0], r[1], r[2], arguments, 2);
    f.emitCall(IROp::calld, r[0], r[1], IR_NO_REG, arguments, 1, function);
    f.emitCall(IROp::tailcall, IR_NO_REG, r[1], IR_NO_REG, NULL, 0);
    f.emitK(IROp::getf_any, r[1], r[2], at);             /* inline cache word */
    f.emit(IROp::ret_any, r[1]);
    CHECK(f.ok());
    uint32_t *w; uint32_t nw;
    CHECK(f.encode(&w, &nw));
    char text[2048];
    CHECK(disasmAll(w, nw, text, sizeof(text)));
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
    irFreeWords(irDefaultAllocator, w);
    f.destroy();

    /* a typed call argument is rejected for a generic call but fine for a direct one */
    f.initialize(irDefaultAllocator);
    uint32_t c = f.newRegister(IRType::any), x = f.newRegister(IRType::i32), d = f.newRegister(IRType::any);
    CHECK(!f.emitCall(IROp::call, d, c, IR_NO_REG, &x, 1));
    f.destroy();
    f.initialize(irDefaultAllocator);
    c = f.newRegister(IRType::any); x = f.newRegister(IRType::i32); d = f.newRegister(IRType::any);
    uint32_t k = f.add_const(ConstKind::func, 1);
    CHECK(f.emitCall(IROp::calld, d, c, IR_NO_REG, &x, 1, k));
    f.destroy();
}

static void testDecoderHardening(void)
{
    Inst in;
    uint32_t w[8];

    /* every prefix of a valid instruction is rejected, never over-read */
    uint32_t n = instructionEncode(w, IROp::jlt_i32, false, 1, 2, 0, -3, 0, 0, 0, NULL, 0);
    CHECK(n == 2);
    CHECK(instructionDecode(w, 2, &in) == 2 && in.imm == -3 && in.a == 1 && in.b == 2);
    CHECK(instructionDecode(w, 1, &in) == 0);
    CHECK(instructionDecode(w, 0, &in) == 0);

    /* undefined opcode */
    w[0] = (uint32_t)IROp::count;
    CHECK(instructionDecode(w, 1, &in) == 0);
    w[0] = 0x7fff;
    CHECK(instructionDecode(w, 1, &in) == 0);

    /* reserved bits: B on a one-register class, A on nop, wide on jmp */
    w[0] = (uint32_t)IROp::ret_i32 | (1u << 16) | (1u << 24);
    CHECK(instructionDecode(w, 1, &in) == 0);
    w[0] = (uint32_t)IROp::nop | (1u << 16);
    CHECK(instructionDecode(w, 1, &in) == 0);
    w[0] = (uint32_t)IROp::jmp | REG_OP_WIDE; w[1] = 0; w[2] = 0;
    CHECK(instructionDecode(w, 3, &in) == 0);

    /* narrow C word with bits above 8 */
    n = instructionEncode(w, IROp::add_i32, false, 1, 2, 3, 0, 0, 0, 0, NULL, 0);
    CHECK(instructionDecode(w, n, &in) == n);
    w[1] = 0x100;
    CHECK(instructionDecode(w, n, &in) == 0);

    /* call: this register only for callm, padding of the last argument word */
    uint32_t arguments[2] = { 3, 4 };
    n = instructionEncode(w, IROp::call, false, 1, 0, 0, 0, 0, 2, 0, arguments, 2);
    CHECK(instructionDecode(w, n, &in) == n && in.argumentCount == 2 && instructionArgument(in, 1) == 4);
    w[1] |= 1u << 8;                           /* this register on a plain call */
    CHECK(instructionDecode(w, n, &in) == 0);
    w[1] &= ~(1u << 8);
    w[2] |= 7u << 16;                          /* nonzero padding */
    CHECK(instructionDecode(w, n, &in) == 0);

    /* argc larger than the words available */
    n = instructionEncode(w, IROp::call, false, 1, 0, 0, 0, 0, 2, 0, arguments, 2);
    w[0] = (w[0] & 0x00ffffffu) | (200u << 24);
    CHECK(instructionDecode(w, n, &in) == 0);
}

int main(void)
{
    testSumLoop();
    testTypeChecks();
    testEncodeErrors();
    testWideAndCall();
    testDecoderHardening();
    printf("%s\n", failures ? "IR FAILED" : "ir OK");
    return failures != 0;
}
