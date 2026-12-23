/*
 * Stack bytecode to register IR conversion (see stack2reg.h).
 */
#include <stdint.h>
#include <string.h>
#include "compiler/stack2reg.h"

/* ---- the stack opcode table, numbered like the engine's opcodes ---- */

#ifndef SHORT_OPCODES
#define SHORT_OPCODES 1
#endif

enum S2ROp {
#define FMT(f)
#define DEF(id, size, n_pop, n_push, f) OPS_ ## id,
#define def(id, size, n_pop, n_push, f)
#include "vm/quickjs-opcode.h"
#undef def
#undef DEF
#undef FMT
    OPS_COUNT,
};

enum S2RFmt {
#define FMT(f) FMT_ ## f,
#define DEF(id, size, n_pop, n_push, f)
#include "vm/quickjs-opcode.h"
#undef DEF
#undef FMT
};

struct S2ROpInfo {
    const char *name;
    uint8_t size, n_pop, n_push, fmt;
};

static const S2ROpInfo op_table[OPS_COUNT] = {
#define FMT(f)
#define DEF(id, size, n_pop, n_push, f) { #id, size, n_pop, n_push, FMT_ ## f },
#define def(id, size, n_pop, n_push, f)
#include "vm/quickjs-opcode.h"
#undef def
#undef DEF
#undef FMT
};

unsigned s2r_op_count(void) { return OPS_COUNT; }

bool s2r_op_info(unsigned op, const char **name, unsigned *size,
                 unsigned *n_pop, unsigned *n_push)
{
    if (op >= OPS_COUNT)
        return false;
    const S2ROpInfo &oi = op_table[op];
    if (name) *name = oi.name;
    if (size) *size = oi.size;
    if (n_pop) *n_pop = oi.n_pop;
    if (n_push) *n_push = oi.n_push;
    return true;
}

/* ---- what the converter handles ---- */

enum Kind : uint8_t {
    K_NONE,         /* unsupported */
    K_NOP,
    K_PUSH_INT, K_PUSH_CONST, K_PUSH_ATOM, K_PUSH_EMPTY_STRING, K_FCLOSURE,
    K_PUSH_UNDEF, K_PUSH_NULL, K_PUSH_TRUE, K_PUSH_FALSE, K_OBJECT,
    K_DROP, K_SHUFFLE,
    K_GET_LOC, K_PUT_LOC, K_SET_LOC, K_GET_ARG, K_PUT_ARG, K_SET_ARG,
    K_INC_LOC, K_DEC_LOC, K_ADD_LOC,
    K_BIN, K_UN, K_CMP, K_LNOT, K_TYPEOF,
    K_IF_FALSE, K_IF_TRUE, K_GOTO,
    K_GET_FIELD, K_GET_FIELD2, K_PUT_FIELD, K_GET_LENGTH,
    K_GET_ARRAY_EL, K_GET_ARRAY_EL2, K_GET_ARRAY_EL3, K_PUT_ARRAY_EL,
    K_SPECIAL, K_ARRAY_FROM,
    K_CALL, K_CALL_METHOD, K_TAIL_CALL, K_TAIL_CALL_METHOD,
    K_RETURN, K_RETURN_UNDEF, K_THROW,
    K_GET_VAR, K_PUT_VAR,
    K_GET_VAR_REF, K_PUT_VAR_REF, K_SET_VAR_REF, K_PUSH_THIS,
    K_DEFINE_FIELD, K_SET_NAME, K_REGEXP, K_DELETE, K_TEST1,
    K_POST_INC, K_POST_DEC, K_CALL_CONSTRUCTOR,
    K_CHECK_I32, K_CHECK_F64, K_BIN_I32, K_CHECK_ARR, K_GET_EL, K_PUT_EL,
    K_SET_LOC_UNINIT, K_GET_LOC_CHECK, K_PUT_LOC_CHECK, K_PUT_LOC_INIT, K_PRIVATE_IN, K_THROW_ERROR, K_USING_CHECK, K_DELETE_VAR,
    K_AWAIT, K_YIELD, K_INITIAL_YIELD, K_RETURN_ASYNC,
    K_CATCH, K_GOSUB, K_RET, K_NIP_CATCH,
    K_REST, K_APPEND, K_DEFINE_ARRAY_EL, K_TO_OBJECT, K_TO_PROPKEY, K_COPY_DATA, K_CLOSE_LOC,
    K_SET_LOC_CHECK, K_GET_VAR_REF_CHECK, K_PUT_VAR_REF_CHECK, K_PUT_VAR_REF_INIT,
    K_DEFINE_CLASS, K_DEFINE_METHOD, K_CHECK_CTOR, K_INIT_CTOR, K_GET_SUPER, K_SET_HOME,
    K_SET_PROTO, K_CHECK_BRAND, K_ADD_BRAND, K_GET_PRIV, K_PUT_PRIV, K_DEF_PRIV,
    K_GET_SUPER_VALUE, K_PUT_SUPER_VALUE, K_SET_NAME_COMPUTED, K_IMPORT, K_CHECK_CTOR_RET, K_PRIVATE_SYMBOL,
    K_FOR_OF_START, K_FOR_OF_NEXT, K_FOR_IN_START, K_FOR_IN_NEXT, K_ITER_CLOSE,
    K_FOR_AWAIT_START, K_FOR_AWAIT_NEXT, K_ITER_NEXT, K_ITER_CALL, K_ITER_CHECK, K_ITER_GETVD, K_YIELD_STAR, K_USING_INIT, K_USING_DISPOSE, K_USING_DISPOSE_ASYNC, K_USING_MERGE, K_USING_END, K_APPLY, K_PUSH_BIGINT, K_WITH, K_MAKE_REF, K_MAKE_GREF, K_GET_REF_VALUE, K_PUT_REF_VALUE, K_EVAL, K_APPLY_EVAL,
};

