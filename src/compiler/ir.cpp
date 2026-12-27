/*
 * Typed register IR: builder, checks and encoder (see ir.h).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "compiler/ir.h"
#include "vm/inst.h"

static void *defaultReallocate(void *opaque, void *pointer, size_t size)
{
    (void)opaque;
    if (size == 0) {
        free(pointer);
        return NULL;
    }
    return realloc(pointer, size);
}

const IRAllocator irDefaultAllocator = { NULL, defaultReallocate };

bool IRFunc::fail(const char *msg)
{
    if (!error)
        error = msg;
    return false;
}

void IRFunc::initialize(const IRAllocator &allocator)
{
    memset(this, 0, sizeof(*this));
    al = allocator;
}

void IRFunc::destroy()
{
    al.reallocateFunction(al.opaque, registerTypes, 0);
    al.reallocateFunction(al.opaque, consts, 0);
    al.reallocateFunction(al.opaque, instructions, 0);
    al.reallocateFunction(al.opaque, arguments, 0);
    al.reallocateFunction(al.opaque, labelPosition, 0);
    IRAllocator keep = al;
    memset(this, 0, sizeof(*this));
    al = keep;
}

/* make room for need elements of size esz in *pp */
static bool grow(IRFunc *f, void **pp, uint32_t *cap, uint32_t need, size_t esz,
                 uint32_t maximumN)
{
    if (need <= *cap)
        return true;
    if (need > maximumN)
        return f->fail("limit exceeded");
    uint32_t n = *cap + *cap / 2;
    if (n < need)
        n = need;
    if (n < 16)
        n = 16;
    if (n > maximumN)
        n = maximumN;
    if ((size_t)n > SIZE_MAX / esz)
        return f->fail("out of memory");
    void *p = f->al.reallocateFunction(f->al.opaque, *pp, (size_t)n * esz);
    if (!p)
        return f->fail("out of memory");
    *pp = p;
    *cap = n;
    return true;
}

uint32_t IRFunc::newRegister(IRType t)
{
    if (!ok())
        return IR_NO_REG;
    if (t == IRType::none) {
        fail("register without a type");
        return IR_NO_REG;
    }
    if (!grow(this, (void **)&registerTypes, &registersCap, registerCount + 1, sizeof(IRType), IR_MAX_REGS))
        return IR_NO_REG;
    registerTypes[registerCount] = t;
    return registerCount++;
}

uint32_t IRFunc::newLabel()
{
    if (!ok())
        return IR_NO_LABEL;
    if (!grow(this, (void **)&labelPosition, &labelsCap, nlabels + 1, sizeof(int64_t), IR_MAX_LABELS))
        return IR_NO_LABEL;
    labelPosition[nlabels] = -1;
    return nlabels++;
}

bool IRFunc::bind(uint32_t label)
{
    if (!ok())
        return false;
    if (label >= nlabels)
        return fail("bind: unknown label");
    if (labelPosition[label] >= 0)
        return fail("bind: label bound twice");
    labelPosition[label] = (int64_t)ninsts;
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
    if (!grow(this, (void **)&consts, &constsCap, nconsts + 1, sizeof(IRConst), IR_MAX_CONSTS))
        return IR_NO_REG;
    consts[nconsts].kind = kind;
    consts[nconsts].payload = payload;
    return nconsts++;
}

/* a register operand must be present with the right type, or absent */
static bool checkOperand(IRFunc *f, const Operand &want, uint32_t reg)
{
    if (!want.present()) {
        if (reg != IR_NO_REG)
            return f->fail("unexpected register operand");
        return true;
    }
    if (reg == IR_NO_REG || reg >= f->registerCount)
        return f->fail("register operand out of range");
    if (!typeAccepts(want, f->registerTypes[reg]))
        return f->fail("register operand type mismatch");
    return true;
}

static bool pushInstruction(IRFunc *f, const IRInst &in)
{
    if (!grow(f, (void **)&f->instructions, &f->instructionsCap, f->ninsts + 1, sizeof(IRInst), IR_MAX_INSTS))
        return false;
    f->instructions[f->ninsts] = in;
    f->instructions[f->ninsts++].sourceProgramCounter = f->currentSourceProgramCounter;
    return true;
}

