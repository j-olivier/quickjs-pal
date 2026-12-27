/*
 * Optimisation passes over the register IR (compiler/ir.h).
 *
 * ir_copy_propagate() replaces reads of a register that holds a plain copy of
 * another register by a read of the original, then removes the copies that
 * nothing reads any more. It works on registers that only the instructions
 * of the function itself can write: a captured variable lives in a variable
 * reference that a closure can change at any time, so it is never the source
 * or the target of a propagated copy and its writes are never removed.
 *
 * The pass keeps the IR well formed (it only replaces operands by registers
 * of the same type and drops instructions) and never aborts; on a bound it
 * leaves the function unchanged and reports it in the statistics.
 */
#ifndef REGOPT_H
#define REGOPT_H

#include "compiler/ir.h"

struct OptInput {
    uint32_t nfixed;          /* registers [0, nfixed) are arguments and locals */
    const uint8_t *captured;  /* nfixed flags, NULL when nothing is captured */
    bool typed_ok;            /* typed registers are variables: copies of them may be propagated */
};

struct OptStats {
    uint32_t replaced;        /* operands rewritten to the original register */
    uint32_t removed;         /* instructions deleted */
    bool skipped_liveness;    /* function too large for the liveness pass */
};

/* Returns false only if memory ran out; the function is then still valid. */
bool ir_copy_propagate(IRFunc *f, const OptInput &in, OptStats *stats);

#endif /* REGOPT_H */
