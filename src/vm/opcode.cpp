/*
 * Register VM instruction description tables (see opcode.h).
 */
#include "vm/opcode.h"

#define RD(t) reg_def<IRType::t>()
#define RU(t) reg_use<IRType::t>()
#define RT(t) reg_take<IRType::t>()
#define RNO   Operand()

const RegOpInfo reg_op_table[(size_t)IROp::count] = {
#define REGOP(id, cls, flags, kconst, a, b, c) \
    { #id, InstClass::cls, (uint16_t)(flags), ConstKind::kconst, a, b, c },
#include "opcode-table.h"
#undef REGOP
};

static_assert((size_t)IROp::count < REG_OP_WIDE, "opcodes must leave bit 15 for the wide form");

/* returns 0 if the row is consistent, else a non-zero reason */
static constexpr int row_check(const RegOpInfo &oi)
{
    int n = reg_class_reg_operands(oi.cls);
    const Operand ops[3] = { oi.a, oi.b, oi.c };
    for (int i = 0; i < 3; i++) {
        bool want = i < n;
        /* a CALL has an optional destination (tailcall has none) */
        if (oi.cls == InstClass::CALL && i == 0)
            want = ops[i].present();
        if (ops[i].present() != want)
            return 1;
        if (ops[i].present() && ops[i].type == IRType::none)
            return 2;
    }
    bool has_const = oi.cls == InstClass::RK || oi.cls == InstClass::RRK;
    if (has_const && oi.kconst == ConstKind::none)
        return 3;
    if (!has_const && oi.cls != InstClass::CALL && oi.kconst != ConstKind::none)
        return 4;
    bool has_jump = oi.cls == InstClass::J || oi.cls == InstClass::RJ ||
                    oi.cls == InstClass::RRJ;
    if (has_jump != ((oi.flags & RF_BRANCH) != 0))
        return 5;
    if (oi.cls == InstClass::CALL && !(oi.flags & RF_CALL))
        return 6;
    if (oi.cls != InstClass::CALL && (oi.flags & RF_CALL))
        return 7;
    return 0;
}

int reg_op_table_check(void)
{
    for (size_t i = 0; i < (size_t)IROp::count; i++) {
        const RegOpInfo &oi = reg_op_table[i];
        if (!oi.name || row_check(oi))
            return (int)i + 1;
        /* names are unique */
        for (size_t j = 0; j < i; j++) {
            const char *p = reg_op_table[j].name, *q = oi.name;
            while (*p && *p == *q) { p++; q++; }
            if (*p == *q)
                return (int)i + 1;
        }
    }
    return 0;
}
