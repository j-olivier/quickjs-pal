/*
 * Typed register IR: builder, checks and encoder (see ir.h).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "compiler/ir.h"
#include "vm/reginst.h"

static void *default_realloc(void *opaque, void *ptr, size_t size)
{
    (void)opaque;
    if (size == 0) {
        free(ptr);
        return NULL;
    }
    return realloc(ptr, size);
}

const IRAllocator ir_default_allocator = { NULL, default_realloc };

bool IRFunc::fail(const char *msg)
{
    if (!error)
        error = msg;
    return false;
}

void IRFunc::init(const IRAllocator &allocator)
{
    memset(this, 0, sizeof(*this));
    al = allocator;
}

void IRFunc::destroy()
{
    al.realloc_fn(al.opaque, reg_types, 0);
    al.realloc_fn(al.opaque, consts, 0);
    al.realloc_fn(al.opaque, insts, 0);
    al.realloc_fn(al.opaque, args, 0);
    al.realloc_fn(al.opaque, label_pos, 0);
    IRAllocator keep = al;
    memset(this, 0, sizeof(*this));
    al = keep;
}

/* make room for need elements of size esz in *pp */
static bool grow(IRFunc *f, void **pp, uint32_t *cap, uint32_t need, size_t esz,
                 uint32_t max_n)
{
    if (need <= *cap)
        return true;
    if (need > max_n)
        return f->fail("limit exceeded");
    uint32_t n = *cap + *cap / 2;
    if (n < need)
        n = need;
    if (n < 16)
        n = 16;
    if (n > max_n)
        n = max_n;
    if ((size_t)n > SIZE_MAX / esz)
        return f->fail("out of memory");
    void *p = f->al.realloc_fn(f->al.opaque, *pp, (size_t)n * esz);
    if (!p)
        return f->fail("out of memory");
    *pp = p;
    *cap = n;
    return true;
}

uint32_t IRFunc::new_reg(RegType t)
{
    if (!ok())
        return IR_NO_REG;
    if (t == RegType::none) {
        fail("register without a type");
        return IR_NO_REG;
    }
    if (!grow(this, (void **)&reg_types, &regs_cap, nregs + 1, sizeof(RegType), IR_MAX_REGS))
        return IR_NO_REG;
    reg_types[nregs] = t;
    return nregs++;
}

uint32_t IRFunc::new_label()
{
    if (!ok())
        return IR_NO_LABEL;
    if (!grow(this, (void **)&label_pos, &labels_cap, nlabels + 1, sizeof(int64_t), IR_MAX_LABELS))
        return IR_NO_LABEL;
    label_pos[nlabels] = -1;
    return nlabels++;
}

bool IRFunc::bind(uint32_t label)
{
    if (!ok())
        return false;
    if (label >= nlabels)
        return fail("bind: unknown label");
    if (label_pos[label] >= 0)
        return fail("bind: label bound twice");
    label_pos[label] = (int64_t)ninsts;
    return true;
}

uint32_t IRFunc::add_const(ConstKind kind, uint64_t payload)
{
    if (!ok())
        return IR_NO_REG;
    if (kind == ConstKind::none) {
        fail("constant without a kind");
        return IR_NO_REG;
    }
    if (!grow(this, (void **)&consts, &consts_cap, nconsts + 1, sizeof(IRConst), IR_MAX_CONSTS))
        return IR_NO_REG;
    consts[nconsts].kind = kind;
    consts[nconsts].payload = payload;
    return nconsts++;
}

/* a register operand must be present with the right type, or absent */
static bool check_operand(IRFunc *f, const Operand &want, uint32_t reg)
{
    if (!want.present()) {
        if (reg != IR_NO_REG)
            return f->fail("unexpected register operand");
        return true;
    }
    if (reg == IR_NO_REG || reg >= f->nregs)
        return f->fail("register operand out of range");
    if (!reg_type_accepts(want, f->reg_types[reg]))
        return f->fail("register operand type mismatch");
    return true;
}

static bool push_inst(IRFunc *f, const IRInst &in)
{
    if (!grow(f, (void **)&f->insts, &f->insts_cap, f->ninsts + 1, sizeof(IRInst), IR_MAX_INSTS))
        return false;
    f->insts[f->ninsts] = in;
    f->insts[f->ninsts++].src_pc = f->cur_src_pc;
    return true;
}

