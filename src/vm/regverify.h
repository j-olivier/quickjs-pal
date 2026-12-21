/*
 * Load-time verifier for register VM code (see register_vm_format.md,
 * section 5). Run once per function after the code has been loaded or
 * deserialised and before it is ever executed. After it succeeds the
 * interpreter does not re-check registers, constants, jump targets or types.
 *
 * Checked:
 *   - every instruction decodes inside the code array, with all reserved bits
 *     zero, and only canonical (narrow when possible) encodings are used;
 *   - register operands are below nregs and have the type the opcode requires;
 *   - constant operands are in range and of the required kind;
 *   - calls: callee and this are any registers, arguments are any registers
 *     (any register type for a direct call);
 *   - inline-cache words are zero (they are filled at run time only);
 *   - every jump lands on an instruction start of this function;
 *   - the last instruction cannot fall through;
 *   - a ref register dereferenced by a typed field or array access is proven
 *     non-null on every path (forward dataflow over the jump targets).
 *
 * Invariant the interpreter must keep: at frame entry every counted register
 * holds a valid value (undefined for any, null for ref), and a take leaves
 * the same empty value. This makes frame teardown free every counted register
 * unconditionally and removes any need for init/leak analysis.
 *
 * Not yet checked (needs the class descriptors and the handler table): that a
 * field constant's type matches the getf/setf opcode and the exception
 * handler ranges.
 */
#ifndef REGVERIFY_H
#define REGVERIFY_H

#include "vm/regcode.h"

struct RegFuncDesc {
    const uint32_t *code;
    size_t ncode;                 /* words */
    const RegType *reg_types;     /* declared type of each register */
    uint32_t nregs;
    const ConstKind *const_kinds; /* kind of each constant pool entry */
    uint32_t nconsts;
    uint32_t nparams;             /* registers 0..nparams-1 hold the arguments */
    const uint8_t *param_nonnull; /* optional: per parameter, a ref known non-null */
};

enum class RegVerifyError : uint8_t {
    ok,
    bad_header,       /* inconsistent descriptor (null arrays, untyped register, ...) */
    limits,           /* function too large to verify within the budget */
    memory,
    decode,           /* truncated, undefined opcode or nonzero reserved bits */
    noncanonical,     /* wide form used where the narrow form fits */
    operand_range,    /* register operand >= nregs */
    operand_type,     /* register type does not match the opcode */
    const_range,
    const_kind,
    call_operand,
    ic_nonzero,
    jump_target,
    fall_off_end,
    null_deref,       /* a ref used as an object is not proven non-null */
};

struct RegVerifyResult {
    RegVerifyError error;
    size_t pc;        /* word index of the offending instruction */
    bool ok() const { return error == RegVerifyError::ok; }
};

const char *reg_verify_error_name(RegVerifyError e);

#define REG_VERIFY_MAX_WORDS (1u << 26)
/* the dataflow state memory (jump targets x ref registers) is capped */
#define REG_VERIFY_MAX_STATE_BYTES (64u << 20)

RegVerifyResult reg_verify(const RegFuncDesc &d, const RegAllocator &al);

#endif /* REGVERIFY_H */