static Kind kind_of(unsigned op)
{
    switch (op) {
    case OPS_nop: return K_NOP;
    case OPS_push_i32: case OPS_push_minus1: case OPS_push_0: case OPS_push_1:
    case OPS_push_2:
    case OPS_push_i8: case OPS_push_i16:
        return K_PUSH_INT;
    case OPS_push_const: case OPS_push_const8: return K_PUSH_CONST;
    case OPS_push_atom_value: return K_PUSH_ATOM;
    case OPS_push_empty_string: return K_PUSH_EMPTY_STRING;
    case OPS_fclosure: case OPS_fclosure8: return K_FCLOSURE;
    case OPS_undefined: return K_PUSH_UNDEF;
    case OPS_null: return K_PUSH_NULL;
    case OPS_push_true: return K_PUSH_TRUE;
    case OPS_push_false: return K_PUSH_FALSE;
    case OPS_object: return K_OBJECT;
    case OPS_drop: return K_DROP;
    case OPS_nip: case OPS_nip1: case OPS_dup: case OPS_dup1: case OPS_dup2:
    case OPS_dup3: case OPS_insert2: case OPS_insert3: case OPS_insert4:
    case OPS_perm3: case OPS_perm4: case OPS_perm5: case OPS_swap:
    case OPS_swap2: case OPS_rot3l: case OPS_rot3r: case OPS_rot4l:
    case OPS_rot5l:
        return K_SHUFFLE;
    case OPS_get_loc: case OPS_get_loc8: case OPS_get_loc0: case OPS_get_loc1:
    case OPS_get_loc2: case OPS_get_loc3:
        return K_GET_LOC;
    case OPS_put_loc: case OPS_put_loc8: case OPS_put_loc0: case OPS_put_loc1:
    case OPS_put_loc2: case OPS_put_loc3:
        return K_PUT_LOC;
    case OPS_set_loc: case OPS_set_loc8: case OPS_set_loc0: case OPS_set_loc1:
    case OPS_set_loc2: case OPS_set_loc3:
        return K_SET_LOC;
    case OPS_get_arg: case OPS_get_arg0: case OPS_get_arg1: case OPS_get_arg2:
    case OPS_get_arg3:
        return K_GET_ARG;
    case OPS_put_arg: case OPS_put_arg0: case OPS_put_arg1: case OPS_put_arg2:
    case OPS_put_arg3:
        return K_PUT_ARG;
    case OPS_set_arg: case OPS_set_arg0: case OPS_set_arg1: case OPS_set_arg2:
    case OPS_set_arg3:
        return K_SET_ARG;
    case OPS_inc_loc: return K_INC_LOC;
    case OPS_dec_loc: return K_DEC_LOC;
    case OPS_add_loc: return K_ADD_LOC;
    case OPS_mul: case OPS_div: case OPS_mod: case OPS_add: case OPS_sub:
    case OPS_pow: case OPS_shl: case OPS_sar: case OPS_shr: case OPS_and:
    case OPS_xor: case OPS_or:
        return K_BIN;
    case OPS_neg: case OPS_plus: case OPS_not: case OPS_inc: case OPS_dec:
        return K_UN;
    case OPS_lt: case OPS_lte: case OPS_gt: case OPS_gte: case OPS_eq:
    case OPS_neq: case OPS_strict_eq: case OPS_strict_neq: case OPS_instanceof:
    case OPS_in:
        return K_CMP;
    case OPS_lnot: return K_LNOT;
    case OPS_typeof: return K_TYPEOF;
    case OPS_if_false: case OPS_if_false8: return K_IF_FALSE;
    case OPS_if_true: case OPS_if_true8: return K_IF_TRUE;
    case OPS_goto: case OPS_goto8: case OPS_goto16: return K_GOTO;
    case OPS_get_field: return K_GET_FIELD;
    case OPS_get_field2: return K_GET_FIELD2;
    case OPS_put_field: return K_PUT_FIELD;
    case OPS_get_length: return K_GET_LENGTH;
    case OPS_get_array_el: return K_GET_ARRAY_EL;
    case OPS_get_array_el2: return K_GET_ARRAY_EL2;
    case OPS_get_array_el3: return K_GET_ARRAY_EL3;
    case OPS_special_object: return K_SPECIAL;
    case OPS_array_from: return K_ARRAY_FROM;
    case OPS_put_array_el: return K_PUT_ARRAY_EL;
    case OPS_call: case OPS_call0: case OPS_call1: case OPS_call2:
    case OPS_call3:
        return K_CALL;
    case OPS_call_method: return K_CALL_METHOD;
    case OPS_tail_call: return K_TAIL_CALL;
    case OPS_tail_call_method: return K_TAIL_CALL_METHOD;
    case OPS_return: return K_RETURN;
    case OPS_return_undef: return K_RETURN_UNDEF;
    case OPS_throw: return K_THROW;
    case OPS_get_var_ref: case OPS_get_var_ref0: case OPS_get_var_ref1:
    case OPS_get_var_ref2: case OPS_get_var_ref3:
        return K_GET_VAR_REF;
    case OPS_put_var_ref: case OPS_put_var_ref0: case OPS_put_var_ref1:
    case OPS_put_var_ref2: case OPS_put_var_ref3:
        return K_PUT_VAR_REF;
    case OPS_set_var_ref: case OPS_set_var_ref0: case OPS_set_var_ref1:
    case OPS_set_var_ref2: case OPS_set_var_ref3:
        return K_SET_VAR_REF;
    case OPS_push_this: return K_PUSH_THIS;
    case OPS_define_field: return K_DEFINE_FIELD;
    case OPS_set_name: return K_SET_NAME;
    case OPS_regexp: return K_REGEXP;
    case OPS_delete: return K_DELETE;
    case OPS_typeof_is_undefined: case OPS_typeof_is_function:
    case OPS_is_undefined: case OPS_is_null:
    case OPS_is_undefined_or_null:
        return K_TEST1;
    case OPS_post_inc: return K_POST_INC;
    case OPS_post_dec: return K_POST_DEC;
    case OPS_call_constructor: return K_CALL_CONSTRUCTOR;
    case OPS_set_loc_uninitialized: return K_SET_LOC_UNINIT;
    case OPS_get_loc_check: case OPS_get_loc_checkthis: return K_GET_LOC_CHECK;
    case OPS_put_loc_check_init: return K_PUT_LOC_INIT;
    case OPS_private_in: return K_PRIVATE_IN;
    case OPS_throw_error: return K_THROW_ERROR;
    case OPS_await: return K_AWAIT;
    case OPS_yield: return K_YIELD;
    case OPS_initial_yield: return K_INITIAL_YIELD;
    case OPS_return_async: return K_RETURN_ASYNC;
    case OPS_using_check: return K_USING_CHECK;
    case OPS_delete_var: return K_DELETE_VAR;
    case OPS_put_var_init: return K_PUT_VAR;
    case OPS_put_loc_check: return K_PUT_LOC_CHECK;
    case OPS_check_i32: return K_CHECK_I32;
    case OPS_check_f64: return K_CHECK_F64;
    case OPS_check_type: return K_CHECK_ARR;
    case OPS_get_el_f64: case OPS_get_el_i32: return K_GET_EL;
    case OPS_put_el_f64: case OPS_put_el_i32: return K_PUT_EL;
    case OPS_add_i32: case OPS_sub_i32: case OPS_mul_i32: return K_BIN_I32;
    case OPS_rest: return K_REST;
    case OPS_append: return K_APPEND;
    case OPS_define_array_el: return K_DEFINE_ARRAY_EL;
    case OPS_to_object: return K_TO_OBJECT;
    case OPS_to_propkey: return K_TO_PROPKEY;
    case OPS_copy_data_properties: return K_COPY_DATA;
    case OPS_close_loc: return K_CLOSE_LOC;
    case OPS_set_loc_check: return K_SET_LOC_CHECK;
    case OPS_get_var_ref_check: return K_GET_VAR_REF_CHECK;
    case OPS_put_var_ref_check: return K_PUT_VAR_REF_CHECK;
    case OPS_put_var_ref_check_init: return K_PUT_VAR_REF_INIT;
    case OPS_define_class: case OPS_define_class_computed: return K_DEFINE_CLASS;
    case OPS_define_method: case OPS_define_method_computed: return K_DEFINE_METHOD;
    case OPS_check_ctor: return K_CHECK_CTOR;
    case OPS_init_ctor: return K_INIT_CTOR;
    case OPS_get_super: return K_GET_SUPER;
    case OPS_set_home_object: return K_SET_HOME;
    case OPS_set_proto: return K_SET_PROTO;
    case OPS_check_brand: return K_CHECK_BRAND;
    case OPS_add_brand: return K_ADD_BRAND;
    case OPS_get_private_field: return K_GET_PRIV;
    case OPS_put_private_field: return K_PUT_PRIV;
    case OPS_define_private_field: return K_DEF_PRIV;
    case OPS_get_super_value: return K_GET_SUPER_VALUE;
    case OPS_put_super_value: return K_PUT_SUPER_VALUE;
    case OPS_set_name_computed: return K_SET_NAME_COMPUTED;
    case OPS_import: return K_IMPORT;
    case OPS_check_ctor_return: return K_CHECK_CTOR_RET;
    case OPS_private_symbol: return K_PRIVATE_SYMBOL;
    case OPS_for_of_start: return K_FOR_OF_START;
    case OPS_for_of_next: return K_FOR_OF_NEXT;
    case OPS_for_in_start: return K_FOR_IN_START;
    case OPS_for_in_next: return K_FOR_IN_NEXT;
    case OPS_iterator_close: return K_ITER_CLOSE;
    case OPS_using_dispose_init: return K_USING_INIT;
    case OPS_apply: return K_APPLY;
    case OPS_eval: return K_EVAL;
    case OPS_apply_eval: return K_APPLY_EVAL;
    case OPS_make_loc_ref: case OPS_make_arg_ref: case OPS_make_var_ref_ref: return K_MAKE_REF;
    case OPS_make_var_ref: return K_MAKE_GREF;
    case OPS_get_ref_value: return K_GET_REF_VALUE;
    case OPS_put_ref_value: return K_PUT_REF_VALUE;
    case OPS_with_get_var: case OPS_with_put_var: case OPS_with_delete_var:
    case OPS_with_make_ref: case OPS_with_get_ref: return K_WITH;
    case OPS_push_bigint_i32: return K_PUSH_BIGINT;
    case OPS_using_dispose: return K_USING_DISPOSE;
    case OPS_using_dispose_async: return K_USING_DISPOSE_ASYNC;
    case OPS_using_dispose_merge: return K_USING_MERGE;
    case OPS_using_dispose_end: return K_USING_END;
    case OPS_for_await_of_start: return K_FOR_AWAIT_START;
    case OPS_for_await_of_next: return K_FOR_AWAIT_NEXT;
    case OPS_iterator_next: return K_ITER_NEXT;
    case OPS_iterator_call: return K_ITER_CALL;
    case OPS_iterator_check_object: return K_ITER_CHECK;
    case OPS_iterator_get_value_done: return K_ITER_GETVD;
    case OPS_yield_star: case OPS_async_yield_star: return K_YIELD_STAR;
    case OPS_catch: return K_CATCH;
    case OPS_gosub: return K_GOSUB;
    case OPS_ret: return K_RET;
    case OPS_nip_catch: return K_NIP_CATCH;
    case OPS_get_var: return K_GET_VAR;
    case OPS_get_var_undef: return K_GET_VAR;
    case OPS_put_var: return K_PUT_VAR;
    default: return K_NONE;
    }
}

bool s2r_op_supported(unsigned op)
{
    return op < OPS_COUNT && kind_of(op) != K_NONE;
}

/* stack effect on the operand stack after popping: inputs [0, nin) listed
   bottom to top, the outputs are copies of the inputs in order */
struct Shuffle {
    uint8_t nin, nout;
    uint8_t out[6];
};

static const Shuffle *shuffle_of(unsigned op)
{
    static const Shuffle t_nip   = {2, 1, {1}};
    static const Shuffle t_nip1  = {3, 2, {1, 2}};
    static const Shuffle t_dup   = {1, 2, {0, 0}};
    static const Shuffle t_dup1  = {2, 3, {0, 0, 1}};
    static const Shuffle t_dup2  = {2, 4, {0, 1, 0, 1}};
    static const Shuffle t_dup3  = {3, 6, {0, 1, 2, 0, 1, 2}};
    static const Shuffle t_ins2  = {2, 3, {1, 0, 1}};
    static const Shuffle t_ins3  = {3, 4, {2, 0, 1, 2}};
    static const Shuffle t_ins4  = {4, 5, {3, 0, 1, 2, 3}};
    static const Shuffle t_perm3 = {3, 3, {1, 0, 2}};
    static const Shuffle t_perm4 = {4, 4, {2, 0, 1, 3}};
    static const Shuffle t_perm5 = {5, 5, {3, 0, 1, 2, 4}};
    static const Shuffle t_swap  = {2, 2, {1, 0}};
    static const Shuffle t_swap2 = {4, 4, {2, 3, 0, 1}};
    static const Shuffle t_r3l   = {3, 3, {1, 2, 0}};
    static const Shuffle t_r3r   = {3, 3, {2, 0, 1}};
    static const Shuffle t_r4l   = {4, 4, {1, 2, 3, 0}};
    static const Shuffle t_r5l   = {5, 5, {1, 2, 3, 4, 0}};
    switch (op) {
    case OPS_nip: return &t_nip;
    case OPS_nip1: return &t_nip1;
    case OPS_dup: return &t_dup;
    case OPS_dup1: return &t_dup1;
    case OPS_dup2: return &t_dup2;
    case OPS_dup3: return &t_dup3;
    case OPS_insert2: return &t_ins2;
    case OPS_insert3: return &t_ins3;
    case OPS_insert4: return &t_ins4;
    case OPS_perm3: return &t_perm3;
    case OPS_perm4: return &t_perm4;
    case OPS_perm5: return &t_perm5;
    case OPS_swap: return &t_swap;
    case OPS_swap2: return &t_swap2;
    case OPS_rot3l: return &t_r3l;
    case OPS_rot3r: return &t_r3r;
    case OPS_rot4l: return &t_r4l;
    case OPS_rot5l: return &t_r5l;
    default: return NULL;
    }
}

/* ---- operand access (callers have checked pc + size <= len) ---- */

static uint32_t rd_u16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/* number of operands popped, including the variable argument count */
static uint32_t pop_count(unsigned op, const uint8_t *p)
{
    const S2ROpInfo &oi = op_table[op];
    uint32_t n = oi.n_pop;
    if (oi.fmt == FMT_npop || oi.fmt == FMT_npop_u16)
        n += rd_u16(p + 1);
    else if (oi.fmt == FMT_npopx)
        n += (uint32_t)(op - OPS_call0);
    return n;
}

/* ---- the conversion ---- */

