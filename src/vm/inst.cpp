/*
 * Register VM instruction words: decoder, encoder and disassembler.
 */
#include <stdio.h>
#include <string.h>
#include "vm/inst.h"

/* number of register fields carried by word 0 / the wide word */
static int headerRegisters(InstClass c)
{
    switch (c) {
    case InstClass::N: case InstClass::J:                       return 0;
    case InstClass::R1: case InstClass::RI: case InstClass::RK:
    case InstClass::RJ:                                         return 1;
    default:                                                    return 2;
    }
}

uint32_t instructionDecode(const uint32_t *words, size_t avail, Inst *out)
{
    if (avail == 0)
        return 0;
    uint32_t w = words[0];
    uint16_t op16 = (uint16_t)(w & 0xffff);
    if (!operationValid(op16))
        return 0;
    const RegOpInfo &oi = op_info(op16);
    InstClass cls = oi.cls;
    bool wide = (op16 & REG_OP_WIDE) != 0;
    if (wide && (cls == InstClass::N || cls == InstClass::J))
        return 0;
    size_t hdr = wide ? 2 : 1;
    if (avail < hdr)
        return 0;

    uint32_t A, B;
    if (wide) {
        if ((w >> 16) != 0)
            return 0;
        A = words[1] & 0xffff;
        B = words[1] >> 16;
    } else {
        A = (w >> 16) & 0xff;
        B = w >> 24;
    }

    uint32_t argumentCount = 0;
    int nr = headerRegisters(cls);
    if (cls == InstClass::CALL) {
        argumentCount = B;
        if (!oi.a.present() && A != 0)
            return 0;
    } else {
        if (nr < 1 && A != 0)
            return 0;
        if (nr < 2 && B != 0)
            return 0;
    }

    uint32_t length = instructionWords(op16, argumentCount);
    if (length == 0 || length > avail)
        return 0;

    Inst r;
    memset(&r, 0, sizeof(r));
    r.op = (uint16_t)(op16 & ~REG_OP_WIDE);
    r.wide = wide;
    r.words = length;
    r.inlineCacheWord = -1;
    r.a = A;
    if (cls != InstClass::CALL)
        r.b = B;

    uint32_t index = (uint32_t)hdr;
    switch (cls) {
    case InstClass::R3: {
        uint32_t c = words[index++];
        if (c > (wide ? 0xffffu : 0xffu))
            return 0;
        r.c = c;
        break;
    }
    case InstClass::RI: case InstClass::RRI:
        r.imm = (int32_t)words[index++];
        break;
    case InstClass::RK: case InstClass::RRK:
        r.k = words[index++];
        break;
    case InstClass::J: case InstClass::RJ: case InstClass::RRJ:
        r.imm = (int32_t)words[index++];
        break;
    case InstClass::CALL: {
        uint32_t cw = words[index++];
        r.argumentCount = argumentCount;
        if (wide) {
            r.callee = cw & 0xffff;
            r.thisreg = cw >> 16;
        } else {
            if ((cw >> 16) != 0)
                return 0;
            r.callee = cw & 0xff;
            r.thisreg = (cw >> 8) & 0xff;
        }
        if (r.thisreg != 0 && !operationHasThis(r.op))
            return 0;
        if (oi.kconst != ConstKind::none)
            r.k = words[index++];
        r.argumentsWords = &words[index];
        {
            uint32_t perWord = wide ? 2 : 4;
            uint32_t nw = (argumentCount + perWord - 1) / perWord;
            uint32_t bits = wide ? 16 : 8;
            /* unused slots of the last argument word must be zero */
            for (uint32_t i = argumentCount; i < nw * perWord; i++)
                if ((words[index + (i / perWord)] >> ((i % perWord) * bits)) &
                    (wide ? 0xffffu : 0xffu))
                    return 0;
            index += nw;
        }
        break;
    }
    default:
        break;
    }
    if (oi.flags & RF_IC)
        r.inlineCacheWord = (int)index++;
    if (index != length)
        return 0;
    *out = r;
    return length;
}

