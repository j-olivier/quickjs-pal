/*
 * Forward type propagation over the register IR (compiler/ir.h).
 *
 * The stack-to-register converter wraps every typed operation of the
 * "use types" mode in an unbox of its operands and a box of its result, all
 * on `any` registers. ir_forward_types() walks each basic block and
 * remembers which `any` register is known to hold an i32 or an f64 and in
 * which typed register that value is available. An unbox of such a register
 * is dropped (its result becomes an alias of the typed register), and a move
 * of such a register becomes a box of the typed register.
 *
 * Typed registers defined by the pass are fresh, so a typed value is never
 * overwritten while a later instruction still reads it. Knowledge is dropped
 * at every block boundary and for every register a closure can write.
 *
 * The pass keeps the IR well formed and never aborts. If anything is
 * unexpected (a typed register read outside the block that defined it, a
 * register bound) it leaves the function unchanged.
 */
#ifndef REGTYPE_H
#define REGTYPE_H

#include "compiler/ir.h"

struct TypeInput {
    uint32_t parameterCount;           /* registers [0, nargs) are arguments */
    uint32_t nfixed;          /* registers [0, nfixed) are arguments and locals */
    const uint8_t *captured;  /* nfixed flags, NULL when nothing is captured */
    bool typedLocals;        /* second run, after ir_type_locals(): typed registers are variables */
    const uint8_t *constantPoolF64; /* per constant pool entry: holds a float64, or NULL */
    uint32_t ncpool;
    const uint8_t *var_type;  /* nfixed declared types (JSStaticType: 1 = i32, 2 = f64), or NULL */
};

struct TypeStats {
    uint32_t folded;          /* unboxes replaced by an alias */
    uint32_t boxed;           /* moves turned into boxes of a typed register */
    bool unchanged;           /* the pass gave up and left the function alone */
};

/* Returns false only if memory ran out; the function is then still valid. */
bool irForwardTypes(IRFunc *f, const TypeInput &in, TypeStats *stats);

/* Gives the arguments and locals that only ever hold an i32 or an f64 a typed
   register, so loop variables are not unboxed and boxed in every iteration.
   A variable qualifies when every write to it is a box of a typed value of
   one kind (or the start of its temporal dead zone) and it is not captured.
   An argument qualifies when its first use is the entry check that unboxes
   it. Run it after ir_forward_types(). */
bool irTypeLocals(IRFunc *f, const TypeInput &in, TypeStats *stats);

#endif /* REGTYPE_H */