namespace {

const uint16_t NO_DEPTH = 0xffff;
const uint32_t MAX_DEPTH = 0xfff0;

struct KEntry {
    uint64_t payload;
    uint32_t kind_plus1; /* 0 = empty */
    uint32_t idx;
};

/* a stack slot that holds no value: the offset of an exception handler (catch) or the
   return address of a finally block (gosub). They are tracked per instruction as a chain */
struct SNode {
    uint32_t key;      /* the target of the catch or gosub */
    uint16_t slot;     /* stack index of the special slot */
    uint16_t parent;   /* node id + 1, 0 if none */
    uint8_t kind;      /* 1 catch, 2 gosub */
    uint8_t level;     /* number of catch handlers in the chain */
};
struct SSite { uint16_t node; uint32_t rp; uint32_t d; };
struct SRet { uint16_t node; uint32_t pc; };
const uint32_t MAX_TRY_NEST = JS_REG_MAX_HANDLERS;

struct Conv {
    const S2RInput *in;
    uint16_t *state;     /* per pc: id + 1 of the innermost special slot, 0 if none */
    SNode *nodes; uint32_t nnodes, node_cap;
    SSite *sites; uint32_t nsites, site_cap;
    SRet *rets; uint32_t nrets, ret_cap;
    IRFunc *f;
    S2RResult *res;

    uint16_t *depth;     /* per pc, NO_DEPTH if not reached */
    uint32_t *label_of;  /* per pc, IR_NO_LABEL if not a jump target */
    uint32_t *work;
    uint32_t nwork;
    uint32_t *argv;      /* call argument scratch */
    uint32_t argv_cap;
    KEntry *kt;          /* constant dedup table */
    uint32_t kt_cap, kt_n;

    uint32_t stack_base; /* register of stack slot 0 */
    uint32_t max_depth;
    uint32_t tmp_bool;
    uint32_t tmp_i32[3];  /* typed temporaries for the use-types operations */
    uint32_t tmp_f64;
    uint32_t scratch[S2R_SCRATCH];

    void *alloc(size_t n) { return f->al.realloc_fn(f->al.opaque, NULL, n); }
    void release(void *p) { if (p) f->al.realloc_fn(f->al.opaque, p, 0); }

    bool fail(const char *msg, uint32_t pc, int op)
    {
        if (!res->error) {
            res->error = msg;
            res->pc = pc;
            res->op = op;
        }
        return false;
    }
    bool ir_ok(uint32_t pc, int op)
    {
        if (f->ok())
            return true;
        return fail(f->error, pc, op);
    }

    uint32_t S(uint32_t d) { return stack_base + d; }