static void init_inst(IRInst *in, RegOp op)
{
    memset(in, 0, sizeof(*in));
    in->op = (uint16_t)op;
    in->a = in->b = in->c = IR_NO_REG;
    in->k = IR_NO_REG;
    in->label = IR_NO_LABEL;
    in->callee = in->thisreg = IR_NO_REG;
}

bool IRFunc::emit(RegOp op, uint32_t a, uint32_t b, uint32_t c)
{
    if (!ok())
        return false;
    if ((uint16_t)op >= (uint16_t)RegOp::count)
        return fail("emit: undefined opcode");
    const RegOpInfo &oi = reg_op_table[(size_t)op];
    if (oi.cls != InstClass::N && oi.cls != InstClass::R1 &&
        oi.cls != InstClass::R2 && oi.cls != InstClass::R3)
        return fail("emit: opcode needs another emit function");
    if (!check_operand(this, oi.a, a) || !check_operand(this, oi.b, b) ||
        !check_operand(this, oi.c, c))
        return false;
    IRInst in;
    init_inst(&in, op);
    in.a = a; in.b = b; in.c = c;
    return push_inst(this, in);
}

bool IRFunc::emit_imm(RegOp op, uint32_t a, uint32_t b, int32_t imm)
{
    if (!ok())
        return false;
    if ((uint16_t)op >= (uint16_t)RegOp::count)
        return fail("emit_imm: undefined opcode");
    const RegOpInfo &oi = reg_op_table[(size_t)op];
    if (oi.cls != InstClass::RI && oi.cls != InstClass::RRI)
        return fail("emit_imm: opcode has no immediate");
    if (!check_operand(this, oi.a, a) || !check_operand(this, oi.b, b))
        return false;
    IRInst in;
    init_inst(&in, op);
    in.a = a; in.b = b; in.imm = imm;
    return push_inst(this, in);
}

bool IRFunc::emit_k(RegOp op, uint32_t a, uint32_t b, uint32_t k)
{
    if (!ok())
        return false;
    if ((uint16_t)op >= (uint16_t)RegOp::count)
        return fail("emit_k: undefined opcode");
    const RegOpInfo &oi = reg_op_table[(size_t)op];
    if (oi.cls != InstClass::RK && oi.cls != InstClass::RRK)
        return fail("emit_k: opcode has no constant");
    if (!check_operand(this, oi.a, a) || !check_operand(this, oi.b, b))
        return false;
    if (k >= nconsts || consts[k].kind != oi.kconst)
        return fail("emit_k: constant missing or of the wrong kind");
    IRInst in;
    init_inst(&in, op);
    in.a = a; in.b = b; in.k = k;
    return push_inst(this, in);
}

bool IRFunc::emit_jump(RegOp op, uint32_t a, uint32_t b, uint32_t label)
{
    if (!ok())
        return false;
    if ((uint16_t)op >= (uint16_t)RegOp::count)
        return fail("emit_jump: undefined opcode");
    const RegOpInfo &oi = reg_op_table[(size_t)op];
    if (oi.cls != InstClass::J && oi.cls != InstClass::RJ && oi.cls != InstClass::RRJ)
        return fail("emit_jump: opcode is not a jump");
    if (!check_operand(this, oi.a, a) || !check_operand(this, oi.b, b))
        return false;
    if (label >= nlabels)
        return fail("emit_jump: unknown label");
    IRInst in;
    init_inst(&in, op);
    in.a = a; in.b = b; in.label = label;
    return push_inst(this, in);
}

