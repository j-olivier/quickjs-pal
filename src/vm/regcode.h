/*
 * Register VM instruction description (see register_vm_format.md).
 *
 * One opcode list (regcode-table.h) generates the enum and the names; the
 * descriptors are constexpr values built from the small templates below, and
 * the whole table is validated at compile time. The verifier, the dumper and
 * the interpreter handlers are all keyed by RegOp through reg_op_info().
 *
 * This header does not use the standard library.
 */
#ifndef REGCODE_H
#define REGCODE_H

#include <stddef.h>
#include <stdint.h>

/* static type of a register (declared per register in the function header) */
enum class RegType : uint8_t {
    none,
    i32, u32, i64, u64, f32, f64,
    boolean,
    any,   /* NaN-boxed JSValue, reference counted by tag */
    ref,   /* object pointer, reference counted */
};

constexpr bool reg_type_is_counted(RegType t)
{
    return t == RegType::any || t == RegType::ref;
}

/* what an instruction does with an operand register */
enum class OperandRole : uint8_t {
    none,  /* operand not used */
    def,   /* written; a counted register releases its old value */
    use,   /* read only */
    take,  /* read and left empty (ownership moves to the instruction) */
};

struct Operand {
    OperandRole role;
    RegType type;
    constexpr Operand() : role(OperandRole::none), type(RegType::none) {}
    constexpr Operand(OperandRole r, RegType t) : role(r), type(t) {}
    constexpr bool present() const { return role != OperandRole::none; }
};

/* A read of an `any` operand accepts a register that holds a plain number: an
   i32, f64 or boolean register holds a NaN-boxed value with no reference. */
constexpr bool reg_type_accepts(const Operand &want, RegType have)
{
    return have == want.type ||
           (want.type == RegType::any && want.role == OperandRole::use &&
            (have == RegType::i32 || have == RegType::f64 || have == RegType::boolean));
}

template <RegType T> constexpr Operand reg_def() { return Operand(OperandRole::def, T); }
template <RegType T> constexpr Operand reg_use() { return Operand(OperandRole::use, T); }
template <RegType T> constexpr Operand reg_take() { return Operand(OperandRole::take, T); }

/* encoding class: fixes the layout and the length of the instruction.
   Word 0 is always [B:8][A:8][opcode:16] from the top bit down, i.e. the
   opcode is bits 0-15, A bits 16-23, B bits 24-31. Extra words are listed. */
enum class InstClass : uint8_t {
    N,    /* word0                                   no operand */
    R1,   /* word0: A                                */
    R2,   /* word0: A, B                             */
    R3,   /* word0: A, B | word1: C                  */
    RI,   /* word0: A    | word1: imm32              */
    RK,   /* word0: A    | word1: constant index     */
    RRI,  /* word0: A, B | word1: imm32              */
    RRK,  /* word0: A, B | word1: constant index     */
    J,    /* word0       | word1: signed word offset */
    RJ,   /* word0: A    | word1: signed word offset */
    RRJ,  /* word0: A, B | word1: signed word offset */
    CALL, /* word0: A=dst, B=argc | word1: callee (+this) | packed arg regs */
};

/* what a constant pool operand must be */
enum class ConstKind : uint8_t {
    none,
    value,  /* any JS value (string, bigint, ...) */
    atom,
    func,   /* function template */
    field,  /* class field descriptor (offset + type) */
    cls,    /* class descriptor */
    f64,
    i64,
};

enum RegOpFlags : uint16_t {
    RF_THROWS = 1 << 0,  /* may raise an exception */
    RF_TERM   = 1 << 1,  /* no fall-through to the next instruction */
    RF_BRANCH = 1 << 2,  /* has a jump offset operand */
    RF_IC     = 1 << 3,  /* one inline-cache word follows the instruction */
    RF_CALL   = 1 << 4,
    RF_SIDE   = 1 << 5,  /* writes memory visible outside the registers */
    RF_DEREF  = 1 << 6,  /* dereferences its first ref use operand (the object): it must be non-null */
};

/* memory for the builder, the verifier and other tools that must not abort */
struct RegAllocator {
    void *opaque;
    /* realloc semantics: size 0 frees, ptr NULL allocates; NULL on failure */
    void *(*realloc_fn)(void *opaque, void *ptr, size_t size);
};

struct RegOpInfo {
    const char *name;
    InstClass cls;
    uint16_t flags;
    ConstKind kconst;
    Operand a, b, c;
};

constexpr int reg_class_reg_operands(InstClass c)
{
    switch (c) {
    case InstClass::N: case InstClass::J:                       return 0;
    case InstClass::R1: case InstClass::RI: case InstClass::RK:
    case InstClass::RJ:                                         return 1;
    case InstClass::R2: case InstClass::RRI: case InstClass::RRK:
    case InstClass::RRJ:                                        return 2;
    case InstClass::R3:                                         return 3;
    case InstClass::CALL:                                       return 1;
    }
    return 0;
}

/* length in 32-bit words of the fixed part of a class. A wide instruction
   (opcode bit 15) carries A and B as 16-bit fields in one extra word, and C
   and the call arguments are 16-bit. */
constexpr int reg_class_words(InstClass c)
{
    switch (c) {
    case InstClass::N: case InstClass::R1: case InstClass::R2: return 1;
    case InstClass::CALL:                                      return 2;
    default:                                                   return 2;
    }
}

constexpr uint16_t REG_OP_WIDE = 0x8000;

enum class RegOp : uint16_t {
#define REGOP(id, cls, flags, kconst, a, b, c) id,
#include "regcode-table.h"
#undef REGOP
    count,
};

/* table, index is the RegOp value */
extern const RegOpInfo reg_op_table[(size_t)RegOp::count];

/* calls that carry a second register word: callm (this) and callnewt (new.target) */
inline bool reg_op_has_this(uint16_t op)
{
    uint16_t o = op & ~REG_OP_WIDE;
    return o == (uint16_t)RegOp::callm || o == (uint16_t)RegOp::callnewt;
}

inline bool reg_op_valid(uint16_t op)
{
    return (op & ~REG_OP_WIDE) < (uint16_t)RegOp::count;
}

inline const RegOpInfo &reg_op_info(uint16_t op)
{
    return reg_op_table[op & ~REG_OP_WIDE];
}

/* number of words of an instruction, argc is only used by CALL. Returns 0 for
   an undefined opcode, so a caller bounds-checks with one comparison. */
inline uint32_t reg_inst_words(uint16_t op, uint32_t argc)
{
    if (!reg_op_valid(op))
        return 0;
    const RegOpInfo &oi = reg_op_info(op);
    bool wide = (op & REG_OP_WIDE) != 0;
    uint32_t n = (uint32_t)reg_class_words(oi.cls);
    if (wide)
        n += 1;
    if (oi.cls == InstClass::CALL) {
        uint32_t per_word = wide ? 2 : 4;
        n += (argc + per_word - 1) / per_word;
        if (oi.kconst != ConstKind::none)
            n += 1; /* direct call: constant index word */
    }
    if (oi.flags & RF_IC)
        n += 1;
    return n;
}

/* compile-time and run-time validation of the table, returns 0 if consistent
   or the index+1 of the first bad row */
int reg_op_table_check(void);

#endif /* REGCODE_H */