    uint32_t konst(ConstKind kind, uint64_t payload);
    uint32_t nodes_find(uint32_t target)
    {
        for (uint32_t i = 0; i < nnodes; i++)
            if (nodes[i].kind == 2 && nodes[i].key == target)
                return i + 1;
        return 0;
    }
    bool explore();
    bool emit_all();
    bool emit_insn(uint32_t pc, unsigned op, uint32_t d, uint32_t *extra);
    bool emit_shuffle(const Shuffle *sh, uint32_t d);
    bool jump_target(uint32_t pc, unsigned op, uint32_t *target);
    bool local_index(unsigned op, uint32_t pc, uint32_t *idx);
    void free_all();
};

uint32_t Conv::konst(ConstKind kind, uint64_t payload)
{
    uint64_t h = (payload ^ ((uint64_t)kind << 56)) * 0x9E3779B97F4A7C15ull;
    if (kt_cap) {
        uint32_t i = (uint32_t)(h >> 40) & (kt_cap - 1);
        while (kt[i].kind_plus1) {
            if (kt[i].kind_plus1 == (uint32_t)kind + 1 && kt[i].payload == payload)
                return kt[i].idx;
            i = (i + 1) & (kt_cap - 1);
        }
    }
    uint32_t idx = f->add_const(kind, payload);
    if (idx == IR_NO_REG)
        return idx;
    if ((kt_n + 1) * 2 > kt_cap) {
        uint32_t ncap = kt_cap ? kt_cap * 2 : 64;
        KEntry *nt = (KEntry *)alloc((size_t)ncap * sizeof(KEntry));
        if (!nt) {
            f->fail("out of memory");
            return IR_NO_REG;
        }
        memset(nt, 0, (size_t)ncap * sizeof(KEntry));
        for (uint32_t j = 0; j < kt_cap; j++) {
            if (!kt[j].kind_plus1)
                continue;
            uint64_t hj = (kt[j].payload ^ ((uint64_t)(kt[j].kind_plus1 - 1) << 56)) *
                          0x9E3779B97F4A7C15ull;
            uint32_t i = (uint32_t)(hj >> 40) & (ncap - 1);
            while (nt[i].kind_plus1)
                i = (i + 1) & (ncap - 1);
            nt[i] = kt[j];
        }
        release(kt);
        kt = nt;
        kt_cap = ncap;
    }
    uint32_t i = (uint32_t)(h >> 40) & (kt_cap - 1);
    while (kt[i].kind_plus1)
        i = (i + 1) & (kt_cap - 1);
    kt[i].payload = payload;
    kt[i].kind_plus1 = (uint32_t)kind + 1;
    kt[i].idx = idx;
    kt_n++;
    return idx;
}

void Conv::free_all()
{
    release(depth);
    release(state);
    release(nodes);
    release(sites);
    release(rets);
    state = NULL; nodes = NULL; sites = NULL; rets = NULL;
    release(label_of);
    release(work);
    release(argv);
    release(kt);
    depth = NULL; label_of = NULL; work = NULL; argv = NULL; kt = NULL;
}

/* absolute target of a jump instruction at pc */
bool Conv::jump_target(uint32_t pc, unsigned op, uint32_t *target)
{
    const uint8_t *p = in->code + pc;
    int64_t diff;
    switch (op) {
    case OPS_with_get_var: case OPS_with_put_var: case OPS_with_delete_var:
    case OPS_with_make_ref: case OPS_with_get_ref: {
        /* the offset is relative to its own position */
        int64_t t = (int64_t)pc + 5 + (int32_t)rd_u32(p + 5);
        if (t < 0 || t >= (int64_t)in->len)
            return fail("jump target outside of the code", pc, (int)op);
        *target = (uint32_t)t;
        return true;
    }
    case OPS_goto: case OPS_if_true: case OPS_if_false: case OPS_catch: case OPS_gosub:
        diff = (int32_t)rd_u32(p + 1);
        break;
    case OPS_goto16:
        diff = (int16_t)rd_u16(p + 1);
        break;
    case OPS_goto8: case OPS_if_true8: case OPS_if_false8:
        diff = (int8_t)p[1];
        break;
    default:
        return fail("not a jump", pc, (int)op);
    }
    int64_t t = (int64_t)pc + 1 + diff;
    if (t < 0 || t >= (int64_t)in->len)
        return fail("jump target outside of the code", pc, (int)op);
    *target = (uint32_t)t;
    return true;
}

/* pass 1: stack depth at every reachable instruction, jump targets */
bool Conv::explore()
{
    uint32_t len = (uint32_t)in->len;
    nwork = 0;

    uint32_t nst = 0; /* the special slot chain after the current instruction */
    auto visit_st = [&](uint32_t target, uint32_t d, uint32_t st, uint32_t from, int op) -> bool {
        if (target >= len)
            return fail("control flow runs off the end of the code", from, op);
        if (depth[target] == NO_DEPTH) {
            depth[target] = (uint16_t)d;
            state[target] = (uint16_t)st;
            work[nwork++] = target;
        } else if (depth[target] != d || state[target] != st) {
            return fail("inconsistent stack depth at a join", target, op);
        }
        return true;
    };
    auto visit = [&](uint32_t target, uint32_t d, uint32_t from, int op) -> bool {
        return visit_st(target, d, nst, from, op);
    };
    auto mark_label = [&](uint32_t target) -> bool {
        if (label_of[target] == IR_NO_LABEL) {
            label_of[target] = f->new_label();
            if (label_of[target] == IR_NO_LABEL)
                return fail(f->error ? f->error : "out of labels", target, -1);
        }
        return true;
    };

    depth[0] = 0;
    work[nwork++] = 0;
    while (nwork) {
        uint32_t pc = work[--nwork];
        uint32_t d = depth[pc];
        unsigned op = in->code[pc];
        if (op == 0 || op >= OPS_COUNT)
            return fail("invalid opcode", pc, (int)op);
        const S2ROpInfo &oi = op_table[op];
        if ((size_t)pc + oi.size > in->len)
            return fail("truncated instruction", pc, (int)op);
        uint32_t npop = pop_count(op, in->code + pc);
        if (d < npop)
            return fail("stack underflow", pc, (int)op);
        uint32_t nd = d - npop + oi.n_push;
        if (nd >= MAX_DEPTH)
            return fail("stack too deep", pc, (int)op);
        if (nd > max_depth)
            max_depth = nd;
        if (d > max_depth)
            max_depth = d;
        uint32_t next = pc + oi.size, target;
        uint32_t cst = state[pc];
        nst = cst;
        if (cst) {
            const SNode &sn = nodes[cst - 1];
            bool term = op == OPS_return || op == OPS_return_undef || op == OPS_return_async ||
                        op == OPS_throw || op == OPS_throw_error || op == OPS_tail_call ||
                        op == OPS_tail_call_method;
            if (op == OPS_drop && d - 1 == sn.slot) {
                /* a catch offset, or the return address of a finally block left by break/continue */
                nst = sn.parent;
            } else if (op == OPS_nip_catch) {
                /* removes every slot from the catch offset up to the value, whatever the expression left below it */
                const SNode *cn = &sn;
                while (cn->kind == 2 && cn->parent) /* return addresses of finally blocks left above it */
                    cn = &nodes[cn->parent - 1];
                if (cn->kind != 1 || d < (uint32_t)cn->slot + 2)
                    return fail("nip_catch without a handler", pc, (int)op);
                nst = cn->parent;
                nd = cn->slot + 1;
            } else if (op == OPS_ret) {
                if (sn.kind != 2 || d - 1 != sn.slot)
                    return fail("ret without a gosub", pc, (int)op);
                nst = sn.parent;
            } else if (op == OPS_iterator_close && d - 1 == sn.slot && sn.kind == 1) {
                nst = sn.parent;
            } else if (!term && op != OPS_gosub && op != OPS_for_of_next &&
                       op != OPS_for_await_of_next && op != OPS_iterator_get_value_done && d - npop <= sn.slot) {
                return fail("operation consumes a special stack slot", pc, (int)op);
            }
        } else if (op == OPS_nip_catch || op == OPS_ret) {
            return fail("unbalanced handler", pc, (int)op);
        }
        switch (op) {
        case OPS_for_of_start:
        case OPS_for_await_of_start: {
            /* the iterator, its next method and the marker of the implicit handler that closes it */
            uint32_t level = cst ? nodes[cst - 1].level : 0;
            if (level >= MAX_TRY_NEST)
                return fail("try nested too deeply", pc, (int)op);
            if (nnodes >= node_cap)
                return fail("too many handlers", pc, (int)op);
            nodes[nnodes].key = pc;
            nodes[nnodes].slot = (uint16_t)(d + 1);
            nodes[nnodes].parent = (uint16_t)cst;
            nodes[nnodes].kind = 1;
            nodes[nnodes].level = (uint8_t)(level + 1);
            nnodes++;
            if (!visit_st(next, nd, nnodes, pc, (int)op))
                return false;
            break;
        }
        case OPS_catch: {
            if (!jump_target(pc, op, &target) || !mark_label(target))
                return false;
            uint32_t level = cst ? nodes[cst - 1].level : 0;
            if (level >= MAX_TRY_NEST)
                return fail("try nested too deeply", pc, (int)op);
            if (nnodes >= node_cap)
                return fail("too many handlers", pc, (int)op);
            nodes[nnodes].key = pc;
            nodes[nnodes].slot = (uint16_t)d;
            nodes[nnodes].parent = (uint16_t)cst;
            nodes[nnodes].kind = 1;
            nodes[nnodes].level = (uint8_t)(level + 1);
            nnodes++;
            /* the handler runs with the exception in the slot of the offset */
            if (!visit_st(target, d + 1, cst, pc, (int)op) ||
                !visit_st(next, d + 1, nnodes, pc, (int)op))
                return false;
            break;
        }
        case OPS_gosub: {
            uint32_t ni = 0;
            if (!jump_target(pc, op, &target) || !mark_label(target) || !mark_label(next))
                return false;
            if (d + 1 > max_depth)
                max_depth = d + 1;
            for (ni = 0; ni < nnodes; ni++)
                if (nodes[ni].kind == 2 && nodes[ni].key == target)
                    break;
            if (ni == nnodes) {
                if (nnodes >= node_cap)
                    return fail("too many handlers", pc, (int)op);
                nodes[nnodes].key = target;
                nodes[nnodes].slot = (uint16_t)d;
                nodes[nnodes].parent = (uint16_t)cst;
                nodes[nnodes].kind = 2;
                nodes[nnodes].level = cst ? nodes[cst - 1].level : 0;
                nnodes++;
            } else if (nodes[ni].slot != d || nodes[ni].parent != cst) {
                return fail("inconsistent finally block entry", pc, (int)op);
            }
            if (nsites >= site_cap)
                return fail("too many gosub", pc, (int)op);
            sites[nsites].node = (uint16_t)(ni + 1);
            sites[nsites].rp = next;
            sites[nsites].d = d;
            nsites++;
            if (!visit_st(target, d + 1, ni + 1, pc, (int)op))
                return false;
            for (uint32_t r = 0; r < nrets; r++)
                if (rets[r].node == ni + 1 && !visit_st(next, d, cst, pc, (int)op))
                    return false;
            break;
        }
        case OPS_ret: {
            if (nrets >= ret_cap)
                return fail("too many ret", pc, (int)op);
            rets[nrets].node = (uint16_t)cst;
            rets[nrets].pc = pc;
            nrets++;
            for (uint32_t i = 0; i < nsites; i++) {
                if (sites[i].node != cst)
                    continue;
                if (sites[i].d != nd)
                    return fail("inconsistent finally block depth", pc, (int)op);
                if (!visit_st(sites[i].rp, nd, nst, pc, (int)op))
                    return false;
            }
            break;
        }
        case OPS_return: case OPS_return_undef: case OPS_return_async:
        case OPS_throw: case OPS_throw_error: case OPS_tail_call:
        case OPS_tail_call_method:
            break;
        case OPS_goto: case OPS_goto8: case OPS_goto16:
            if (!jump_target(pc, op, &target) || !mark_label(target) ||
                !visit(target, nd, pc, (int)op))
                return false;
            break;
        case OPS_if_true: case OPS_if_false: case OPS_if_true8: case OPS_if_false8:
            if (!jump_target(pc, op, &target) || !mark_label(target) ||
                !visit(target, nd, pc, (int)op) || !visit(next, nd, pc, (int)op))
                return false;
            break;
        case OPS_with_get_var: case OPS_with_put_var: case OPS_with_delete_var:
        case OPS_with_make_ref: case OPS_with_get_ref: {
            /* found: jump with the stack of the binding; missing: the object is dropped */
            uint32_t td = op == OPS_with_put_var ? d - 2 :
                          (op == OPS_with_make_ref || op == OPS_with_get_ref) ? d + 1 : d;
            if (d < (op == OPS_with_put_var ? 2u : 1u))
                return fail("stack underflow", pc, (int)op);
            if (!jump_target(pc, op, &target) || !mark_label(target) ||
                !visit(target, td, pc, (int)op) || !visit(next, nd, pc, (int)op))
                return false;
            break;
        }
        default:
            if (!visit(next, nd, pc, (int)op))
                return false;
            break;
        }
    }
    return true;
}

bool Conv::local_index(unsigned op, uint32_t pc, uint32_t *idx)
{
    const uint8_t *p = in->code + pc;
    uint32_t i;
    switch (op) {
    case OPS_set_loc_uninitialized: case OPS_get_loc_check: case OPS_put_loc_check:
    case OPS_get_loc_checkthis: case OPS_put_loc_check_init:
    case OPS_get_loc: case OPS_put_loc: case OPS_set_loc:
    case OPS_get_arg: case OPS_put_arg: case OPS_set_arg:
    case OPS_using_dispose: case OPS_using_dispose_async:
        i = rd_u16(p + 1); break;
    case OPS_get_loc8: case OPS_put_loc8: case OPS_set_loc8:
    case OPS_inc_loc: case OPS_dec_loc: case OPS_add_loc:
        i = p[1]; break;
    case OPS_get_loc0: case OPS_get_loc1: case OPS_get_loc2: case OPS_get_loc3:
        i = op - OPS_get_loc0; break;
    case OPS_put_loc0: case OPS_put_loc1: case OPS_put_loc2: case OPS_put_loc3:
        i = op - OPS_put_loc0; break;
    case OPS_set_loc0: case OPS_set_loc1: case OPS_set_loc2: case OPS_set_loc3:
        i = op - OPS_set_loc0; break;
    case OPS_get_arg0: case OPS_get_arg1: case OPS_get_arg2: case OPS_get_arg3:
        i = op - OPS_get_arg0; break;
    case OPS_put_arg0: case OPS_put_arg1: case OPS_put_arg2: case OPS_put_arg3:
        i = op - OPS_put_arg0; break;
    case OPS_set_arg0: case OPS_set_arg1: case OPS_set_arg2: case OPS_set_arg3:
        i = op - OPS_set_arg0; break;
    default:
        return fail("not a variable access", pc, (int)op);
    }
    *idx = i;
    return true;
}

bool Conv::emit_shuffle(const Shuffle *sh, uint32_t d)
{
    uint32_t base = d - sh->nin;
    uint8_t uses[6] = {0, 0, 0, 0, 0, 0};
    bool stable[6], need[6];
    for (unsigned i = 0; i < sh->nout; i++)
        uses[sh->out[i]]++;
    for (unsigned k = 0; k < sh->nin; k++) {
        /* a stable input keeps its slot: other outputs copy from it */
        stable[k] = k < sh->nout && sh->out[k] == k;
        need[k] = uses[k] > 0 && !stable[k];
        if (need[k])
            f->emit(RegOp::take_any, scratch[k], S(base + k));
    }
    for (unsigned i = 0; i < sh->nout; i++) {
        unsigned k = sh->out[i];
        if (stable[k]) {
            if (k != i)
                f->emit(RegOp::mov_any, S(base + i), S(base + k));
        } else if (--uses[k] == 0) {
            f->emit(RegOp::take_any, S(base + i), scratch[k]);
        } else {
            f->emit(RegOp::mov_any, S(base + i), scratch[k]);
        }
    }
    return f->ok();
}

static RegOp bin_op(unsigned op)
{
    switch (op) {
    case OPS_mul: return RegOp::mul_any;
    case OPS_div: return RegOp::div_any;
    case OPS_mod: return RegOp::mod_any;
    case OPS_add: return RegOp::add_any;
    case OPS_sub: return RegOp::sub_any;
    case OPS_pow: return RegOp::pow_any;
    case OPS_shl: return RegOp::shl_any;
    case OPS_sar: return RegOp::sar_any;
    case OPS_shr: return RegOp::shr_any;
    case OPS_and: return RegOp::band_any;
    case OPS_xor: return RegOp::bxor_any;
    default:      return RegOp::bor_any;
    }
}

static RegOp un_op(unsigned op)
{
    switch (op) {
    case OPS_neg: return RegOp::neg_any;
    case OPS_plus: return RegOp::plus_any;
    case OPS_not: return RegOp::bnot_any;
    case OPS_inc: return RegOp::inc_any;
    default:      return RegOp::dec_any;
    }
}

static RegOp cmp_op(unsigned op)
{
    switch (op) {
    case OPS_lt: return RegOp::lt_any;
    case OPS_lte: return RegOp::le_any;
    case OPS_gt: return RegOp::gt_any;
    case OPS_gte: return RegOp::ge_any;
    case OPS_eq: return RegOp::eq_any;
    case OPS_neq: return RegOp::ne_any;
    case OPS_strict_eq: return RegOp::seq_any;
    case OPS_instanceof: return RegOp::instanceof_any;
    case OPS_in: return RegOp::in_any;
    default:            return RegOp::sne_any;
    }
}

/* emits the instruction at pc whose stack depth before it is d. *extra gets
   the number of following bytes consumed by a fused instruction. */
bool Conv::emit_insn(uint32_t pc, unsigned op, uint32_t d, uint32_t *extra)
{
    const uint8_t *p = in->code + pc;
    Kind k = kind_of(op);
    uint32_t idx, kc, target;

    switch (k) {
    case K_NONE:
        return fail("unsupported opcode", pc, (int)op);
    case K_NOP:
        return true;
    case K_PUSH_INT: {
        int32_t v;
        switch (op) {
        case OPS_push_i32: v = (int32_t)rd_u32(p + 1); break;
        case OPS_push_i8: v = (int8_t)p[1]; break;
        case OPS_push_i16: v = (int16_t)rd_u16(p + 1); break;
        case OPS_push_minus1: v = -1; break;
        default: v = (int32_t)(op - OPS_push_0); break;
        }
        kc = konst(ConstKind::value, s2r_val(S2R_VAL_INT, (uint32_t)v));
        f->emit_k(RegOp::ldk_any, S(d), IR_NO_REG, kc);
        break;
    }
    case K_PUSH_CONST:
        idx = op == OPS_push_const8 ? p[1] : rd_u32(p + 1);
        kc = konst(ConstKind::value, s2r_val(S2R_VAL_CPOOL, idx));
        f->emit_k(RegOp::ldk_any, S(d), IR_NO_REG, kc);
        break;
    case K_PUSH_ATOM:
        kc = konst(ConstKind::value, s2r_val(S2R_VAL_ATOM, rd_u32(p + 1)));
        f->emit_k(RegOp::ldk_any, S(d), IR_NO_REG, kc);
        break;
    case K_PUSH_EMPTY_STRING:
        kc = konst(ConstKind::value, s2r_val(S2R_VAL_EMPTY_STRING, 0));
        f->emit_k(RegOp::ldk_any, S(d), IR_NO_REG, kc);
        break;
    case K_FCLOSURE:
        idx = op == OPS_fclosure8 ? p[1] : rd_u32(p + 1);
        kc = konst(ConstKind::func, idx);
        f->emit_k(RegOp::closure, S(d), IR_NO_REG, kc);
        break;
    case K_PUSH_UNDEF:
        f->emit(RegOp::ld_undef, S(d));
        break;
    case K_PUSH_NULL:
        f->emit(RegOp::ld_null_any, S(d));
        break;
    case K_PUSH_TRUE: case K_PUSH_FALSE:
        kc = konst(ConstKind::value, s2r_val(S2R_VAL_BOOL, k == K_PUSH_TRUE));
        f->emit_k(RegOp::ldk_any, S(d), IR_NO_REG, kc);
        break;
    case K_OBJECT:
        f->emit(RegOp::new_object, S(d));
        break;
    case K_DROP:
        /* the slot keeps its value until overwritten or frame exit */
        if (state[pc] && nodes[state[pc] - 1].kind == 1 && nodes[state[pc] - 1].slot == d - 1)
            f->emit(RegOp::endtry, IR_NO_REG);
        break;
    case K_DEFINE_CLASS: {
        bool comp = op == OPS_define_class_computed;
        if (d < (comp ? 3u : 2u))
            return fail("stack underflow", pc, (int)op);
        kc = konst(ConstKind::atom, (uint64_t)rd_u32(p + 1) | ((uint64_t)(p[5] | (comp ? 256 : 0)) << 32));
        f->emit_k(RegOp::defclass_any, S(d), IR_NO_REG, kc);
        break;
    }
    case K_DEFINE_METHOD: {
        bool comp = op == OPS_define_method_computed;
        if (d < (comp ? 3u : 2u))
            return fail("stack underflow", pc, (int)op);
        if (comp)
            kc = konst(ConstKind::atom, (uint64_t)p[1] << 32 | ((uint64_t)256 << 32));
        else
            kc = konst(ConstKind::atom, (uint64_t)rd_u32(p + 1) | ((uint64_t)p[5] << 32));
        f->emit_k(RegOp::defmethod_any, S(d), IR_NO_REG, kc);
        break;
    }
    case K_CHECK_CTOR:
        f->emit(RegOp::chkctor);
        break;
    case K_INIT_CTOR:
        f->emit(RegOp::initctor_any, S(d));
        break;
    case K_GET_SUPER:
        f->emit(RegOp::getsuper_any, S(d - 1), S(d - 1));
        break;
    case K_SET_HOME:
        f->emit(RegOp::sethome_any, S(d - 1), S(d - 2));
        break;
    case K_SET_PROTO:
        f->emit(RegOp::setproto_any, S(d - 2), S(d - 1));
        break;
    case K_CHECK_BRAND:
        f->emit(RegOp::chkbrand_any, S(d - 2), S(d - 1));
        break;
    case K_ADD_BRAND:
        f->emit(RegOp::addbrand_any, S(d - 2), S(d - 1));
        break;
    case K_GET_PRIV:
        f->emit(RegOp::getpriv_any, S(d - 2), S(d - 2), S(d - 1));
        break;
    case K_PUT_PRIV:
        f->emit(RegOp::putpriv_any, S(d - 3), S(d - 2), S(d - 1));
        break;
    case K_DEF_PRIV:
        f->emit(RegOp::defpriv_any, S(d - 3), S(d - 2), S(d - 1));
        break;
    case K_GET_SUPER_VALUE:
        f->emit(RegOp::getsuperval_any, S(d - 3), S(d - 3));
        break;
    case K_PUT_SUPER_VALUE:
        f->emit(RegOp::putsuperval_any, S(d - 4));
        break;
    case K_SET_NAME_COMPUTED:
        f->emit(RegOp::setnamec_any, S(d - 1), S(d - 2));
        break;
    case K_IMPORT:
        f->emit(RegOp::import_any, S(d - 2), S(d - 2), S(d - 1));
        break;
    case K_CHECK_CTOR_RET:
        f->emit(RegOp::chkctorret_any, S(d), S(d - 1));
        break;
    case K_PRIVATE_SYMBOL:
        kc = konst(ConstKind::atom, rd_u32(p + 1));
        f->emit_k(RegOp::privsym_any, S(d), IR_NO_REG, kc);
        break;
    case K_FOR_OF_START: case K_FOR_AWAIT_START: {
        uint32_t over = f->new_label(), handler = f->new_label();
        if (d < 1)
            return fail("stack underflow", pc, (int)op);
        f->emit(k == K_FOR_AWAIT_START ? RegOp::forawait_start : RegOp::forof_start, S(d - 1), S(d - 1));
        f->emit_jump(RegOp::settry, S(d + 1), IR_NO_REG, handler);
        f->emit_jump(RegOp::jmp, IR_NO_REG, IR_NO_REG, over);
        if (!f->bind(handler))
            break;
        f->emit(RegOp::iterclose_throw, S(d - 1), S(d + 1)); /* close the iterator and rethrow */
        if (!f->bind(over))
            break;
        break;
    }
    case K_FOR_IN_START:
        f->emit(RegOp::forin_start, S(d - 1), S(d - 1));
        break;
    case K_FOR_OF_NEXT: case K_FOR_IN_NEXT: {
        uint32_t iter, a = S(d);
        RegOp nop_ = k == K_FOR_OF_NEXT ? RegOp::forof_next : RegOp::forin_next;
        uint32_t npc = pc + op_table[op].size, ldone;
        if (k == K_FOR_OF_NEXT) {
            if (d < 3 + (uint32_t)p[1])
                return fail("stack underflow", pc, (int)op);
            iter = S(d - 3 - p[1]);
        } else {
            if (d < 1)
                return fail("stack underflow", pc, (int)op);
            iter = S(d - 1);
        }
        if (npc < in->len && label_of[npc] == IR_NO_LABEL) {
            unsigned nop = in->code[npc];
            Kind nk = nop < OPS_COUNT ? kind_of(nop) : K_NONE;
            if ((nk == K_IF_FALSE || nk == K_IF_TRUE) && npc + op_table[nop].size <= in->len &&
                jump_target(npc, nop, &target)) {
                /* the done flag is only tested by the jump that follows */
                if (nk == K_IF_TRUE) {
                    f->emit_jump(nop_, a, iter, label_of[target]);
                } else {
                    ldone = f->new_label();
                    f->emit_jump(nop_, a, iter, ldone);
                    f->emit_jump(RegOp::jmp, IR_NO_REG, IR_NO_REG, label_of[target]);
                    if (!f->bind(ldone))
                        break;
                }
                *extra = op_table[nop].size;
                break;
            }
        }
        {
            uint32_t ltrue = f->new_label(), lend = f->new_label();
            f->emit_jump(nop_, a, iter, ltrue);
            f->emit_k(RegOp::ldk_any, S(d + 1), IR_NO_REG,
                      konst(ConstKind::value, s2r_val(S2R_VAL_BOOL, 0)));
            f->emit_jump(RegOp::jmp, IR_NO_REG, IR_NO_REG, lend);
            if (!f->bind(ltrue))
                break;
            f->emit_k(RegOp::ldk_any, S(d + 1), IR_NO_REG,
                      konst(ConstKind::value, s2r_val(S2R_VAL_BOOL, 1)));
            if (!f->bind(lend))
                break;
        }
        break;
    }
    case K_FOR_AWAIT_NEXT:
        if (d < 3)
            return fail("stack underflow", pc, (int)op);
        /* exceptions of next() do not close the iterator */
        f->emit(RegOp::endtry, IR_NO_REG);
        f->emit(RegOp::forawait_next, S(d), S(d - 3));
        break;
    case K_ITER_NEXT:
        if (d < 4)
            return fail("stack underflow", pc, (int)op);
        f->emit(RegOp::iternext_any, S(d - 1), S(d - 4));
        break;
    case K_ITER_CALL:
        if (d < 4)
            return fail("stack underflow", pc, (int)op);
        f->emit_imm(RegOp::itercall_any, S(d - 1), S(d - 4), (int32_t)p[1]);
        break;
    case K_ITER_CHECK:
        f->emit(RegOp::chkiterobj, S(d - 1));
        break;
    case K_ITER_GETVD: {
        uint32_t over = f->new_label(), handler = f->new_label();
        if (d < 4)
            return fail("stack underflow", pc, (int)op);
        f->emit(RegOp::getvaldone_any, S(d - 1), S(d - 4));
        /* arm the handler that closes the iterator again */
        f->emit_jump(RegOp::settry, S(d - 2), IR_NO_REG, handler);
        f->emit_jump(RegOp::jmp, IR_NO_REG, IR_NO_REG, over);
        if (!f->bind(handler))
            break;
        f->emit(RegOp::iterclose_throw, S(d - 4), S(d - 2));
        if (!f->bind(over))
            break;
        break;
    }
    case K_USING_DISPOSE: case K_USING_DISPOSE_ASYNC: {
        uint32_t idx;
        if (!local_index(op, pc, &idx))
            return false;
        if (idx + 1 >= in->nlocals)
            return fail("variable index out of range", pc, (int)op);
        if (k == K_USING_DISPOSE) {
            if (d < 1)
                return fail("stack underflow", pc, (int)op);
            f->emit(RegOp::usingdisp_any, S(d - 1), in->nargs + idx);
        } else {
            f->emit(RegOp::usingdispa_any, S(d), in->nargs + idx);
        }
        break;
    }
    case K_USING_MERGE:
        if (d < 2)
            return fail("stack underflow", pc, (int)op);
        f->emit(RegOp::usingmerge_any, S(d - 2), S(d - 1));
        break;
    case K_USING_END:
        if (d < 1)
            return fail("stack underflow", pc, (int)op);
        f->emit(RegOp::usingend_any, S(d - 1));
        break;
    case K_PUSH_BIGINT:
        f->emit_imm(RegOp::ldbig_any, S(d), IR_NO_REG, (int32_t)rd_u32(p + 1));
        break;
    case K_WITH: {
        uint32_t lnot = f->new_label();
        uint64_t pay = (uint64_t)rd_u32(p + 1) | ((uint64_t)p[9] << 32);
        if (!jump_target(pc, op, &target))
            return false;
        kc = konst(ConstKind::atom, pay);
        f->emit_k(RegOp::withhas_any, tmp_bool, S(d - 1), kc);
        f->emit_jump(RegOp::jfalse_boolean, tmp_bool, IR_NO_REG, lnot);
        pay &= 0xffffffffu;
        kc = konst(ConstKind::atom, pay);
        switch (op) {
        case OPS_with_get_var:
            f->emit_k(RegOp::withget_any, S(d - 1), S(d - 1), kc);
            break;
        case OPS_with_put_var:
            f->emit_k(RegOp::withput_any, S(d - 1), S(d - 2), kc);
            break;
        case OPS_with_delete_var:
            f->emit_k(RegOp::withdel_any, S(d - 1), S(d - 1), kc);
            break;
        case OPS_with_make_ref:
            f->emit_k(RegOp::ldk_any, S(d), IR_NO_REG,
                      konst(ConstKind::value, s2r_val(S2R_VAL_ATOM, rd_u32(p + 1))));
            break;
        default:
            f->emit_k(RegOp::withref_any, S(d), S(d - 1), kc);
            break;
        }
        f->emit_jump(RegOp::jmp, IR_NO_REG, IR_NO_REG, label_of[target]);
        if (!f->bind(lnot))
            break;
        break;
    }
    case K_EVAL: {
        uint32_t n = rd_u16(p + 1);
        if (d < n + 1)
            return fail("stack underflow", pc, (int)op);
        f->emit_imm(RegOp::evalcall_any, S(d - n - 1), IR_NO_REG, (int32_t)(n | (rd_u16(p + 3) << 16)));
        break;
    }
    case K_APPLY_EVAL:
        if (d < 2)
            return fail("stack underflow", pc, (int)op);
        f->emit_imm(RegOp::evalapply_any, S(d - 2), IR_NO_REG, (int32_t)rd_u16(p + 1));
        break;
    case K_MAKE_REF: {
        uint32_t mode = op == OPS_make_loc_ref ? 0 : op == OPS_make_arg_ref ? 1 : 2;
        kc = konst(ConstKind::atom, (uint64_t)rd_u32(p + 1) | ((uint64_t)((mode << 16) | rd_u16(p + 5)) << 32));
        f->emit_k(RegOp::makeref_any, S(d), IR_NO_REG, kc);
        break;
    }
    case K_MAKE_GREF:
        kc = konst(ConstKind::atom, rd_u32(p + 1));
        f->emit_k(RegOp::makegref_any, S(d), IR_NO_REG, kc);
        break;
    case K_GET_REF_VALUE:
        if (d < 2)
            return fail("stack underflow", pc, (int)op);
        f->emit(RegOp::getrefv_any, S(d), S(d - 2), S(d - 1));
        break;
    case K_PUT_REF_VALUE:
        if (d < 3)
            return fail("stack underflow", pc, (int)op);
        f->emit(RegOp::putrefv_any, S(d - 3), S(d - 2), S(d - 1));
        break;
    case K_APPLY:
        if (d < 3)
            return fail("stack underflow", pc, (int)op);
        f->emit_imm(RegOp::applyfn, S(d - 3), S(d - 3), (int32_t)rd_u16(p + 1));
        break;
    case K_USING_INIT:
        f->emit(RegOp::ld_uninit, S(d));
        break;
    case K_YIELD_STAR:
        f->emit_imm(RegOp::susp, S(d - 1), IR_NO_REG, 2);
        f->emit(RegOp::recv2_any, S(d - 1), S(d));
        break;
    case K_ITER_CLOSE:
        if (d < 3)
            return fail("stack underflow", pc, (int)op);
        if (state[pc] && nodes[state[pc] - 1].kind == 1 && nodes[state[pc] - 1].slot == d - 1)
            f->emit(RegOp::endtry, IR_NO_REG);
        f->emit(RegOp::iterclose, S(d - 3));
        break;
    case K_CATCH:
        if (!jump_target(pc, op, &target))
            return false;
        f->emit_jump(RegOp::settry, S(d), IR_NO_REG, label_of[target]);
        break;
    case K_NIP_CATCH:
        f->emit(RegOp::endtry, IR_NO_REG);
        {
            const SNode *cn = &nodes[state[pc] - 1];
            while (cn->kind == 2 && cn->parent)
                cn = &nodes[cn->parent - 1];
            f->emit(RegOp::take_any, S(cn->slot), S(d - 1));
        }
        break;
    case K_GOSUB: {
        uint32_t id = 0;
        if (!jump_target(pc, op, &target))
            return false;
        for (uint32_t i = 0; i < nsites; i++)
            if (sites[i].rp == pc + op_table[op].size && sites[i].node == nodes_find(target)) {
                id = i;
                break;
            }
        kc = konst(ConstKind::value, s2r_val(S2R_VAL_INT, id));
        f->emit_k(RegOp::ldk_any, S(d), IR_NO_REG, kc);
        f->emit_jump(RegOp::jmp, IR_NO_REG, IR_NO_REG, label_of[target]);
        break;
    }
    case K_RET: {
        /* the return address is the number of the gosub: test it against the sites of the finally block */
        uint32_t node = state[pc], last = IR_NO_REG;
        for (uint32_t i = 0; i < nsites; i++)
            if (sites[i].node == node)
                last = i;
        if (last == IR_NO_REG) {
            break;
        }
        for (uint32_t i = 0; i < nsites; i++) {
            if (sites[i].node != node)
                continue;
            if (i == last) {
                f->emit_jump(RegOp::jmp, IR_NO_REG, IR_NO_REG, label_of[sites[i].rp]);
            } else {
                kc = konst(ConstKind::value, s2r_val(S2R_VAL_INT, i));
                f->emit_k(RegOp::ldk_any, scratch[0], IR_NO_REG, kc);
                f->emit(RegOp::seq_any, tmp_bool, S(d - 1), scratch[0]);
                f->emit_jump(RegOp::jtrue_boolean, tmp_bool, IR_NO_REG, label_of[sites[i].rp]);
            }
        }
        break;
    }
    case K_SHUFFLE:
        return emit_shuffle(shuffle_of(op), d) && ir_ok(pc, (int)op);

    case K_THROW_ERROR:
        kc = konst(ConstKind::atom, (uint64_t)rd_u32(p + 1) | ((uint64_t)p[5] << 32));
        f->emit_k(RegOp::throwerr, scratch[0], IR_NO_REG, kc);
        break;
    case K_USING_CHECK:
        f->emit_imm(RegOp::usingchk_any, S(d), S(d - 1), (int32_t)p[1]);
        break;
    case K_DELETE_VAR:
        kc = konst(ConstKind::atom, rd_u32(p + 1));
        f->emit_k(RegOp::delglobal, S(d), IR_NO_REG, kc);
        break;
    case K_PRIVATE_IN:
        f->emit(RegOp::privin_any, S(d - 2), S(d - 2), S(d - 1));
        break;
    case K_SET_LOC_UNINIT: case K_GET_LOC_CHECK: case K_PUT_LOC_CHECK: case K_PUT_LOC_INIT: {
        if (!local_index(op, pc, &idx))
            return false;
        if (idx >= in->nlocals)
            return fail("variable index out of range", pc, (int)op);
        uint32_t var = in->nargs + idx;
        if (k == K_SET_LOC_UNINIT) {
            f->emit(RegOp::ld_uninit, var);
        } else {
            f->emit_imm(k == K_PUT_LOC_INIT ? RegOp::chkuninit_any : RegOp::chkinit_any, var, IR_NO_REG, (int32_t)idx);
            if (k == K_GET_LOC_CHECK)
                f->emit(RegOp::mov_any, S(d), var);
            else
                f->emit(RegOp::take_any, var, S(d - 1));
        }
        break;
    }
    case K_GET_LOC: case K_PUT_LOC: case K_SET_LOC:
    case K_GET_ARG: case K_PUT_ARG: case K_SET_ARG: {
        if (!local_index(op, pc, &idx))
            return false;
        bool is_arg = k == K_GET_ARG || k == K_PUT_ARG || k == K_SET_ARG;
        if (idx >= (is_arg ? in->nargs : in->nlocals))
            return fail("variable index out of range", pc, (int)op);
        uint32_t var = is_arg ? idx : in->nargs + idx;
        if (k == K_GET_LOC || k == K_GET_ARG)
            f->emit(RegOp::mov_any, S(d), var);
        else if (k == K_PUT_LOC || k == K_PUT_ARG)
            f->emit(RegOp::take_any, var, S(d - 1));
        else
            f->emit(RegOp::mov_any, var, S(d - 1));
        break;
    }
    case K_INC_LOC: case K_DEC_LOC: case K_ADD_LOC:
        if (!local_index(op, pc, &idx))
            return false;
        if (idx >= in->nlocals)
            return fail("variable index out of range", pc, (int)op);
        idx += in->nargs;
        if (k == K_ADD_LOC)
            f->emit(RegOp::add_any, idx, idx, S(d - 1));
        else
            f->emit(k == K_INC_LOC ? RegOp::inc_any : RegOp::dec_any, idx, idx);
        break;

    case K_BIN:
        f->emit(bin_op(op), S(d - 2), S(d - 2), S(d - 1));
        break;
    case K_CHECK_I32:
        f->emit(RegOp::unbox_i32, tmp_i32[0], S(d - 1));
        f->emit(RegOp::box_i32, S(d - 1), tmp_i32[0]);
        break;
    case K_CHECK_F64:
        f->emit(RegOp::unbox_f64, tmp_f64, S(d - 1));
        f->emit(RegOp::box_f64, S(d - 1), tmp_f64);
        break;
    case K_CHECK_ARR:
        f->emit(p[1] == 4 ? RegOp::chk_f64arr : p[1] == 5 ? RegOp::chk_i32arr :
                p[1] == 6 ? RegOp::chk_bool : p[1] == 7 ? RegOp::chk_str : RegOp::chk_obj, S(d - 1));
        break;
    case K_GET_EL:
        f->emit(RegOp::unbox_i32, tmp_i32[0], S(d - 1));
        if (op == OPS_get_el_f64) {
            f->emit(RegOp::getel_f64, tmp_f64, S(d - 2), tmp_i32[0]);
            f->emit(RegOp::box_f64, S(d - 2), tmp_f64);
        } else {
            f->emit(RegOp::getel_i32, tmp_i32[1], S(d - 2), tmp_i32[0]);
            f->emit(RegOp::box_i32, S(d - 2), tmp_i32[1]);
        }
        break;
    case K_PUT_EL:
        f->emit(RegOp::unbox_i32, tmp_i32[0], S(d - 2));
        if (op == OPS_put_el_f64) {
            f->emit(RegOp::unbox_f64, tmp_f64, S(d - 1));
            f->emit(RegOp::setel_f64, S(d - 3), tmp_i32[0], tmp_f64);
        } else {
            f->emit(RegOp::unbox_i32, tmp_i32[1], S(d - 1));
            f->emit(RegOp::setel_i32, S(d - 3), tmp_i32[0], tmp_i32[1]);
        }
        break;
    case K_BIN_I32: {
        RegOp r = op == OPS_add_i32 ? RegOp::add_i32
                : op == OPS_sub_i32 ? RegOp::sub_i32 : RegOp::mul_i32;
        f->emit(RegOp::unbox_i32, tmp_i32[0], S(d - 2));
        f->emit(RegOp::unbox_i32, tmp_i32[1], S(d - 1));
        f->emit(r, tmp_i32[2], tmp_i32[0], tmp_i32[1]);
        f->emit(RegOp::box_i32, S(d - 2), tmp_i32[2]);
        break;
    }
    case K_UN:
        f->emit(un_op(op), S(d - 1), S(d - 1));
        break;
    case K_TYPEOF:
        f->emit(RegOp::typeof_any, S(d - 1), S(d - 1));
        break;
    case K_CMP: case K_LNOT: case K_TEST1: case K_DELETE: {
        uint32_t res_slot = (k == K_CMP || k == K_DELETE) ? d - 2 : d - 1;
        if (k == K_CMP)
            f->emit(cmp_op(op), tmp_bool, S(d - 2), S(d - 1));
        else if (k == K_DELETE)
            f->emit(RegOp::delete_any, tmp_bool, S(d - 2), S(d - 1));
        else if (k == K_LNOT)
            f->emit(RegOp::lnot_any, tmp_bool, S(d - 1));
        else
            f->emit(op == OPS_typeof_is_undefined ? RegOp::typeofundef_any
                    : op == OPS_typeof_is_function ? RegOp::typeoffunc_any
                    : op == OPS_is_null ? RegOp::isnull_any
                    : op == OPS_is_undefined_or_null ? RegOp::isundefnull_any
                    : RegOp::isundef_any, tmp_bool, S(d - 1));
        /* fuse with a following conditional jump that nobody else targets */
        uint32_t npc = pc + op_table[op].size;
        if (npc < in->len && label_of[npc] == IR_NO_LABEL) {
            unsigned nop = in->code[npc];
            Kind nk = nop < OPS_COUNT ? kind_of(nop) : K_NONE;
            if ((nk == K_IF_FALSE || nk == K_IF_TRUE) &&
                npc + op_table[nop].size <= in->len &&
                jump_target(npc, nop, &target)) {
                f->emit_jump(nk == K_IF_FALSE ? RegOp::jfalse_boolean
                                              : RegOp::jtrue_boolean,
                             tmp_bool, IR_NO_REG, label_of[target]);
                *extra = op_table[nop].size;
                break;
            }
        }
        f->emit(RegOp::box_boolean, S(res_slot), tmp_bool);
        break;
    }

    case K_IF_FALSE: case K_IF_TRUE:
        if (!jump_target(pc, op, &target))
            return false;
        f->emit_jump(k == K_IF_FALSE ? RegOp::jfalse_any : RegOp::jtrue_any,
                     S(d - 1), IR_NO_REG, label_of[target]);
        break;
    case K_GOTO:
        if (!jump_target(pc, op, &target))
            return false;
        f->emit_jump(RegOp::jmp, IR_NO_REG, IR_NO_REG, label_of[target]);
        break;

    case K_GET_FIELD:
        kc = konst(ConstKind::atom, rd_u32(p + 1));
        f->emit_k(RegOp::getf_any, S(d - 1), S(d - 1), kc);
        break;
    case K_GET_FIELD2:
        kc = konst(ConstKind::atom, rd_u32(p + 1));
        f->emit_k(RegOp::getf_any, S(d), S(d - 1), kc);
        break;
    case K_GET_LENGTH:
        kc = konst(ConstKind::atom, in->atom_length);
        f->emit_k(RegOp::getf_any, S(d - 1), S(d - 1), kc);
        break;
    case K_PUT_FIELD:
        kc = konst(ConstKind::atom, rd_u32(p + 1));
        f->emit_k(RegOp::setf_any, S(d - 2), S(d - 1), kc);
        break;
    case K_GET_ARRAY_EL:
        f->emit(RegOp::getidx_any, S(d - 2), S(d - 2), S(d - 1));
        break;
    case K_GET_ARRAY_EL2:
        f->emit(RegOp::getidx_any, S(d - 1), S(d - 2), S(d - 1));
        break;
    case K_GET_ARRAY_EL3:
        f->emit(RegOp::tokey_any, S(d - 1), S(d - 1), S(d - 2));
        f->emit(RegOp::getidx_any, S(d), S(d - 2), S(d - 1));
        break;
    case K_SPECIAL:
        idx = p[1];
        if (idx > 6)
            return fail("unknown special object", pc, (int)op);
        if (idx == 1)
            res->uses_mapped_args = true; /* aliases the argument registers */
        f->emit_imm(RegOp::special_any, S(d), IR_NO_REG, (int32_t)idx);
        break;
    case K_ARRAY_FROM: {
        uint32_t n = rd_u16(p + 1);
        uint32_t fslot = d - n;
        if (n > argv_cap) {
            release(argv);
            argv = (uint32_t *)alloc((size_t)n * sizeof(uint32_t));
            if (!argv) {
                argv_cap = 0;
                f->fail("out of memory");
                break;
            }
            argv_cap = n;
        }
        for (uint32_t i = 0; i < n; i++)
            argv[i] = S(fslot + i);
        f->emit_call(RegOp::arrayfrom, S(fslot), S(fslot), IR_NO_REG, argv, n);
        break;
    }
    case K_PUT_ARRAY_EL:
        f->emit(RegOp::setidx_any, S(d - 3), S(d - 2), S(d - 1));
        break;

    case K_CALL: case K_CALL_METHOD: case K_TAIL_CALL: case K_TAIL_CALL_METHOD: {
        uint32_t n = pop_count(op, p) - op_table[op].n_pop;
        uint32_t fslot = d - n - 1; /* the function */
        if (n > argv_cap) {
            release(argv);
            argv = (uint32_t *)alloc((size_t)n * sizeof(uint32_t));
            if (!argv) {
                argv_cap = 0;
                f->fail("out of memory");
                break;
            }
            argv_cap = n;
        }
        for (uint32_t i = 0; i < n; i++)
            argv[i] = S(fslot + 1 + i);
        if (k == K_CALL)
            f->emit_call(RegOp::call, S(fslot), S(fslot), IR_NO_REG, argv, n);
        else if (k == K_TAIL_CALL)
            f->emit_call(RegOp::tailcall, IR_NO_REG, S(fslot), IR_NO_REG, argv, n);
        else { /* this value is just below the function */
            f->emit_call(RegOp::callm, S(fslot - 1), S(fslot), S(fslot - 1), argv, n);
            /* a method tail call has no register form: call, then return */
            if (k == K_TAIL_CALL_METHOD)
                f->emit(RegOp::ret_any, S(fslot - 1));
        }
        break;
    }
    case K_AWAIT:
        f->emit_imm(RegOp::susp, S(d - 1), IR_NO_REG, 0);
        f->emit(RegOp::recv_any, S(d - 1));
        break;
    case K_YIELD:
        f->emit_imm(RegOp::susp, S(d - 1), IR_NO_REG, 1);
        f->emit(RegOp::recv2_any, S(d - 1), S(d));
        break;
    case K_INITIAL_YIELD:
        f->emit(RegOp::ginit);
        break;
    case K_RETURN_ASYNC:
        f->emit(RegOp::retasync, S(d - 1));
        break;
    case K_RETURN:
        if (in->suspendable)
            f->emit(RegOp::retasync, S(d - 1)); /* generator completion */
        else
            f->emit(RegOp::ret_any, S(d - 1));
        break;
    case K_RETURN_UNDEF:
        if (in->suspendable) {
            f->emit(RegOp::ld_undef, scratch[0]);
            f->emit(RegOp::retasync, scratch[0]);
        } else {
            f->emit(RegOp::retvoid);
        }
        break;
    case K_THROW:
        f->emit(RegOp::throw_any, S(d - 1));
        break;

    case K_GET_VAR_REF: case K_PUT_VAR_REF: case K_SET_VAR_REF: {
        if (op == OPS_get_var_ref || op == OPS_put_var_ref || op == OPS_set_var_ref)
            idx = rd_u16(p + 1);
        else if (k == K_GET_VAR_REF)
            idx = op - OPS_get_var_ref0;
        else if (k == K_PUT_VAR_REF)
            idx = op - OPS_put_var_ref0;
        else
            idx = op - OPS_set_var_ref0;
        if (idx >= in->nvar_refs)
            return fail("closure variable index out of range", pc, (int)op);
        if (k == K_GET_VAR_REF)
            f->emit_imm(RegOp::getcv_any, S(d), IR_NO_REG, (int32_t)idx);
        else
            f->emit_imm(RegOp::setcv_any, S(d - 1), IR_NO_REG, (int32_t)idx);
        break;
    }
    case K_REST:
        f->emit_imm(RegOp::rest_any, S(d), IR_NO_REG, (int32_t)rd_u16(p + 1));
        break;
    case K_APPEND:
        f->emit(RegOp::arrappend, S(d - 3), S(d - 1)); /* the index is in the next slot */
        break;
    case K_DEFINE_ARRAY_EL:
        f->emit(RegOp::defidx_any, S(d - 3), S(d - 2), S(d - 1));
        break;
    case K_TO_OBJECT:
        f->emit(RegOp::toobj_any, S(d - 1), S(d - 1));
        break;
    case K_TO_PROPKEY:
        f->emit(RegOp::topkey_any, S(d - 1), S(d - 1));
        break;
    case K_COPY_DATA: {
        uint32_t mask = p[1];
        uint32_t tg = mask & 3, sr = (mask >> 2) & 7, ex = (mask >> 5) & 7;
        if (tg >= d || sr >= d || ex >= d)
            return fail("bad copy_data_properties operands", pc, (int)op);
        f->emit(RegOp::copyx_any, S(d - 1 - tg), S(d - 1 - sr), S(d - 1 - ex));
        break;
    }
    case K_CLOSE_LOC:
        idx = rd_u16(p + 1);
        if (idx >= in->nlocals)
            return fail("variable index out of range", pc, (int)op);
        f->emit_imm(RegOp::closeloc, in->nargs + idx, IR_NO_REG, (int32_t)idx);
        break;
    case K_SET_LOC_CHECK:
        idx = rd_u16(p + 1);
        if (idx >= in->nlocals)
            return fail("variable index out of range", pc, (int)op);
        f->emit_imm(RegOp::chkinit_any, in->nargs + idx, IR_NO_REG, (int32_t)idx);
        f->emit(RegOp::mov_any, in->nargs + idx, S(d - 1));
        break;
    case K_GET_VAR_REF_CHECK: case K_PUT_VAR_REF_CHECK: case K_PUT_VAR_REF_INIT:
        idx = rd_u16(p + 1);
        if (idx >= in->nvar_refs)
            return fail("closure variable index out of range", pc, (int)op);
        if (k == K_GET_VAR_REF_CHECK)
            f->emit_imm(RegOp::getcvchk_any, S(d), IR_NO_REG, (int32_t)idx);
        else
            f->emit_imm(k == K_PUT_VAR_REF_CHECK ? RegOp::setcvchk_any : RegOp::setcvinit_any,
                        S(d - 1), IR_NO_REG, (int32_t)idx);
        break;
    case K_PUSH_THIS:
        f->emit(RegOp::ldthis, S(d));
        break;
    case K_DEFINE_FIELD:
        kc = konst(ConstKind::atom, rd_u32(p + 1));
        f->emit_k(RegOp::deff_any, S(d - 2), S(d - 1), kc);
        break;
    case K_SET_NAME:
        kc = konst(ConstKind::atom, rd_u32(p + 1));
        f->emit_k(RegOp::setname_any, S(d - 1), IR_NO_REG, kc);
        break;
    case K_REGEXP:
        f->emit(RegOp::regexp_any, S(d - 2), S(d - 2), S(d - 1));
        break;
    case K_POST_INC: case K_POST_DEC:
        /* a -> ToNumeric(a) (a + 1) */
        f->emit(RegOp::tonum_any, S(d - 1), S(d - 1));
        f->emit(k == K_POST_INC ? RegOp::inc_any : RegOp::dec_any, S(d), S(d - 1));
        break;
    case K_CALL_CONSTRUCTOR: {
        uint32_t n = pop_count(op, p) - op_table[op].n_pop;
        uint32_t fslot = d - n - 2; /* func, new.target, arguments */
        if (n > argv_cap) {
            release(argv);
            argv = (uint32_t *)alloc((size_t)n * sizeof(uint32_t));
            if (!argv) {
                argv_cap = 0;
                f->fail("out of memory");
                break;
            }
            argv_cap = n;
        }
        for (uint32_t i = 0; i < n; i++)
            argv[i] = S(fslot + 2 + i);
        f->emit_call(RegOp::callnewt, S(fslot), S(fslot), S(fslot + 1), argv, n);
        break;
    }
    case K_GET_VAR: case K_PUT_VAR:
        idx = rd_u16(p + 1);
        if (!in->var_ref_atoms || idx >= in->nvar_refs)
            return fail("global variable without a name", pc, (int)op);
        /* low 32 bits: atom, high bits: closure variable index */
        kc = konst(ConstKind::atom, (uint64_t)in->var_ref_atoms[idx] | ((uint64_t)idx << 32));
        if (k == K_GET_VAR)
            f->emit_k(op == OPS_get_var_undef ? RegOp::ldglobal_undef : RegOp::ldglobal, S(d), IR_NO_REG, kc);
        else
            f->emit_k(op == OPS_put_var_init ? RegOp::stglobinit : RegOp::stglobal, S(d - 1), IR_NO_REG, kc);
        break;
    }
    return ir_ok(pc, (int)op);
}

bool Conv::emit_all()
{
    uint32_t len = (uint32_t)in->len;
    uint32_t pc = 0;

    while (pc < len) {
        unsigned op = in->code[pc];
        if (op == 0 || op >= OPS_COUNT || pc + op_table[op].size > len)
            break; /* only reachable if the walk is out of step: checked below */
        uint32_t size = op_table[op].size;
        if (depth[pc] != NO_DEPTH) {
            f->cur_src_pc = pc;
            if (label_of[pc] != IR_NO_LABEL && !f->bind(label_of[pc]))
                return ir_ok(pc, (int)op);
            uint32_t extra = 0;
            if (!emit_insn(pc, op, depth[pc], &extra))
                return false;
            size += extra;
        }
        pc += size;
    }
    for (uint32_t i = 0; i < len; i++) {
        /* the return point of a finally block that never returns is unreachable: its label stays unused */
        if (label_of[i] != IR_NO_LABEL && f->label_pos[label_of[i]] < 0 && depth[i] != NO_DEPTH)
            return fail("jump into the middle of an instruction", i, -1);
    }
    return true;
}

} /* namespace */