bool IRFunc::emit_call(RegOp op, uint32_t dst, uint32_t callee, uint32_t thisreg,
                       const uint32_t *argv, uint32_t argc, uint32_t k)
{
    if (!ok())
        return false;
    if ((uint16_t)op >= (uint16_t)RegOp::count)
        return fail("emit_call: undefined opcode");
    const RegOpInfo &oi = reg_op_table[(size_t)op];
    if (oi.cls != InstClass::CALL)
        return fail("emit_call: opcode is not a call");
    if (!check_operand(this, oi.a, dst))
        return false;
    /* the callee and the this value are generic values; typed direct calls
       (calld) take their arguments in any register type */
    if (callee == IR_NO_REG || callee >= nregs || reg_types[callee] != RegType::any)
        return fail("emit_call: callee must be an any register");
    if (reg_op_has_this((uint16_t)op)) {
        if (thisreg == IR_NO_REG || thisreg >= nregs || reg_types[thisreg] != RegType::any)
            return fail("emit_call: this must be an any register");
    } else if (thisreg != IR_NO_REG) {
        return fail("emit_call: this is only valid for callm and callnewt");
    }
    if (argc > IR_MAX_REGS || (argc && !argv))
        return fail("emit_call: bad argument list");
    bool direct = oi.kconst != ConstKind::none;
    for (uint32_t i = 0; i < argc; i++) {
        if (argv[i] >= nregs)
            return fail("emit_call: argument out of range");
        if (!direct && reg_types[argv[i]] != RegType::any)
            return fail("emit_call: argument must be an any register");
    }
    if (direct) {
        if (k >= nconsts || consts[k].kind != oi.kconst)
            return fail("emit_call: constant missing or of the wrong kind");
    } else if (k != IR_NO_REG) {
        return fail("emit_call: unexpected constant");
    }
    if (!grow(this, (void **)&args, &args_cap, nargs + argc, sizeof(uint32_t), IR_MAX_INSTS))
        return false;
    IRInst in;
    init_inst(&in, op);
    in.a = dst; in.callee = callee; in.thisreg = thisreg; in.k = k;
    in.args_off = nargs;
    in.argc = argc;
    if (!push_inst(this, in))
        return false;
    for (uint32_t i = 0; i < argc; i++)
        args[nargs + i] = argv[i];
    nargs += argc;
    return true;
}

static uint32_t reg_or_zero(uint32_t r) { return r == IR_NO_REG ? 0 : r; }

bool IRFunc::encode(uint32_t **words_out, uint32_t *nwords_out)
{
    *words_out = NULL;
    *nwords_out = 0;
    if (!ok())
        return false;
    if (ninsts == 0)
        return fail("encode: empty function");
    if (!(reg_op_table[insts[ninsts - 1].op].flags & RF_TERM))
        return fail("encode: code can fall off the end");
    for (uint32_t i = 0; i < nlabels; i++) {
        if (label_pos[i] == (int64_t)ninsts)
            return fail("encode: label bound after the last instruction");
    }
    for (uint32_t i = 0; i < ninsts; i++) {
        const RegOpInfo &oi = reg_op_table[insts[i].op];
        if ((oi.flags & RF_BRANCH) && label_pos[insts[i].label] < 0)
            return fail("encode: jump to an unbound label");
    }

    /* instruction word offsets; the size does not depend on jump distances */
    uint32_t *pos = (uint32_t *)al.realloc_fn(al.opaque, NULL, ((size_t)ninsts + 1) * sizeof(uint32_t));
    uint8_t *wide = (uint8_t *)al.realloc_fn(al.opaque, NULL, ninsts);
    if (!pos || !wide) {
        al.realloc_fn(al.opaque, pos, 0);
        al.realloc_fn(al.opaque, wide, 0);
        return fail("out of memory");
    }
    uint32_t total = 0;
    bool ok_ = true;
    for (uint32_t i = 0; i < ninsts && ok_; i++) {
        const IRInst &in = insts[i];
        const RegOpInfo &oi = reg_op_table[in.op];
        bool w = false;
        if (oi.cls != InstClass::N && oi.cls != InstClass::J) {
            uint32_t regs[3] = { in.a, in.b, in.c };
            for (int j = 0; j < 3; j++)
                if (regs[j] != IR_NO_REG && regs[j] > 0xff)
                    w = true;
            if (oi.cls == InstClass::CALL) {
                if (in.callee > 0xff || (in.thisreg != IR_NO_REG && in.thisreg > 0xff) ||
                    in.argc > 0xff)
                    w = true;
                for (uint32_t j = 0; j < in.argc; j++)
                    if (args[in.args_off + j] > 0xff)
                        w = true;
            }
        }
        wide[i] = w;
        uint32_t n = reg_inst_words((uint16_t)(in.op | (w ? REG_OP_WIDE : 0)), in.argc);
        pos[i] = total;
        if (n == 0 || total + n > IR_MAX_WORDS)
            ok_ = false;
        else
            total += n;
    }
    pos[ninsts] = total;
    uint32_t *out = NULL;
    if (ok_)
        out = (uint32_t *)al.realloc_fn(al.opaque, NULL, (size_t)total * sizeof(uint32_t));
    if (!ok_ || !out) {
        al.realloc_fn(al.opaque, pos, 0);
        al.realloc_fn(al.opaque, wide, 0);
        return fail(ok_ ? "out of memory" : "encode: function too large");
    }
    for (uint32_t i = 0; i < ninsts; i++) {
        const IRInst &in = insts[i];
        const RegOpInfo &oi = reg_op_table[in.op];
        int32_t off = 0;
        if (oi.flags & RF_BRANCH) {
            uint32_t next = pos[i + 1];
            off = (int32_t)((int64_t)pos[label_pos[in.label]] - (int64_t)next);
        }
        uint32_t n = reg_encode(out + pos[i], (RegOp)in.op, wide[i] != 0,
                                reg_or_zero(in.a), reg_or_zero(in.b), reg_or_zero(in.c),
                                oi.cls == InstClass::RI || oi.cls == InstClass::RRI ? in.imm : off,
                                reg_or_zero(in.k), in.callee == IR_NO_REG ? 0 : in.callee,
                                reg_or_zero(in.thisreg),
                                in.argc ? args + in.args_off : NULL, in.argc);
        if (n != pos[i + 1] - pos[i]) {
            al.realloc_fn(al.opaque, pos, 0);
            al.realloc_fn(al.opaque, wide, 0);
            al.realloc_fn(al.opaque, out, 0);
            return fail("encode: internal length mismatch");
        }
    }
    al.realloc_fn(al.opaque, pos, 0);
    al.realloc_fn(al.opaque, wide, 0);
    *words_out = out;
    *nwords_out = total;
    return true;
}

