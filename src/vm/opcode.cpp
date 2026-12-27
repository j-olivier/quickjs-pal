/*
 * Register VM instruction description tables (see opcode.h).
 */
#include "vm/opcode.h"

#define RD(t) registerDefinition<IRType::t>()
#define RU(t) registerUse<IRType::t>()
#define RT(t) registerTake<IRType::t>()
#define RNO   Operand()

const RegOpInfo operationTable[(size_t)IROp::count] = {
#define REGOP(id, cls, flags, kconst, a, b, c) \
    { #id, InstClass::cls, (uint16_t)(flags), ConstKind::kconst, a, b, c },
#include "opcode-table.h"
#undef REGOP
};

static_assert((size_t)IROp::count < REG_OP_WIDE, "opcodes must leave bit 15 for the wide form");

/* returns 0 if the row is consistent, else a non-zero reason */
static constexpr int rowCheck(const RegOpInfo &oi)
{
    int n = classRegisterOperands(oi.cls);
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
    bool hasConst = oi.cls == InstClass::RK || oi.cls == InstClass::RRK;
    if (hasConst && oi.kconst == ConstKind::none)
        return 3;
    if (!hasConst && oi.cls != InstClass::CALL && oi.kconst != ConstKind::none)
        return 4;
    bool hasJump = oi.cls == InstClass::J || oi.cls == InstClass::RJ ||
                    oi.cls == InstClass::RRJ;
    if (hasJump != ((oi.flags & RF_BRANCH) != 0))
        return 5;
    if (oi.cls == InstClass::CALL && !(oi.flags & RF_CALL))
        return 6;
    if (oi.cls != InstClass::CALL && (oi.flags & RF_CALL))
        return 7;
    return 0;
}

int operationTableCheck(void)
{
    for (size_t i = 0; i < (size_t)IROp::count; i++) {
        const RegOpInfo &oi = operationTable[i];
        if (!oi.name || rowCheck(oi))
            return (int)i + 1;
        /* names are unique */
        for (size_t j = 0; j < i; j++) {
            const char *p = operationTable[j].name, *q = oi.name;
            while (*p && *p == *q) { p++; q++; }
            if (*p == *q)
                return (int)i + 1;
        }
    }
    return 0;
}