bool stack2reg(const S2RInput &in, IRFunc *out, S2RResult *res)
{
    memset(res, 0, sizeof(*res));
    res->op = -1;
    res->nparams = in.nargs;
    res->uses_mapped_args = false;
    if (!in.code || in.len == 0)
        return res->error = "empty function", false;
    if (in.len > S2R_MAX_CODE)
        return res->error = "code too large", false;

    Conv c;
    memset(&c, 0, sizeof(c));
    c.in = &in;
    c.f = out;
    c.res = res;

    uint32_t len = (uint32_t)in.len;
    {
        /* the numbers of handler instructions size the tables of the special stack slots */
        uint32_t ncatch = 0, ngosub = 0, nret = 0;
        for (size_t q = 0; q < len;) {
            unsigned o = in.code[q];
            if (o == 0 || o >= OPS_COUNT || q + op_table[o].size > len)
                break;
            if (o == OPS_catch || o == OPS_for_of_start || o == OPS_for_await_of_start) ncatch++;
            else if (o == OPS_gosub) ngosub++;
            else if (o == OPS_ret) nret++;
            q += op_table[o].size;
        }
        c.node_cap = ncatch + ngosub;
        c.site_cap = ngosub;
        c.ret_cap = nret;
        c.nodes = (SNode *)c.alloc((size_t)(c.node_cap + 1) * sizeof(SNode));
        c.sites = (SSite *)c.alloc((size_t)(c.site_cap + 1) * sizeof(SSite));
        c.rets = (SRet *)c.alloc((size_t)(c.ret_cap + 1) * sizeof(SRet));
        c.state = (uint16_t *)c.alloc((size_t)len * sizeof(uint16_t));
        if (!c.nodes || !c.sites || !c.rets || !c.state || c.node_cap >= 0xfff0) {
            c.free_all();
            return res->error = "out of memory", false;
        }
        memset(c.state, 0, (size_t)len * sizeof(uint16_t));
    }
    c.depth = (uint16_t *)c.alloc((size_t)len * sizeof(uint16_t));
    c.label_of = (uint32_t *)c.alloc((size_t)len * sizeof(uint32_t));
    c.work = (uint32_t *)c.alloc((size_t)len * sizeof(uint32_t));
    if (!c.depth || !c.label_of || !c.work) {
        c.free_all();
        return res->error = "out of memory", false;
    }
    for (uint32_t i = 0; i < len; i++) {
        c.depth[i] = NO_DEPTH;
        c.label_of[i] = IR_NO_LABEL;
    }

    bool ok = c.explore();
    if (ok) {
        res->max_stack = c.max_depth;
        /* registers: arguments, locals, stack slots, temporaries */
        uint64_t total = (uint64_t)in.nargs + in.nlocals + c.max_depth + 1 + 4 + S2R_SCRATCH;
        if (total > IR_MAX_REGS) {
            ok = c.fail("too many registers", 0, -1);
        } else {
            for (uint32_t i = 0; i < in.nargs + in.nlocals; i++)
                out->new_reg(RegType::any);
            c.stack_base = in.nargs + in.nlocals;
            for (uint32_t i = 0; i < c.max_depth; i++)
                out->new_reg(RegType::any);
            c.tmp_bool = out->new_reg(RegType::boolean);
            for (int i = 0; i < 3; i++)
                c.tmp_i32[i] = out->new_reg(RegType::i32);
            c.tmp_f64 = out->new_reg(RegType::f64);
            for (int i = 0; i < S2R_SCRATCH; i++)
                c.scratch[i] = out->new_reg(RegType::any);
            ok = c.ir_ok(0, -1) && c.emit_all();
        }
    }
    c.free_all();
    return ok;
}

size_t s2r_scan_unsupported(const uint8_t *code, size_t len, uint32_t *counts)
{
    size_t pc = 0;
    while (pc < len) {
        unsigned op = code[pc];
        if (op == 0 || op >= OPS_COUNT || pc + op_table[op].size > len)
            break;
        if (kind_of(op) == K_NONE)
            counts[op]++;
        pc += op_table[op].size;
    }
    return pc;
}
