/* Consistency checks of the register VM instruction table (src/vm/opcode.h) */
#include <stdio.h>
#include <string.h>
#include "vm/opcode.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

int main(void)
{
    int bad = reg_op_table_check();
    if (bad)
        printf("bad table row %d (%s)\n", bad - 1, reg_op_table[bad - 1].name);
    CHECK(bad == 0);

    /* lengths: fixed part, wide form, call arguments, inline cache */
    CHECK(reg_inst_words((uint16_t)IROp::nop, 0) == 1);
    CHECK(reg_inst_words((uint16_t)IROp::mov_i32, 0) == 1);
    CHECK(reg_inst_words((uint16_t)IROp::add_i32, 0) == 2);
    CHECK(reg_inst_words((uint16_t)IROp::add_i32 | REG_OP_WIDE, 0) == 3);
    CHECK(reg_inst_words((uint16_t)IROp::jlt_i32, 0) == 2);
    CHECK(reg_inst_words((uint16_t)IROp::getf_any, 0) == 3); /* + inline cache */
    CHECK(reg_inst_words((uint16_t)IROp::call, 0) == 2);
    CHECK(reg_inst_words((uint16_t)IROp::call, 4) == 3);
    CHECK(reg_inst_words((uint16_t)IROp::call, 5) == 4);
    CHECK(reg_inst_words((uint16_t)IROp::call | REG_OP_WIDE, 5) == 6);

    /* undefined opcodes have length 0 (caller bounds check) */
    CHECK(reg_inst_words((uint16_t)IROp::count, 0) == 0);
    CHECK(reg_inst_words(0x7fff, 0) == 0);
    CHECK(!reg_op_valid((uint16_t)IROp::count));
    CHECK(reg_op_valid((uint16_t)IROp::count - 1));

    /* a few properties the verifier relies on */
    CHECK(reg_op_info((uint16_t)IROp::jmp).flags & RF_TERM);
    CHECK(reg_op_info((uint16_t)IROp::ret_i32).flags & RF_TERM);
    CHECK(!(reg_op_info((uint16_t)IROp::jlt_i32).flags & RF_TERM));
    CHECK(reg_op_info((uint16_t)IROp::take_ref).b.role == OperandRole::take);
    CHECK(reg_op_info((uint16_t)IROp::add_f64).a.type == IRType::f64);
    CHECK(reg_type_is_counted(reg_op_info((uint16_t)IROp::box_ref).a.type));
    CHECK(!reg_type_is_counted(reg_op_info((uint16_t)IROp::box_f64).b.type));
    CHECK(strcmp(reg_op_info((uint16_t)IROp::getf_ref).name, "getf_ref") == 0);

    printf("%d opcodes, %s\n", (int)IROp::count, failures ? "FAILED" : "opcode OK");
    return failures != 0;
}