uint32_t instructionEncode(uint32_t *out, IROp op, bool wide, uint32_t a, uint32_t b,
                    uint32_t c, int32_t immOrOffset, uint32_t k,
                    uint32_t callee, uint32_t thisreg,
                    const uint32_t *arguments, uint32_t argumentCount)
{
    uint16_t op16 = (uint16_t)op | (wide ? REG_OP_WIDE : 0);
    const RegOpInfo &oi = op_info(op16);
    InstClass cls = oi.cls;
    uint32_t n = 0;
    if (cls == InstClass::CALL)
        b = argumentCount;
    if (wide) {
        out[n++] = op16;
        out[n++] = (a & 0xffff) | (b << 16);
    } else {
        out[n++] = op16 | ((a & 0xff) << 16) | (b << 24);
    }
    switch (cls) {
    case InstClass::R3:
        out[n++] = c;
        break;
    case InstClass::RI: case InstClass::RRI: case InstClass::J:
    case InstClass::RJ: case InstClass::RRJ:
        out[n++] = (uint32_t)immOrOffset;
        break;
    case InstClass::RK: case InstClass::RRK:
        out[n++] = k;
        break;
    case InstClass::CALL: {
        out[n++] = wide ? (callee | (thisreg << 16)) : (callee | (thisreg << 8));
        if (oi.kconst != ConstKind::none)
            out[n++] = k;
        uint32_t perWord = wide ? 2 : 4, bits = wide ? 16 : 8;
        uint32_t nw = (argumentCount + perWord - 1) / perWord;
        for (uint32_t i = 0; i < nw; i++)
            out[n + i] = 0;
        for (uint32_t i = 0; i < argumentCount; i++)
            out[n + i / perWord] |= arguments[i] << ((i % perWord) * bits);
        n += nw;
        break;
    }
    default:
        break;
    }
    if (oi.flags & RF_IC)
        out[n++] = 0;
    return n;
}

void disasm(const Inst &in, size_t programCounter, char *buffer, size_t size)
{
    const RegOpInfo &oi = operationTable[in.op];
    char temporary[256];
    int n = 0;
    long target = (long)programCounter + (long)in.words + (long)in.imm;
    #define PUT(...) do { if (n < (int)sizeof(temporary)) n += snprintf(temporary + n, sizeof(temporary) - n, __VA_ARGS__); } while (0)
    PUT("%s%s", oi.name, in.wide ? ".w" : "");
    switch (oi.cls) {
    case InstClass::N:   break;
    case InstClass::R1:  PUT(" r%u", in.a); break;
    case InstClass::R2:  PUT(" r%u, r%u", in.a, in.b); break;
    case InstClass::R3:  PUT(" r%u, r%u, r%u", in.a, in.b, in.c); break;
    case InstClass::RI:  PUT(" r%u, #%d", in.a, in.imm); break;
    case InstClass::RK:  PUT(" r%u, k%u", in.a, in.k); break;
    case InstClass::RRI: PUT(" r%u, r%u, #%d", in.a, in.b, in.imm); break;
    case InstClass::RRK: PUT(" r%u, r%u, k%u", in.a, in.b, in.k); break;
    case InstClass::J:   PUT(" ->%ld", target); break;
    case InstClass::RJ:  PUT(" r%u, ->%ld", in.a, target); break;
    case InstClass::RRJ: PUT(" r%u, r%u, ->%ld", in.a, in.b, target); break;
    case InstClass::CALL:
        if (oi.a.present())
            PUT(" r%u,", in.a);
        PUT(" r%u", in.callee);
        if (operationHasThis(in.op))
            PUT(" this=r%u", in.thisreg);
        if (oi.kconst != ConstKind::none)
            PUT(" k%u", in.k);
        PUT(" (");
        for (uint32_t i = 0; i < in.argumentCount; i++)
            PUT("%sr%u", i ? ", " : "", instructionArgument(in, i));
        PUT(")");
        break;
    }
    if (in.inlineCacheWord >= 0)
        PUT(" ;ic");
    #undef PUT
    if (size) {
        size_t m = (size_t)n < size - 1 ? (size_t)n : size - 1;
        memcpy(buffer, temporary, m);
        buffer[m] = 0;
    }
}
