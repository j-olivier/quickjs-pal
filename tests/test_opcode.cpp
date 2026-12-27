/* Consistency checks of the register VM instruction table (src/vm/opcode.h) */
#include <stdio.h>
#include <string.h>
#include "vm/opcode.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

int main(void)
{
    int bad = operationTableCheck();
    if (bad)
        printf("bad table row %d (%s)\n", bad - 1, operationTable[bad - 1].name);
    CHECK(bad == 0);

    /* lengths: fixed part, wide form, call arguments, inline cache */
    CHECK(instructionWords((uint16_t)IROp::nop, 0) == 1);
    CHECK(instructionWords((uint16_t)IROp::mov_i32, 0) == 1);
    CHECK(instructionWords((uint16_t)IROp::add_i32, 0) == 2);
    CHECK(instructionWords((uint16_t)IROp::add_i32 | REG_OP_WIDE, 0) == 3);
    CHECK(instructionWords((uint16_t)IROp::jlt_i32, 0) == 2);
    CHECK(instructionWords((uint16_t)IROp::getf_any, 0) == 3); /* + inline cache */
    CHECK(instructionWords((uint16_t)IROp::call, 0) == 2);
    CHECK(instructionWords((uint16_t)IROp::call, 4) == 3);
    CHECK(instructionWords((uint16_t)IROp::call, 5) == 4);
    CHECK(instructionWords((uint16_t)IROp::call | REG_OP_WIDE, 5) == 6);

    /* undefined opcodes have length 0 (caller bounds check) */
    CHECK(instructionWords((uint16_t)IROp::count, 0) == 0);
    CHECK(instructionWords(0x7fff, 0) == 0);
    CHECK(!operationValid((uint16_t)IROp::count));
    CHECK(operationValid((uint16_t)IROp::count - 1));

    /* a few properties the verifier relies on */
    CHECK(op_info((uint16_t)IROp::jmp).flags & RF_TERM);
    CHECK(op_info((uint16_t)IROp::ret_i32).flags & RF_TERM);
    CHECK(!(op_info((uint16_t)IROp::jlt_i32).flags & RF_TERM));
    CHECK(op_info((uint16_t)IROp::take_ref).b.role == OperandRole::take);
    CHECK(op_info((uint16_t)IROp::add_f64).a.type == IRType::f64);
    CHECK(typeIsCounted(op_info((uint16_t)IROp::box_ref).a.type));
    CHECK(!typeIsCounted(op_info((uint16_t)IROp::box_f64).b.type));
    CHECK(strcmp(op_info((uint16_t)IROp::getf_ref).name, "getf_ref") == 0);

    printf("%d opcodes, %s\n", (int)IROp::count, failures ? "FAILED" : "opcode OK");
    return failures != 0;
}