static void initializeInstruction(IRInst *in, IROp op)
{
    memset(in, 0, sizeof(*in));
    in->op = (uint16_t)op;
    in->a = in->b = in->c = IR_NO_REG;
    in->k = IR_NO_REG;
    in->label = IR_NO_LABEL;
    in->callee = in->thisreg = IR_NO_REG;
}

bool IRFunc::emit(IROp op, uint32_t a, uint32_t b, uint32_t c)
{
    if (!ok())
        return false;
    if ((uint16_t)op >= (uint16_t)IROp::count)
        return fail("emit: undefined opcode");
    const RegOpInfo &oi = operationTable[(size_t)op];
    if (oi.cls != InstClass::N && oi.cls != InstClass::R1 &&
        oi.cls != InstClass::R2 && oi.cls != InstClass::R3)
        return fail("emit: opcode needs another emit function");
    if (!checkOperand(this, oi.a, a) || !checkOperand(this, oi.b, b) ||
        !checkOperand(this, oi.c, c))
        return false;
    IRInst in;
    initializeInstruction(&in, op);
    in.a = a; in.b = b; in.c = c;
    return pushInstruction(this, in);
}

bool IRFunc::emitImm(IROp op, uint32_t a, uint32_t b, int32_t imm)
{
    if (!ok())
        return false;
    if ((uint16_t)op >= (uint16_t)IROp::count)
        return fail("emit_imm: undefined opcode");
    const RegOpInfo &oi = operationTable[(size_t)op];
    if (oi.cls != InstClass::RI && oi.cls != InstClass::RRI)
        return fail("emit_imm: opcode has no immediate");
    if (!checkOperand(this, oi.a, a) || !checkOperand(this, oi.b, b))
        return false;
    IRInst in;
    initializeInstruction(&in, op);
    in.a = a; in.b = b; in.imm = imm;
    return pushInstruction(this, in);
}

bool IRFunc::emitK(IROp op, uint32_t a, uint32_t b, uint32_t k)
{
    if (!ok())
        return false;
    if ((uint16_t)op >= (uint16_t)IROp::count)
        return fail("emit_k: undefined opcode");
    const RegOpInfo &oi = operationTable[(size_t)op];
    if (oi.cls != InstClass::RK && oi.cls != InstClass::RRK)
        return fail("emit_k: opcode has no constant");
    if (!checkOperand(this, oi.a, a) || !checkOperand(this, oi.b, b))
        return false;
    if (k >= nconsts || consts[k].kind != oi.kconst)
        return fail("emit_k: constant missing or of the wrong kind");
    IRInst in;
    initializeInstruction(&in, op);
    in.a = a; in.b = b; in.k = k;
    return pushInstruction(this, in);
}

bool IRFunc::emit_jump(IROp op, uint32_t a, uint32_t b, uint32_t label)
{
    if (!ok())
        return false;
    if ((uint16_t)op >= (uint16_t)IROp::count)
        return fail("emit_jump: undefined opcode");
    const RegOpInfo &oi = operationTable[(size_t)op];
    if (oi.cls != InstClass::J && oi.cls != InstClass::RJ && oi.cls != InstClass::RRJ)
        return fail("emit_jump: opcode is not a jump");
    if (!checkOperand(this, oi.a, a) || !checkOperand(this, oi.b, b))
        return false;
    if (label >= nlabels)
        return fail("emit_jump: unknown label");
    IRInst in;
    initializeInstruction(&in, op);
    in.a = a; in.b = b; in.label = label;
    return pushInstruction(this, in);
}

