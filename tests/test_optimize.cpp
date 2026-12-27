/* Register IR optimiser: copy propagation (src/compiler/optimize.h) */
#include <stdio.h>
#include <string.h>
#include "compiler/optimize.h"
#include "vm/inst.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

/* registers: 0 = local v, 1 = local w (fixed); 2.. = stack slots */
struct Fx {
    IRFunc f;
    uint32_t r[8];
    Fx() {
        f.initialize(irDefaultAllocator);
        for (int i = 0; i < 8; i++)
            r[i] = f.newRegister(IRType::any);
    }
    ~Fx() { f.destroy(); }
};

static uint8_t noCapture[2] = {0, 0};

static void dump(const IRFunc &f)
{
    for (uint32_t i = 0; i < f.ninsts; i++) {
        char b[160];
        irDumpInstruction(f, i, b, sizeof(b));
        printf("  %s\n", b);
    }
}

static void testBasicCopy(void)
{
    Fx x;
    IRFunc &f = x.f;
    /* S2 = v; S3 = S2 + w; return S3 */
    f.emit(IROp::mov_any, x.r[2], x.r[0]);
    f.emit(IROp::add_any, x.r[3], x.r[2], x.r[1]);
    f.emit(IROp::ret_any, x.r[3]);
    OptInput in = {2, noCapture};
    OptStats st;
    CHECK(irCopyPropagate(&f, in, &st));
    CHECK(f.ninsts == 2);
    CHECK(f.instructions[0].op == (uint16_t)IROp::add_any);
    CHECK(f.instructions[0].b == x.r[0]);
    CHECK(st.removed == 1 && st.replaced == 1);
}

static void testCapturedIsUntouched(void)
{
    Fx x;
    IRFunc &f = x.f;
    f.emit(IROp::mov_any, x.r[2], x.r[0]);
    f.emit(IROp::add_any, x.r[3], x.r[2], x.r[1]);
    f.emit(IROp::ret_any, x.r[3]);
    uint8_t cap[2] = {1, 0};
    OptInput in = {2, cap};
    OptStats st;
    CHECK(irCopyPropagate(&f, in, &st));
    CHECK(f.ninsts == 3);
    CHECK(f.instructions[1].b == x.r[2]);
}

static void testWriteToSourceInvalidates(void)
{
    Fx x;
    IRFunc &f = x.f;
    /* S2 = v; v++; S3 = S2 + w   (S2 must keep the old v) */
    f.emit(IROp::mov_any, x.r[2], x.r[0]);
    f.emit(IROp::inc_any, x.r[0], x.r[0]);
    f.emit(IROp::add_any, x.r[3], x.r[2], x.r[1]);
    f.emit(IROp::ret_any, x.r[3]);
    OptInput in = {2, noCapture};
    CHECK(irCopyPropagate(&f, in, NULL));
    CHECK(f.ninsts == 4);
    CHECK(f.instructions[2].b == x.r[2]);
}

static void testLabelResets(void)
{
    Fx x;
    IRFunc &f = x.f;
    uint32_t L = f.newLabel();
    /* S2 = v; L: S3 = S2 + w; jump-if S3 -> L; return S3 */
    f.emit(IROp::mov_any, x.r[2], x.r[0]);
    f.bind(L);
    f.emit(IROp::add_any, x.r[3], x.r[2], x.r[1]);
    f.emit_jump(IROp::jtrue_any, x.r[3], IR_NO_REG, L);
    f.emit(IROp::ret_any, x.r[3]);
    OptInput in = {2, noCapture};
    CHECK(irCopyPropagate(&f, in, NULL));
    CHECK(f.ninsts == 4);
    CHECK(f.instructions[1].b == x.r[2]);
}

static void testTakeOfCopy(void)
{
    Fx x;
    IRFunc &f = x.f;
    /* S2 = v; w = take S2   becomes   w = v */
    f.emit(IROp::mov_any, x.r[2], x.r[0]);
    f.emit(IROp::take_any, x.r[1], x.r[2]);
    f.emit(IROp::ret_any, x.r[1]);
    uint8_t cap[2] = {0, 1}; /* w is captured: the write must stay */
    OptInput in = {2, cap};
    CHECK(irCopyPropagate(&f, in, NULL));
    if (f.ninsts != 2)
        dump(f);
    CHECK(f.ninsts == 2);
    CHECK(f.instructions[0].op == (uint16_t)IROp::mov_any);
    CHECK(f.instructions[0].a == x.r[1] && f.instructions[0].b == x.r[0]);
}

static void testDeadAcrossBranch(void)
{
    Fx x;
    IRFunc &f = x.f;
    uint32_t L = f.newLabel();
    /* S2 = v; if (v) goto L; S2 = w; L: return S2  -- S2 live at L, copy kept */
    f.emit(IROp::mov_any, x.r[2], x.r[0]);
    f.emit_jump(IROp::jtrue_any, x.r[0], IR_NO_REG, L);
    f.emit(IROp::mov_any, x.r[2], x.r[1]);
    f.bind(L);
    f.emit(IROp::ret_any, x.r[2]);
    OptInput in = {2, noCapture};
    CHECK(irCopyPropagate(&f, in, NULL));
    CHECK(f.ninsts == 4);
    uint32_t *w; uint32_t n;
    CHECK(f.encode(&w, &n));
    irFreeWords(f.al, w);
}

static void testCallOperands(void)
{
    Fx x;
    IRFunc &f = x.f;
    uint32_t arguments[2] = {x.r[3], x.r[1]};
    /* S2 = v; S3 = w; S4 = call S2(S3, w) */
    f.emit(IROp::mov_any, x.r[2], x.r[0]);
    f.emit(IROp::mov_any, x.r[3], x.r[1]);
    f.emitCall(IROp::call, x.r[4], x.r[2], IR_NO_REG, arguments, 2);
    f.emit(IROp::ret_any, x.r[4]);
    OptInput in = {2, noCapture};
    OptStats st;
    CHECK(irCopyPropagate(&f, in, &st));
    if (f.ninsts != 2)
        dump(f);
    CHECK(f.ninsts == 2);
    CHECK(f.instructions[0].callee == x.r[0]);
    CHECK(f.arguments[f.instructions[0].argumentsOff] == x.r[1]);
    uint32_t *w; uint32_t n;
    CHECK(f.encode(&w, &n));
    irFreeWords(f.al, w);
}

int main(void)
{
    testBasicCopy();
    testCapturedIsUntouched();
    testWriteToSourceInvalidates();
    testLabelResets();
    testTakeOfCopy();
    testDeadAcrossBranch();
    testCallOperands();
    if (failures) {
        printf("%d failures\n", failures);
        return 1;
    }
    printf("optimize OK\n");
    return 0;
}
