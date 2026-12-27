/*
 * Typed register IR (see register_vm_format.md and type_model.md).
 *
 * A function is a flat list of instructions over virtual registers. Each
 * virtual register has one static type. Instructions are the register VM
 * opcodes themselves (vm/opcode.h) with virtual registers and labels as
 * operands; every emit is checked against the opcode table, so an ill-typed
 * IR cannot be built. ir_encode() resolves labels, picks narrow or wide
 * forms and produces the instruction words.
 *
 * The builder is independent of the engine: memory comes from an allocator
 * callback. It never aborts. After an error (allocation failure, a limit, a
 * bad operand) every later call fails and error() says why.
 */
#ifndef IR_H
#define IR_H

#include "vm/opcode.h"

typedef RegAllocator IRAllocator;

extern const IRAllocator irDefaultAllocator; /* libc realloc */

#define IR_NO_REG    0xffffffffu
#define IR_NO_LABEL  0xffffffffu
#define IR_MAX_REGS  65535u       /* 16-bit wide operands */
#define IR_MAX_INSTS (1u << 24)
#define IR_MAX_CONSTS (1u << 24)
#define IR_MAX_LABELS (1u << 22)
#define IR_MAX_WORDS (1u << 26)

struct IRInst {
    uint16_t op;        /* IROp */
    uint32_t a, b, c;   /* virtual registers, IR_NO_REG when unused */
    int32_t imm;        /* RI, RRI */
    uint32_t k;         /* constant index */
    uint32_t label;     /* branch target label */
    uint32_t callee, thisreg;
    uint32_t argumentsOff, argumentCount; /* call arguments in IRFunc::args */
    uint32_t sourceProgramCounter;    /* source position (stack bytecode offset) for backtraces */
};

struct IRConst {
    ConstKind kind;
    uint64_t payload;   /* atom id, function index, f64 bits, ... */
};

struct IRFunc {
    IRAllocator al;
    const char *error;  /* first error, NULL if none */

    IRType *registerTypes; uint32_t registerCount, registersCap;
    IRConst *consts;    uint32_t nconsts, constsCap;
    IRInst *instructions;      uint32_t ninsts, instructionsCap;
    uint32_t *arguments;     uint32_t parameterCount, argumentsCap;
    uint32_t currentSourceProgramCounter; /* stamped on every emitted instruction */
    int64_t *labelPosition; uint32_t nlabels, labelsCap; /* inst index, -1 if unbound */

    void initialize(const IRAllocator &allocator);
    void destroy();
    bool ok() const { return error == NULL; }

    /* registers, labels, constants; return IR_NO_REG / IR_NO_LABEL / ~0 on error */
    uint32_t newRegister(IRType t);
    uint32_t newLabel();
    bool bind(uint32_t label);            /* the next instruction is the target */
    uint32_t add_const(ConstKind kind, uint64_t payload);

    /* instructions; unused operands are IR_NO_REG */
    bool emit(IROp op, uint32_t a = IR_NO_REG, uint32_t b = IR_NO_REG,
              uint32_t c = IR_NO_REG);                         /* N R1 R2 R3 */
    bool emitImm(IROp op, uint32_t a, uint32_t b, int32_t imm); /* RI RRI */
    bool emitK(IROp op, uint32_t a, uint32_t b, uint32_t k);    /* RK RRK */
    bool emit_jump(IROp op, uint32_t a, uint32_t b, uint32_t label); /* J RJ RRJ */
    /* dst is IR_NO_REG for tailcall; thisreg only for callm; k only for calld */
    bool emitCall(IROp op, uint32_t destination, uint32_t callee, uint32_t thisreg,
                   const uint32_t *argumentValues, uint32_t argumentCount, uint32_t k = IR_NO_REG);

    /* Encode into words (allocated with the function's allocator; free with
       ir_free_words). Fails if the IR is not well formed: unbound or
       out-of-range label, code that can fall off the end, size limits. */
    bool encode(uint32_t **words, uint32_t *nwords);

    bool fail(const char *msg);
};

void irFreeWords(const IRAllocator &al, uint32_t *words);

#ifndef JS_VM_MAX_HANDLERS
#define JS_VM_MAX_HANDLERS 64 /* active exception handlers of one register frame */
#endif

/* Value constants (ConstKind::value) carry a tag in bits 32..39 and data in the low 32 bits. */
enum {
    IR_VAL_INT = 0,    /* data = int32 */
    IR_VAL_CPOOL = 1,  /* data = index in the function constant pool */
    IR_VAL_BOOL = 2,   /* data = 0 or 1 */
    IR_VAL_ATOM = 3,   /* data = atom */
    IR_VAL_EMPTY_STRING = 4,
};

inline uint64_t irValue(uint32_t tag, uint32_t data)
{
    return ((uint64_t)tag << 32) | data;
}

/* Disassembly of an IR instruction (virtual registers, labels as L<n>). */
void irDumpInstruction(const IRFunc &f, uint32_t index, char *buffer, size_t size);

#endif /* IR_H */