void ir_free_words(const IRAllocator &al, uint32_t *words)
{
    al.realloc_fn(al.opaque, words, 0);
}

void ir_dump_inst(const IRFunc &f, uint32_t index, char *buf, size_t size)
{
    if (index >= f.ninsts) {
        if (size)
            buf[0] = 0;
        return;
    }
    const IRInst &in = f.insts[index];
    const RegOpInfo &oi = reg_op_table[in.op];
    char tmp[256];
    int n = 0;
    #define PUT(...) do { if (n < (int)sizeof(tmp)) n += snprintf(tmp + n, sizeof(tmp) - n, __VA_ARGS__); } while (0)
    PUT("%s", oi.name);
    const char *sep = " ";
    uint32_t regs[3] = { in.a, in.b, in.c };
    if (oi.cls != InstClass::CALL) {
        for (int i = 0; i < 3; i++) {
            if (regs[i] != IR_NO_REG) {
                PUT("%sv%u", sep, regs[i]);
                sep = ", ";
            }
        }
    } else {
        if (in.a != IR_NO_REG) {
            PUT("%sv%u", sep, in.a);
            sep = ", ";
        }
        PUT("%sv%u", sep, in.callee);
        sep = ", ";
        if (in.thisreg != IR_NO_REG)
            PUT(" this=v%u", in.thisreg);
    }
    if (oi.cls == InstClass::RI || oi.cls == InstClass::RRI)
        PUT("%s#%d", sep, in.imm);
    if (in.k != IR_NO_REG)
        PUT("%sk%u", sep, in.k);
    if (in.label != IR_NO_LABEL)
        PUT("%sL%u", sep, in.label);
    if (oi.cls == InstClass::CALL) {
        PUT(" (");
        for (uint32_t i = 0; i < in.argc; i++)
            PUT("%sv%u", i ? ", " : "", f.args[in.args_off + i]);
        PUT(")");
    }
    #undef PUT
    if (size) {
        size_t m = (size_t)n < size - 1 ? (size_t)n : size - 1;
        memcpy(buf, tmp, m);
        buf[m] = 0;
    }
}
