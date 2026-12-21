/*
 * Register VM instruction words: decoder, encoder and disassembler.
 */
#include <stdio.h>
#include <string.h>
#include "vm/reginst.h"

/* number of register fields carried by word 0 / the wide word */
static int header_regs(InstClass c)
{
    switch (c) {
    case InstClass::N: case InstClass::J:                       return 0;
    case InstClass::R1: case InstClass::RI: case InstClass::RK:
    case InstClass::RJ:                                         return 1;
    default:                                                    return 2;
    }
}

uint32_t reg_decode(const uint32_t *words, size_t avail, RegInst *out)
{
    if (avail == 0)
        return 0;
    uint32_t w = words[0];
    uint16_t op16 = (uint16_t)(w & 0xffff);
    if (!reg_op_valid(op16))
        return 0;
    const RegOpInfo &oi = reg_op_info(op16);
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

    uint32_t argc = 0;
    int nr = header_regs(cls);
    if (cls == InstClass::CALL) {
        argc = B;
        if (!oi.a.present() && A != 0)
            return 0;
    } else {
        if (nr < 1 && A != 0)
            return 0;
        if (nr < 2 && B != 0)
            return 0;
    }

    uint32_t len = reg_inst_words(op16, argc);
    if (len == 0 || len > avail)
        return 0;

    RegInst r;
    memset(&r, 0, sizeof(r));
    r.op = (uint16_t)(op16 & ~REG_OP_WIDE);
    r.wide = wide;
    r.words = len;
    r.ic_word = -1;
    r.a = A;
    if (cls != InstClass::CALL)
        r.b = B;

    uint32_t idx = (uint32_t)hdr;
    switch (cls) {
    case InstClass::R3: {
        uint32_t c = words[idx++];
        if (c > (wide ? 0xffffu : 0xffu))
            return 0;
        r.c = c;
        break;
    }
    case InstClass::RI: case InstClass::RRI:
        r.imm = (int32_t)words[idx++];
        break;
    case InstClass::RK: case InstClass::RRK:
        r.k = words[idx++];
        break;
    case InstClass::J: case InstClass::RJ: case InstClass::RRJ:
        r.imm = (int32_t)words[idx++];
        break;
    case InstClass::CALL: {
        uint32_t cw = words[idx++];
        r.argc = argc;
        if (wide) {
            r.callee = cw & 0xffff;
            r.thisreg = cw >> 16;
        } else {
            if ((cw >> 16) != 0)
                return 0;
            r.callee = cw & 0xff;
            r.thisreg = (cw >> 8) & 0xff;
        }
        if (r.thisreg != 0 && r.op != (uint16_t)RegOp::callm)
            return 0;
        if (oi.kconst != ConstKind::none)
            r.k = words[idx++];
        r.args_words = &words[idx];
        {
            uint32_t per_word = wide ? 2 : 4;
            uint32_t nw = (argc + per_word - 1) / per_word;
            uint32_t bits = wide ? 16 : 8;
            /* unused slots of the last argument word must be zero */
            for (uint32_t i = argc; i < nw * per_word; i++)
                if ((words[idx + (i / per_word)] >> ((i % per_word) * bits)) &
                    (wide ? 0xffffu : 0xffu))
                    return 0;
            idx += nw;
        }
        break;
    }
    default:
        break;
    }
    if (oi.flags & RF_IC)
        r.ic_word = (int)idx++;
    if (idx != len)
        return 0;
    *out = r;
    return len;
}

uint32_t reg_encode(uint32_t *out, RegOp op, bool wide, uint32_t a, uint32_t b,
                    uint32_t c, int32_t imm_or_offset, uint32_t k,
                    uint32_t callee, uint32_t thisreg,
                    const uint32_t *args, uint32_t argc)
{
    uint16_t op16 = (uint16_t)op | (wide ? REG_OP_WIDE : 0);
    const RegOpInfo &oi = reg_op_info(op16);
    InstClass cls = oi.cls;
    uint32_t n = 0;
    if (cls == InstClass::CALL)
        b = argc;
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
        out[n++] = (uint32_t)imm_or_offset;
        break;
    case InstClass::RK: case InstClass::RRK:
        out[n++] = k;
        break;
    case InstClass::CALL: {
        out[n++] = wide ? (callee | (thisreg << 16)) : (callee | (thisreg << 8));
        if (oi.kconst != ConstKind::none)
            out[n++] = k;
        uint32_t per_word = wide ? 2 : 4, bits = wide ? 16 : 8;
        uint32_t nw = (argc + per_word - 1) / per_word;
        for (uint32_t i = 0; i < nw; i++)
            out[n + i] = 0;
        for (uint32_t i = 0; i < argc; i++)
            out[n + i / per_word] |= args[i] << ((i % per_word) * bits);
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

void reg_disasm(const RegInst &in, size_t pc, char *buf, size_t size)
{
    const RegOpInfo &oi = reg_op_table[in.op];
    char tmp[256];
    int n = 0;
    long target = (long)pc + (long)in.words + (long)in.imm;
    #define PUT(...) do { if (n < (int)sizeof(tmp)) n += snprintf(tmp + n, sizeof(tmp) - n, __VA_ARGS__); } while (0)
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
        if (in.op == (uint16_t)RegOp::callm)
            PUT(" this=r%u", in.thisreg);
        if (oi.kconst != ConstKind::none)
            PUT(" k%u", in.k);
        PUT(" (");
        for (uint32_t i = 0; i < in.argc; i++)
            PUT("%sr%u", i ? ", " : "", reg_inst_arg(in, i));
        PUT(")");
        break;
    }
    if (in.ic_word >= 0)
        PUT(" ;ic");
    #undef PUT
    if (size) {
        size_t m = (size_t)n < size - 1 ? (size_t)n : size - 1;
        memcpy(buf, tmp, m);
        buf[m] = 0;
    }
}