bool IRFunc::emitCall(IROp op, uint32_t destination, uint32_t callee, uint32_t thisreg,
                       const uint32_t *argumentValues, uint32_t argumentCount, uint32_t k)
{
    if (!ok())
        return false;
    if ((uint16_t)op >= (uint16_t)IROp::count)
        return fail("emit_call: undefined opcode");
    const RegOpInfo &oi = operationTable[(size_t)op];
    if (oi.cls != InstClass::CALL)
        return fail("emit_call: opcode is not a call");
    if (!checkOperand(this, oi.a, destination))
        return false;
    /* the callee and the this value are generic values; typed direct calls
       (calld) take their arguments in any register type */
    if (callee == IR_NO_REG || callee >= registerCount || registerTypes[callee] != IRType::any)
        return fail("emit_call: callee must be an any register");
    if (operationHasThis((uint16_t)op)) {
        if (thisreg == IR_NO_REG || thisreg >= registerCount || registerTypes[thisreg] != IRType::any)
            return fail("emit_call: this must be an any register");
    } else if (thisreg != IR_NO_REG) {
        return fail("emit_call: this is only valid for callm and callnewt");
    }
    if (argumentCount > IR_MAX_REGS || (argumentCount && !argumentValues))
        return fail("emit_call: bad argument list");
    bool direct = oi.kconst != ConstKind::none;
    for (uint32_t i = 0; i < argumentCount; i++) {
        if (argumentValues[i] >= registerCount)
            return fail("emit_call: argument out of range");
        if (!direct && registerTypes[argumentValues[i]] != IRType::any)
            return fail("emit_call: argument must be an any register");
    }
    if (direct) {
        if (k >= nconsts || consts[k].kind != oi.kconst)
            return fail("emit_call: constant missing or of the wrong kind");
    } else if (k != IR_NO_REG) {
        return fail("emit_call: unexpected constant");
    }
    if (!grow(this, (void **)&arguments, &argumentsCap, parameterCount + argumentCount, sizeof(uint32_t), IR_MAX_INSTS))
        return false;
    IRInst in;
    initializeInstruction(&in, op);
    in.a = destination; in.callee = callee; in.thisreg = thisreg; in.k = k;
    in.argumentsOff = parameterCount;
    in.argumentCount = argumentCount;
    if (!pushInstruction(this, in))
        return false;
    for (uint32_t i = 0; i < argumentCount; i++)
        arguments[parameterCount + i] = argumentValues[i];
    parameterCount += argumentCount;
    return true;
}

static uint32_t registerOrZero(uint32_t r) { return r == IR_NO_REG ? 0 : r; }

