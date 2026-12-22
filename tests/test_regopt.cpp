/* Register IR optimiser: copy propagation (src/compiler/regopt.h) */
#include <stdio.h>
#include <string.h>
#include "compiler/regopt.h"
#include "vm/reginst.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

/* registers: 0 = local v, 1 = local w (fixed); 2.. = stack slots */
struct Fx {
    IRFunc f;
    uint32_t r[8];
    Fx() {
        f.init(ir_default_allocator);
        for (int i = 0; i < 8; i++)
            r[i] = f.new_reg(RegType::any);
    }
    ~Fx() { f.destroy(); }
};

static uint8_t no_capture[2] = {0, 0};

static void dump(const IRFunc &f)
{
    for (uint32_t i = 0; i < f.ninsts; i++) {
        char b[160];
        ir_dump_inst(f, i, b, sizeof(b));
        printf("  %s\n", b);
    }
}

static void test_basic_copy(void)
{
    Fx x;
    IRFunc &f = x.f;
    /* S2 = v; S3 = S2 + w; return S3 */
    f.emit(RegOp::mov_any, x.r[2], x.r[0]);
    f.emit(RegOp::add_any, x.r[3], x.r[2], x.r[1]);
    f.emit(RegOp::ret_any, x.r[3]);
    OptInput in = {2, no_capture};
    OptStats st;
    CHECK(ir_copy_propagate(&f, in, &st));
    CHECK(f.ninsts == 2);
    CHECK(f.insts[0].op == (uint16_t)RegOp::add_any);
    CHECK(f.insts[0].b == x.r[0]);
    CHECK(st.removed == 1 && st.replaced == 1);
}

static void test_captured_is_untouched(void)
{
    Fx x;
    IRFunc &f = x.f;
    f.emit(RegOp::mov_any, x.r[2], x.r[0]);
    f.emit(RegOp::add_any, x.r[3], x.r[2], x.r[1]);
    f.emit(RegOp::ret_any, x.r[3]);
    uint8_t cap[2] = {1, 0};
    OptInput in = {2, cap};
    OptStats st;
    CHECK(ir_copy_propagate(&f, in, &st));
    CHECK(f.ninsts == 3);
    CHECK(f.insts[1].b == x.r[2]);
}

static void test_write_to_source_invalidates(void)
{
    Fx x;
    IRFunc &f = x.f;
    /* S2 = v; v++; S3 = S2 + w   (S2 must keep the old v) */
    f.emit(RegOp::mov_any, x.r[2], x.r[0]);
    f.emit(RegOp::inc_any, x.r[0], x.r[0]);
    f.emit(RegOp::add_any, x.r[3], x.r[2], x.r[1]);
    f.emit(RegOp::ret_any, x.r[3]);
    OptInput in = {2, no_capture};
    CHECK(ir_copy_propagate(&f, in, NULL));
    CHECK(f.ninsts == 4);
    CHECK(f.insts[2].b == x.r[2]);
}

static void test_label_resets(void)
{
    Fx x;
    IRFunc &f = x.f;
    uint32_t L = f.new_label();
    /* S2 = v; L: S3 = S2 + w; jump-if S3 -> L; return S3 */
    f.emit(RegOp::mov_any, x.r[2], x.r[0]);
    f.bind(L);
    f.emit(RegOp::add_any, x.r[3], x.r[2], x.r[1]);
    f.emit_jump(RegOp::jtrue_any, x.r[3], IR_NO_REG, L);
    f.emit(RegOp::ret_any, x.r[3]);
    OptInput in = {2, no_capture};
    CHECK(ir_copy_propagate(&f, in, NULL));
    CHECK(f.ninsts == 4);
    CHECK(f.insts[1].b == x.r[2]);
}

static void test_take_of_copy(void)
{
    Fx x;
    IRFunc &f = x.f;
    /* S2 = v; w = take S2   becomes   w = v */
    f.emit(RegOp::mov_any, x.r[2], x.r[0]);
    f.emit(RegOp::take_any, x.r[1], x.r[2]);
    f.emit(RegOp::ret_any, x.r[1]);
    uint8_t cap[2] = {0, 1}; /* w is captured: the write must stay */
    OptInput in = {2, cap};
    CHECK(ir_copy_propagate(&f, in, NULL));
    if (f.ninsts != 2)
        dump(f);
    CHECK(f.ninsts == 2);
    CHECK(f.insts[0].op == (uint16_t)RegOp::mov_any);
    CHECK(f.insts[0].a == x.r[1] && f.insts[0].b == x.r[0]);
}

static void test_dead_across_branch(void)
{
    Fx x;
    IRFunc &f = x.f;
    uint32_t L = f.new_label();
    /* S2 = v; if (v) goto L; S2 = w; L: return S2  -- S2 live at L, copy kept */
    f.emit(RegOp::mov_any, x.r[2], x.r[0]);
    f.emit_jump(RegOp::jtrue_any, x.r[0], IR_NO_REG, L);
    f.emit(RegOp::mov_any, x.r[2], x.r[1]);
    f.bind(L);
    f.emit(RegOp::ret_any, x.r[2]);
    OptInput in = {2, no_capture};
    CHECK(ir_copy_propagate(&f, in, NULL));
    CHECK(f.ninsts == 4);
    uint32_t *w; uint32_t n;
    CHECK(f.encode(&w, &n));
    ir_free_words(f.al, w);
}

static void test_call_operands(void)
{
    Fx x;
    IRFunc &f = x.f;
    uint32_t args[2] = {x.r[3], x.r[1]};
    /* S2 = v; S3 = w; S4 = call S2(S3, w) */
    f.emit(RegOp::mov_any, x.r[2], x.r[0]);
    f.emit(RegOp::mov_any, x.r[3], x.r[1]);
    f.emit_call(RegOp::call, x.r[4], x.r[2], IR_NO_REG, args, 2);
    f.emit(RegOp::ret_any, x.r[4]);
    OptInput in = {2, no_capture};
    OptStats st;
    CHECK(ir_copy_propagate(&f, in, &st));
    if (f.ninsts != 2)
        dump(f);
    CHECK(f.ninsts == 2);
    CHECK(f.insts[0].callee == x.r[0]);
    CHECK(f.args[f.insts[0].args_off] == x.r[1]);
    uint32_t *w; uint32_t n;
    CHECK(f.encode(&w, &n));
    ir_free_words(f.al, w);
}

int main(void)
{
    test_basic_copy();
    test_captured_is_untouched();
    test_write_to_source_invalidates();
    test_label_resets();
    test_take_of_copy();
    test_dead_across_branch();
    test_call_operands();
    if (failures) {
        printf("%d failures\n", failures);
        return 1;
    }
    printf("regopt OK\n");
    return 0;
}
