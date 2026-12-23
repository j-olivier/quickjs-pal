/*
 * Stack bytecode to register IR conversion (see register_vm_format.md).
 *
 * Converts one function of the existing stack bytecode into the typed
 * register IR (compiler/ir.h). It is a bridge: it lets the register VM run
 * existing code before the compiler emits registers directly. Every stack
 * slot, argument and local becomes an `any` register; typed registers are
 * introduced later by the compiler, not by this pass.
 *
 * Register layout of the result:
 *   [0, nargs)                    arguments
 *   [nargs, nargs + nlocals)      locals
 *   [.., + max_stack)             stack slots (slot d is register base + d)
 *   then one boolean temporary and S2R_SCRATCH any temporaries.
 *
 * The converter is independent of the engine: it reads a byte buffer and the
 * few facts listed in S2RInput. It never reads outside the buffer, never
 * aborts, and reports the first unsupported opcode instead of guessing.
 *
 * Value constants (ConstKind::value) carry a tag in bits 32..39 and data in
 * the low 32 bits, see S2R_VAL_*.
 */
#ifndef STACK2REG_H
#define STACK2REG_H

#ifndef JS_REG_MAX_HANDLERS
#define JS_REG_MAX_HANDLERS 64 /* active exception handlers of one register frame */
#endif

#include "compiler/ir.h"

enum {
    S2R_VAL_INT = 0,    /* data = int32 */
    S2R_VAL_CPOOL = 1,  /* data = index in the function constant pool */
    S2R_VAL_BOOL = 2,   /* data = 0 or 1 */
    S2R_VAL_ATOM = 3,   /* data = atom (push_atom_value) */
    S2R_VAL_EMPTY_STRING = 4,
};

inline uint64_t s2r_val(uint32_t tag, uint32_t data)
{
    return ((uint64_t)tag << 32) | data;
}

#define S2R_SCRATCH 6
#define S2R_MAX_CODE (1u << 26)

struct S2RInput {
    const uint8_t *code;
    size_t len;
    uint32_t nargs, nlocals;
    /* atom of each closure variable, used by get_var/put_var (global
       accesses); may be NULL */
    const uint32_t *var_ref_atoms;
    uint32_t nvar_refs;
    uint32_t atom_length; /* atom of "length", used by get_length */
    bool suspendable;     /* generator or async function: returns are return_async */
};

struct S2RResult {
    const char *error;  /* NULL on success */
    int op;             /* stack opcode that caused the error, -1 if none */
    uint32_t pc;
    uint32_t nparams;   /* = nargs */
    uint32_t max_stack;
    bool uses_mapped_args; /* the function builds a mapped arguments object */
};

/* Converts into `out` (initialised by the caller). On failure returns false
   with res->error set; `out` then holds a partial function and must only be
   destroyed. */
bool stack2reg(const S2RInput &in, IRFunc *out, S2RResult *res);

/* stack opcode table access (the same numbering as the engine's opcodes) */
unsigned s2r_op_count(void);
bool s2r_op_info(unsigned op, const char **name, unsigned *size,
                 unsigned *n_pop, unsigned *n_push);
/* true if the converter handles the opcode */
bool s2r_op_supported(unsigned op);

/* Linear scan of a code buffer: adds 1 to counts[op] for every opcode that
   is not supported. counts has s2r_op_count() entries. Stops at the first
   malformed instruction and returns the number of bytes scanned. */
size_t s2r_scan_unsupported(const uint8_t *code, size_t len, uint32_t *counts);

#endif /* STACK2REG_H */