bool IRFunc::encode(uint32_t **wordsOut, uint32_t *nwordsOut)
{
    *wordsOut = NULL;
    *nwordsOut = 0;
    if (!ok())
        return false;
    if (ninsts == 0)
        return fail("encode: empty function");
    if (!(operationTable[instructions[ninsts - 1].op].flags & RF_TERM))
        return fail("encode: code can fall off the end");
    for (uint32_t i = 0; i < nlabels; i++) {
        if (labelPosition[i] == (int64_t)ninsts)
            return fail("encode: label bound after the last instruction");
    }
    for (uint32_t i = 0; i < ninsts; i++) {
        const RegOpInfo &oi = operationTable[instructions[i].op];
        if ((oi.flags & RF_BRANCH) && labelPosition[instructions[i].label] < 0)
            return fail("encode: jump to an unbound label");
    }

    /* instruction word offsets; the size does not depend on jump distances */
    uint32_t *position = (uint32_t *)al.reallocateFunction(al.opaque, NULL, ((size_t)ninsts + 1) * sizeof(uint32_t));
    uint8_t *wide = (uint8_t *)al.reallocateFunction(al.opaque, NULL, ninsts);
    if (!position || !wide) {
        al.reallocateFunction(al.opaque, position, 0);
        al.reallocateFunction(al.opaque, wide, 0);
        return fail("out of memory");
    }
    uint32_t total = 0;
    bool ok_ = true;
    for (uint32_t i = 0; i < ninsts && ok_; i++) {
        const IRInst &in = instructions[i];
        const RegOpInfo &oi = operationTable[in.op];
        bool w = false;
        if (oi.cls != InstClass::N && oi.cls != InstClass::J) {
            uint32_t registers[3] = { in.a, in.b, in.c };
            for (int j = 0; j < 3; j++)
                if (registers[j] != IR_NO_REG && registers[j] > 0xff)
                    w = true;
            if (oi.cls == InstClass::CALL) {
                if (in.callee > 0xff || (in.thisreg != IR_NO_REG && in.thisreg > 0xff) ||
                    in.argumentCount > 0xff)
                    w = true;
                for (uint32_t j = 0; j < in.argumentCount; j++)
                    if (arguments[in.argumentsOff + j] > 0xff)
                        w = true;
            }
        }
        wide[i] = w;
        uint32_t n = instructionWords((uint16_t)(in.op | (w ? REG_OP_WIDE : 0)), in.argumentCount);
        position[i] = total;
        if (n == 0 || total + n > IR_MAX_WORDS)
            ok_ = false;
        else
            total += n;
    }
    position[ninsts] = total;
    uint32_t *out = NULL;
    if (ok_)
        out = (uint32_t *)al.reallocateFunction(al.opaque, NULL, (size_t)total * sizeof(uint32_t));
    if (!ok_ || !out) {
        al.reallocateFunction(al.opaque, position, 0);
        al.reallocateFunction(al.opaque, wide, 0);
        return fail(ok_ ? "out of memory" : "encode: function too large");
    }
    for (uint32_t i = 0; i < ninsts; i++) {
        const IRInst &in = instructions[i];
        const RegOpInfo &oi = operationTable[in.op];
        int32_t off = 0;
        if (oi.flags & RF_BRANCH) {
            uint32_t next = position[i + 1];
            off = (int32_t)((int64_t)position[labelPosition[in.label]] - (int64_t)next);
        }
        uint32_t n = instructionEncode(out + position[i], (IROp)in.op, wide[i] != 0,
                                registerOrZero(in.a), registerOrZero(in.b), registerOrZero(in.c),
                                oi.cls == InstClass::RI || oi.cls == InstClass::RRI ? in.imm : off,
                                registerOrZero(in.k), in.callee == IR_NO_REG ? 0 : in.callee,
                                registerOrZero(in.thisreg),
                                in.argumentCount ? arguments + in.argumentsOff : NULL, in.argumentCount);
        if (n != position[i + 1] - position[i]) {
            al.reallocateFunction(al.opaque, position, 0);
            al.reallocateFunction(al.opaque, wide, 0);
            al.reallocateFunction(al.opaque, out, 0);
            return fail("encode: internal length mismatch");
        }
    }
    al.reallocateFunction(al.opaque, position, 0);
    al.reallocateFunction(al.opaque, wide, 0);
    *wordsOut = out;
    *nwordsOut = total;
    return true;
}

void irFreeWords(const IRAllocator &al, uint32_t *words)
{
    al.reallocateFunction(al.opaque, words, 0);
}

void irDumpInstruction(const IRFunc &f, uint32_t index, char *buffer, size_t size)
{
    if (index >= f.ninsts) {
        if (size)
            buffer[0] = 0;
        return;
    }
    const IRInst &in = f.instructions[index];
    const RegOpInfo &oi = operationTable[in.op];
    char temporary[256];
    int n = 0;
    #define PUT(...) do { if (n < (int)sizeof(temporary)) n += snprintf(temporary + n, sizeof(temporary) - n, __VA_ARGS__); } while (0)
    PUT("%s", oi.name);
    const char *sep = " ";
    uint32_t registers[3] = { in.a, in.b, in.c };
    if (oi.cls != InstClass::CALL) {
        for (int i = 0; i < 3; i++) {
            if (registers[i] != IR_NO_REG) {
                PUT("%sv%u", sep, registers[i]);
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
        for (uint32_t i = 0; i < in.argumentCount; i++)
            PUT("%sv%u", i ? ", " : "", f.arguments[in.argumentsOff + i]);
        PUT(")");
    }
    #undef PUT
    if (size) {
        size_t m = (size_t)n < size - 1 ? (size_t)n : size - 1;
        memcpy(buffer, temporary, m);
        buffer[m] = 0;
    }
}
