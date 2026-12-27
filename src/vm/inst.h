/*
 * Register VM instruction words: encoding helpers, a bounds-checked decoder
 * and a disassembler (see register_vm_format.md and opcode.h).
 *
 * Word 0:  bits 0-15 opcode (bit 15 = wide), 16-23 A, 24-31 B.
 * Wide:    word 0 has A = B = 0; word 1 holds A (bits 0-15) and B (16-31).
 * Extra words follow in this order: the class word (C, immediate, constant
 * index or jump offset, or the callee word for a call), the constant index
 * of a direct call, the packed call arguments, then the inline-cache word.
 * Every reserved bit must be zero: the decoder rejects anything else.
 */
#ifndef REGINST_H
#define REGINST_H

#include "vm/opcode.h"

struct Inst {
    uint16_t op;        /* opcode without the wide bit */
    bool wide;
    uint32_t words;     /* length of the instruction in 32-bit words */
    uint32_t a, b, c;   /* register operands, only those the class has */
    int32_t imm;        /* immediate (RI, RRI) or jump offset in words,
                           relative to the next instruction (J, RJ, RRJ) */
    uint32_t k;         /* constant index (RK, RRK, direct call) */
    uint32_t argumentCount;      /* CALL: number of arguments */
    uint32_t callee;    /* CALL: callee register */
    uint32_t thisreg;   /* CALL: this register (callm only) */
    const uint32_t *argumentsWords; /* CALL: packed argument registers */
    int inlineCacheWord;        /* index of the inline-cache word, or -1 */
};

/* register i of a decoded call */
inline uint32_t instructionArgument(const Inst &in, uint32_t i)
{
    if (in.wide)
        return (in.argumentsWords[i >> 1] >> ((i & 1) * 16)) & 0xffff;
    return (in.argumentsWords[i >> 2] >> ((i & 3) * 8)) & 0xff;
}

/* Decode one instruction at words[0..avail). Returns its length in words, or 0
   if it is malformed: truncated, undefined opcode, nonzero reserved bit. It
   never reads outside words[0..avail). */
uint32_t instructionDecode(const uint32_t *words, size_t avail, Inst *out);

/* Encoding. Each writes the instruction into out[] and returns the number of
   words. The caller must have room for inst_words(). A register operand
   that does not fit the narrow form requires wide = true. */
uint32_t instructionEncode(uint32_t *out, IROp op, bool wide, uint32_t a, uint32_t b,
                    uint32_t c, int32_t immOrOffset, uint32_t k,
                    uint32_t callee, uint32_t thisreg,
                    const uint32_t *arguments, uint32_t argumentCount);

/* Disassemble one decoded instruction. pc is the word index of the
   instruction, used to print absolute jump targets. */
void disasm(const Inst &in, size_t programCounter, char *buffer, size_t size);

#endif /* REGINST_H */
